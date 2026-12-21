#define _GNU_SOURCE
#include "gate.h"

#include <errno.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sched.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/uio.h>
#include <unistd.h>

#include "arch.h"

#ifndef SECCOMP_RET_KILL_PROCESS
#define SECCOMP_RET_KILL_PROCESS 0x80000000U
#endif
#ifndef SYS_SECCOMP
#define SYS_SECCOMP 1
#endif
#ifndef CLONE_VM
#define CLONE_VM 0x00000100
#endif
#ifndef CLONE_VFORK
#define CLONE_VFORK 0x00004000
#endif

#define SIGBIT(sig) (1ULL << ((sig) - 1))

extern char __start_vgate[], __stop_vgate[];

__attribute__((section("vgate"), noinline, used)) long vu_raw_syscall(
    long nr, long a0, long a1, long a2, long a3, long a4, long a5) {
    VU_SYSCALL_BODY(nr, a0, a1, a2, a3, a4, a5)
}

static vu_handler g_handler;
static void *g_user;
static int g_installed;
static int g_log_pass;
static uint64_t g_vgate_lo, g_vgate_hi;
static unsigned long g_trapped, g_handled, g_passthrough;

#define BUMP(counter) __atomic_fetch_add(&(counter), 1, __ATOMIC_RELAXED)

long vu_copy_from_guest(void *dst, long guest_src, size_t len) {
    /* Android 16 untrusted_app seccomp kills process_vm_readv/writev with SIGSYS (159).
     * Guest and handler share the exact same address space, so direct memcpy is both
     * seccomp-safe and 1000x faster (read_guest_path already clamps to page boundaries). */
    if (len == 0) return 0;
    if ((uintptr_t)guest_src < 4096u || !dst) return -EFAULT;
    memcpy(dst, (const void *)(uintptr_t)guest_src, len);
    return 0;
}

long vu_copy_to_guest(long guest_dst, const void *src, size_t len) {
    if (len == 0) return 0;
    if ((uintptr_t)guest_dst < 4096u || !src) return -EFAULT;
    memcpy((void *)(uintptr_t)guest_dst, src, len);
    return 0;
}

/* The mask the kernel restores on sigreturn is the one that counts, and SIGSYS must never be blocked or the process dies on the next trap. */
static long emulate_sigprocmask(ucontext_t *uc, const long a[6]) {
    if (a[3] != 8) return -EINVAL;
    uint64_t mask;
    memcpy(&mask, &uc->uc_sigmask, sizeof mask);
    uint64_t previous = mask;
    if (a[1]) {
        uint64_t set;
        long rc = vu_copy_from_guest(&set, a[1], sizeof set);
        if (rc) return rc;
        switch (a[0]) {
        case SIG_BLOCK:
            mask |= set;
            break;
        case SIG_UNBLOCK:
            mask &= ~set;
            break;
        case SIG_SETMASK:
            mask = set;
            break;
        default:
            return -EINVAL;
        }
        mask &= ~SIGBIT(SIGSYS);
    }
    if (a[2]) {
        long rc = vu_copy_to_guest(a[2], &previous, sizeof previous);
        if (rc) return rc;
    }
    memcpy(&uc->uc_sigmask, &mask, sizeof mask);
    return 0;
}

void vu_ctx_enter(void *ctx, unsigned long pc, unsigned long sp) {
    VU_UC_ENTER((ucontext_t *)ctx, pc, sp);
}

/* A fork or a vfork. The child must keep running on the stack of the handler, so the requested stack is applied to the saved context instead. */
static long emulate_clone(ucontext_t *uc, const long a[6]) {
    long flags = a[0] & ~(long)(CLONE_VM | CLONE_VFORK);
    long ret = vu_raw_syscall(SYS_clone, flags, 0, a[2], a[3], a[4], 0);
    if (ret == 0) {
        if (a[1]) VU_UC_SET_SP(uc, a[1]);
#if defined(__x86_64__)
        /* Desktop Linux pid_max > 32768 overflows AOSP 5.1.1 bionic's 16-bit mutex owner TID. */
        if ((flags & CLONE_CHILD_SETTID) && a[3] != 0) {
            long real_tid = vu_raw_syscall(SYS_gettid, 0, 0, 0, 0, 0, 0);
            if (real_tid > 32767) {
                int32_t gtid = (int32_t)(100 + (real_tid % 30000));
                (void)vu_copy_to_guest(a[3], &gtid, sizeof(gtid));
            }
        }
#endif
    }
    return ret;
}

static void log_num_tag(const char *tag, long v) {
    char b[48];
    int k = 0;
    while (*tag && k < 28) b[k++] = *tag++;
    char t[20];
    int tn = 0;
    unsigned long uv;
    if (v < 0) {
        b[k++] = '-';
        uv = (unsigned long)(-(v + 1)) + 1UL;
    } else {
        uv = (unsigned long)v;
    }
    if (uv == 0) t[tn++] = '0';
    else {
        while (uv > 0 && tn < 20) {
            t[tn++] = (char)('0' + (uv % 10UL));
            uv /= 10UL;
        }
    }
    while (tn > 0) b[k++] = t[--tn];
    b[k++] = '\n';
    (void)vu_raw_syscall(SYS_write, 2, (long)b, k, 0, 0, 0);
}

static void on_sigsys(int sig, siginfo_t *si, void *vuc) {
    (void)sig;
    if (si->si_code != SYS_SECCOMP) return;
    ucontext_t *uc = vuc;
    uint64_t ca = (uint64_t)(uintptr_t)si->si_call_addr;
    /* If the trap came from inside our own vgate trampoline, the host app's outer
     * seccomp filter (e.g. Android 16 app.policy) rejected a passthrough syscall.
     * Log it and return -ENOSYS instead of recursing until SIGSYS/SIGSEGV death. */
    if (g_vgate_hi > g_vgate_lo && ca >= g_vgate_lo && ca < g_vgate_hi) {
        log_num_tag("OUTER_SIGSYS:", (long)si->si_syscall);
        VU_UC_SET_RET(uc, -ENOSYS);
        return;
    }
    vu_call call;
    call.nr = VU_UC_NR(uc);
    call.ctx = uc;
    for (int i = 0; i < 6; i++) call.args[i] = VU_UC_ARG(uc, i);
    BUMP(g_trapped);

    long ret;
    int handled = 0;
    uintptr_t sp_now = (uintptr_t)&call;
    uintptr_t uc_addr = (uintptr_t)uc;
    if ((call.nr == SYS_munmap || (call.nr == SYS_madvise && call.args[2] == MADV_DONTNEED)) &&
        call.args[1] > 0) {
        uintptr_t lo = (uintptr_t)call.args[0];
        uintptr_t hi = lo + (uintptr_t)call.args[1];
        if (hi > lo && ((sp_now >= lo && sp_now < hi) || (uc_addr >= lo && uc_addr < hi))) {
            /* Guard against bionic/Chromium calling madvise(MADV_DONTNEED) or munmap
             * on the thread's own live stack while on_sigsys sits on that same stack
             * (which zeroes/unmaps uc -> SIGSEGV at fault addr 0xb8 in on_sigsys). */
            uintptr_t guard = (sp_now < uc_addr ? sp_now : uc_addr) & ~((uintptr_t)0x3fffu);
            if (call.nr == SYS_madvise && guard > lo + 0x4000u) {
                (void)vu_raw_syscall(SYS_madvise, (long)lo, (long)(guard - 0x4000u - lo), MADV_DONTNEED, 0, 0, 0);
            }
            ret = 0;
            handled = 1;
        }
    }
    if (!handled && call.nr == SYS_rt_sigprocmask) {
        ret = emulate_sigprocmask(uc, call.args);
        handled = 1;
    } else if (call.nr == SYS_clone3) {
        ret = -ENOSYS;
        handled = 1;
    } else if (call.nr == SYS_clone) {
        ret = emulate_clone(uc, call.args);
        handled = 1;
#ifdef SYS_vfork
    } else if (call.nr == SYS_vfork) {
        ret = vu_raw_syscall(SYS_clone, SIGCHLD, 0, 0, 0, 0, 0);
        handled = 1;
#endif
    } else if (call.nr == SYS_rt_sigaction && call.args[0] == SIGSYS) {
        ret = 0;
        handled = 1;
    } else {
        ret = g_handler(&call, g_user, &handled);
    }
    if (handled) {
        BUMP(g_handled);
    } else {
        BUMP(g_passthrough);
        if (g_log_pass) log_num_tag("P:", call.nr);
        ret = vu_raw_syscall(call.nr, call.args[0], call.args[1], call.args[2], call.args[3], call.args[4], call.args[5]);
    }
    VU_UC_SET_RET(uc, ret);
}

void vu_gate_stats(vu_stats *out) {
    out->trapped = __atomic_load_n(&g_trapped, __ATOMIC_RELAXED);
    out->handled = __atomic_load_n(&g_handled, __ATOMIC_RELAXED);
    out->passthrough = __atomic_load_n(&g_passthrough, __ATOMIC_RELAXED);
}

const char *vu_error_name(int code) {
    switch (code) {
    case VU_OK:
        return "ok";
    case VU_ERR_RANGE:
        return "gate_range";
    case VU_ERR_SIGACTION:
        return "sigaction";
    case VU_ERR_NO_NEW_PRIVS:
        return "no_new_privs";
    case VU_ERR_SECCOMP:
        return "seccomp";
    case VU_ERR_ONCE:
        return "already_installed";
    default:
        return "unknown";
    }
}

/* Threads (clone with CLONE_VM and no CLONE_VFORK) skip the trap because a clone taken inside the handler would resume the child on the wrong stack. */
int vu_gate_install(vu_handler handler, void *user) {
    if (__atomic_exchange_n(&g_installed, 1, __ATOMIC_ACQ_REL)) return VU_ERR_ONCE;
    uint64_t lo = (uint64_t)(uintptr_t)__start_vgate, hi = (uint64_t)(uintptr_t)__stop_vgate;
    if (hi <= lo || (lo >> 32) != ((hi - 1) >> 32) || (uint32_t)hi == 0) return VU_ERR_RANGE;
    g_handler = handler;
    g_user = user;
    g_vgate_lo = lo;
    g_vgate_hi = hi;
    const char *lp = getenv("BANYAN_LOG_PASSTHROUGH");
    g_log_pass = (lp && lp[0] == '1') ? 1 : 0;

    const uint32_t ip = offsetof(struct seccomp_data, instruction_pointer);
    const uint32_t arg0 = offsetof(struct seccomp_data, args);
    struct sock_filter f[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, VU_AUDIT_ARCH, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_rt_sigreturn, 12, 0),
        /* munmap/exit/exit_group must bypass the trap because pthread_exit unmaps its stack before exit(). */
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_munmap, 11, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_exit, 10, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_exit_group, 9, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_clone, 0, 3),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, arg0),
        BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, CLONE_VFORK, 1, 0),
        BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, CLONE_VM, 5, 0),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, ip + 4),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (uint32_t)(lo >> 32), 0, 4),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, ip),
        BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, (uint32_t)lo, 0, 2),
        BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, (uint32_t)hi, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_TRAP),
    };
    struct sock_fprog prog = {.len = sizeof(f) / sizeof(f[0]), .filter = f};

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_sigsys;
    sa.sa_flags = SA_SIGINFO | SA_NODEFER;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGSYS, &sa, NULL) != 0) return VU_ERR_SIGACTION;
    sigset_t unblock;
    sigemptyset(&unblock);
    sigaddset(&unblock, SIGSYS);
    (void)sigprocmask(SIG_UNBLOCK, &unblock, NULL);
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) return VU_ERR_NO_NEW_PRIVS;
    if (syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &prog) != 0) return VU_ERR_SECCOMP;
    return VU_OK;
}
