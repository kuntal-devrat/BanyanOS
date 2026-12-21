#define _GNU_SOURCE
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/seccomp.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/uio.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "arch.h"
#include "gate.h"
#include "loader.h"

extern char **environ;

#ifndef PR_SET_SYSCALL_USER_DISPATCH
#define PR_SET_SYSCALL_USER_DISPATCH 59
#endif
#ifndef SECCOMP_GET_ACTION_AVAIL
#define SECCOMP_GET_ACTION_AVAIL 2
#endif

#define FAKE_PID 4242
#define ISOLATED_SECONDS 5
#define STRESS_THREADS 4
#define STRESS_CALLS 2000
#define TIMING_CALLS 20000

__attribute__((noinline)) static long guest_syscall(long nr, long a0, long a1, long a2, long a3, long a4, long a5) {
    VU_SYSCALL_BODY(nr, a0, a1, a2, a3, a4, a5)
}

static long guest_getpid(void) {
    return guest_syscall(SYS_getpid, 0, 0, 0, 0, 0, 0);
}

static long virtual_open(const char *path) {
    static const char text[] = "hello from the userland kernel\n";
    if (strcmp(path, "/virtual/hello") != 0) return -ENOENT;
    long fd = vu_raw_syscall(SYS_memfd_create, (long)"vfile", 0, 0, 0, 0, 0);
    if (fd < 0) return fd;
    vu_raw_syscall(SYS_write, fd, (long)text, sizeof(text) - 1, 0, 0, 0);
    vu_raw_syscall(SYS_lseek, fd, 0, SEEK_SET, 0, 0, 0);
    return fd;
}

#if defined(__x86_64__)
__asm__(
    ".text\n"
    ".hidden vu_guest_a_start\n.hidden vu_guest_a_end\n.hidden vu_guest_b_start\n.hidden vu_guest_b_end\n"
    "vu_guest_a_start:\n"
    "  lea vu_guest_a_msg(%rip), %rsi\n"
    "  mov $1, %edi\n"
    "  mov $8, %edx\n"
    "  mov $1, %eax\n"
    "  syscall\n"
    "  lea vu_guest_a_path(%rip), %rdi\n"
    "  push $0\n"
    "  push %rdi\n"
    "  mov %rsp, %rsi\n"
    "  xor %edx, %edx\n"
    "  mov $59, %eax\n"
    "  syscall\n"
    "  mov $99, %edi\n"
    "  mov $231, %eax\n"
    "  syscall\n"
    "vu_guest_a_msg: .ascii \"guest-a\\n\"\n"
    "vu_guest_a_path: .asciz \"/vine/b\"\n"
    "vu_guest_a_end:\n"
    "vu_guest_b_start:\n"
    "  lea vu_guest_b_msg(%rip), %rsi\n"
    "  mov $1, %edi\n"
    "  mov $8, %edx\n"
    "  mov $1, %eax\n"
    "  syscall\n"
    "  mov $7, %edi\n"
    "  mov $231, %eax\n"
    "  syscall\n"
    "vu_guest_b_msg: .ascii \"guest-b\\n\"\n"
    "vu_guest_b_end:\n");
#else
__asm__(
    ".text\n"
    ".hidden vu_guest_a_start\n.hidden vu_guest_a_end\n.hidden vu_guest_b_start\n.hidden vu_guest_b_end\n"
    ".balign 4\n"
    "vu_guest_a_start:\n"
    "  adr x1, vu_guest_a_msg\n"
    "  mov x0, #1\n"
    "  mov x2, #8\n"
    "  mov x8, #64\n"
    "  svc #0\n"
    "  adr x0, vu_guest_a_path\n"
    "  sub sp, sp, #16\n"
    "  str x0, [sp]\n"
    "  str xzr, [sp, #8]\n"
    "  mov x1, sp\n"
    "  mov x2, #0\n"
    "  mov x8, #221\n"
    "  svc #0\n"
    "  mov x0, #99\n"
    "  mov x8, #94\n"
    "  svc #0\n"
    "vu_guest_a_msg: .ascii \"guest-a\\n\"\n"
    "vu_guest_a_path: .asciz \"/vine/b\"\n"
    "vu_guest_a_end:\n"
    ".balign 4\n"
    "vu_guest_b_start:\n"
    "  adr x1, vu_guest_b_msg\n"
    "  mov x0, #1\n"
    "  mov x2, #8\n"
    "  mov x8, #64\n"
    "  svc #0\n"
    "  mov x0, #7\n"
    "  mov x8, #94\n"
    "  svc #0\n"
    "vu_guest_b_msg: .ascii \"guest-b\\n\"\n"
    "vu_guest_b_end:\n");
#endif

extern const char vu_guest_a_start[], vu_guest_a_end[], vu_guest_b_start[], vu_guest_b_end[];

/* A one segment image in a memfd, the same shape as a program the loader would take from a guest filesystem. */
static long probe_open_image(const char *path, void *user) {
    (void)user;
    const char *code, *code_end;
    if (strcmp(path, "/vine/a") == 0) {
        code = vu_guest_a_start;
        code_end = vu_guest_a_end;
    } else if (strcmp(path, "/vine/b") == 0) {
        code = vu_guest_b_start;
        code_end = vu_guest_b_end;
    } else {
        return -ENOENT;
    }
    const size_t head = sizeof(Elf64_Ehdr) + sizeof(Elf64_Phdr);
    const size_t total = head + (size_t)(code_end - code);
    unsigned char img[512];
    if (total > sizeof img) return -EFBIG;
    memset(img, 0, sizeof img);
    Elf64_Ehdr *h = (Elf64_Ehdr *)img;
    memcpy(h->e_ident, ELFMAG, SELFMAG);
    h->e_ident[EI_CLASS] = ELFCLASS64;
    h->e_ident[EI_DATA] = ELFDATA2LSB;
    h->e_ident[EI_VERSION] = EV_CURRENT;
    h->e_type = ET_DYN;
    h->e_machine = VU_ELF_MACHINE;
    h->e_version = EV_CURRENT;
    h->e_entry = head;
    h->e_phoff = sizeof(Elf64_Ehdr);
    h->e_ehsize = sizeof(Elf64_Ehdr);
    h->e_phentsize = sizeof(Elf64_Phdr);
    h->e_phnum = 1;
    Elf64_Phdr *p = (Elf64_Phdr *)(img + sizeof(Elf64_Ehdr));
    p->p_type = PT_LOAD;
    p->p_flags = PF_R | PF_X;
    p->p_filesz = total;
    p->p_memsz = total;
    p->p_align = 4096;
    memcpy(img + head, code, (size_t)(code_end - code));
    long fd = vu_raw_syscall(SYS_memfd_create, (long)"vguest", 0, 0, 0, 0, 0);
    if (fd < 0) return fd;
    vu_raw_syscall(SYS_write, fd, (long)img, (long)total, 0, 0, 0);
    vu_raw_syscall(SYS_lseek, fd, 0, SEEK_SET, 0, 0, 0);
    return fd;
}

static long probe_handler(const vu_call *call, void *user, int *handled) {
    (void)user;
    long loaded = vu_loader_syscall(call, handled);
    if (*handled) return loaded;
    *handled = 1;
    switch (call->nr) {
    case SYS_getpid:
        return FAKE_PID;
#ifdef SYS_getuid
    case SYS_getuid:
        return 0;
#endif
    case SYS_kill:
    case SYS_tgkill:
    case SYS_rt_sigqueueinfo:
    case SYS_rt_tgsigqueueinfo:
        if (call->args[0] == FAKE_PID) {
            long real = vu_raw_syscall(SYS_getpid, 0, 0, 0, 0, 0, 0);
            return vu_raw_syscall(call->nr, real, call->args[1], call->args[2], call->args[3], call->args[4], call->args[5]);
        }
        break;
#ifdef SYS_openat
    case SYS_openat: {
        char path[32];
        if (vu_copy_from_guest(path, call->args[1], 10) == 0 && strncmp(path, "/virtual/", 9) == 0) {
            if (vu_copy_from_guest(path, call->args[1], sizeof path) != 0) path[sizeof path - 1] = 0;
            return virtual_open(path);
        }
        break;
    }
#endif
    default:
        break;
    }
    *handled = 0;
    return 0;
}

static void *thread_main(void *arg) {
    *(long *)arg = guest_getpid();
    return NULL;
}

static volatile sig_atomic_t g_usr1;

static void on_usr1(int sig) {
    (void)sig;
    g_usr1 = guest_getpid() == FAKE_PID ? 1 : 2;
}

static int t_sigmask(void) {
    sigset_t all, old, cur;
    sigfillset(&all);
    if (sigprocmask(SIG_BLOCK, &all, &old) != 0) return 1;
    long pid = guest_getpid();
    if (sigprocmask(SIG_SETMASK, NULL, &cur) != 0) return 2;
    int usr1_blocked = sigismember(&cur, SIGUSR1);
    if (sigprocmask(SIG_SETMASK, &old, NULL) != 0) return 3;
    return pid == FAKE_PID && usr1_blocked == 1 ? 0 : 4;
}

static int t_thread(void) {
    pthread_t thread;
    long seen = 0;
    if (pthread_create(&thread, NULL, thread_main, &seen) != 0) return 1;
    if (pthread_join(thread, NULL) != 0) return 2;
    return seen == FAKE_PID ? 0 : 3;
}

static void *stress_main(void *arg) {
    long bad = 0;
    for (int i = 0; i < STRESS_CALLS; i++) bad += guest_getpid() != FAKE_PID;
    *(long *)arg = bad;
    return NULL;
}

static int t_stress(void) {
    pthread_t threads[STRESS_THREADS];
    long bad[STRESS_THREADS] = {0};
    for (int i = 0; i < STRESS_THREADS; i++) {
        if (pthread_create(&threads[i], NULL, stress_main, &bad[i]) != 0) return 1;
    }
    long total = 0;
    for (int i = 0; i < STRESS_THREADS; i++) {
        if (pthread_join(threads[i], NULL) != 0) return 2;
        total += bad[i];
    }
    return total == 0 ? 0 : 3;
}

static int install_usr1(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_usr1;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGUSR1, &sa, NULL) != 0) return -1;
    sigset_t usr1;
    sigemptyset(&usr1);
    sigaddset(&usr1, SIGUSR1);
    return sigprocmask(SIG_UNBLOCK, &usr1, NULL);
}

static void report_signal_state(void) {
    sigset_t pending, mask;
    sigemptyset(&pending);
    sigpending(&pending);
    sigprocmask(SIG_SETMASK, NULL, &mask);
    printf("diag.usr1_value=%d\ndiag.usr1_pending=%d\ndiag.usr1_blocked=%d\n", (int)g_usr1, sigismember(&pending, SIGUSR1),
           sigismember(&mask, SIGUSR1));
}

static int errno_code(long err) {
    return err < 0 ? 100 + (-err < 99 ? (int)-err : 99) : 100 + (err < 99 ? (int)err : 99);
}

static int t_signal_raw(void) {
    if (install_usr1() != 0) return 1;
    long tid = guest_syscall(SYS_gettid, 0, 0, 0, 0, 0, 0);
    long rc = guest_syscall(SYS_tgkill, FAKE_PID, tid, SIGUSR1, 0, 0, 0);
    if (rc != 0) {
        printf("diag.signal_raw_rc=%ld\n", rc);
        return errno_code(rc);
    }
    if (g_usr1 == 1) return 0;
    report_signal_state();
    return 3;
}

static int t_signal_raise(void) {
    if (install_usr1() != 0) return 1;
    errno = 0;
    int rc = raise(SIGUSR1);
    if (rc != 0) {
        int err = rc == -1 ? errno : rc;
        printf("diag.raise_rc=%d\ndiag.raise_errno=%d\ndiag.libc_getpid=%ld\ndiag.raw_getpid=%ld\ndiag.libc_tid=%ld\n", rc, err,
               (long)getpid(), guest_getpid(), guest_syscall(SYS_gettid, 0, 0, 0, 0, 0, 0));
        return errno_code(err);
    }
    if (g_usr1 == 1) return 0;
    report_signal_state();
    return 3;
}

static int t_fork_exit(void) {
    pid_t child = fork();
    if (child == 0) _exit(guest_getpid() == FAKE_PID ? 0 : 7);
    int status = 0;
    if (child < 0 || waitpid(child, &status, 0) != child) return 1;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : 2;
}

static int errno_code(long err);

static int run_guest(const char *tag, const char *path, const char *expect, int expect_status) {
    int pfd[2];
    if (pipe(pfd) != 0) return 1;
    fflush(stdout);
    pid_t child = fork();
    if (child < 0) return 2;
    if (child == 0) {
        dup2(pfd[1], 1);
        close(pfd[0]);
        close(pfd[1]);
        char *args[] = {(char *)path, NULL};
        long rc = vu_loader_start(path, args, environ);
        _exit(errno_code(rc));
    }
    close(pfd[1]);
    char out[128] = {0};
    size_t used = 0;
    ssize_t n;
    while (used < sizeof out - 1 && (n = read(pfd[0], out + used, sizeof out - 1 - used)) > 0) used += (size_t)n;
    close(pfd[0]);
    int status = 0;
    if (waitpid(child, &status, 0) != child) return 3;
    if (WIFEXITED(status) && WEXITSTATUS(status) == expect_status && strcmp(out, expect) == 0) return 0;
    printf("diag.%s_exited=%d\ndiag.%s_status=%d\ndiag.%s_signal=%d\ndiag.%s_out_bytes=%zu\n", tag, WIFEXITED(status), tag,
           WIFEXITED(status) ? WEXITSTATUS(status) : -1, tag, WIFSIGNALED(status) ? WTERMSIG(status) : 0, tag, used);
    return 4;
}

static int t_loader_start(void) {
    return run_guest("loader_start", "/vine/b", "guest-b\n", 7);
}

static int t_loader_exec(void) {
    return run_guest("loader_exec", "/vine/a", "guest-a\nguest-b\n", 7);
}

static int run_isolated(const char *name, int (*test)(void)) {
    fflush(stdout);
    pid_t child = fork();
    if (child < 0) {
        printf("check.%s=fail:fork\n", name);
        return 1;
    }
    if (child == 0) {
        alarm(ISOLATED_SECONDS);
        _exit(test());
    }
    int status = 0;
    if (waitpid(child, &status, 0) != child) {
        printf("check.%s=fail:wait\n", name);
        return 1;
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        printf("check.%s=ok\n", name);
        return 0;
    }
    if (WIFSIGNALED(status)) {
        printf("check.%s=fail:signal%d\n", name, WTERMSIG(status));
    } else {
        printf("check.%s=fail:code%d\n", name, WEXITSTATUS(status));
    }
    return 1;
}

static int check(const char *name, int ok) {
    printf("check.%s=%s\n", name, ok ? "ok" : "fail");
    return ok ? 0 : 1;
}

static void print_seccomp_state(void) {
    FILE *f = fopen("/proc/self/status", "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof line, f)) {
        int value;
        if (sscanf(line, "Seccomp: %d", &value) == 1) printf("seccomp_mode=%d\n", value);
        if (sscanf(line, "Seccomp_filters: %d", &value) == 1) printf("seccomp_filters=%d\n", value);
    }
    fclose(f);
}

static void caps(void) {
    struct utsname u;
    uname(&u);
    printf("arch=%s\nkernel=%s\npage_size=%ld\nuid=%d\n", u.machine, u.release, sysconf(_SC_PAGESIZE), (int)getuid());
    sigset_t inherited;
    uint64_t bits = 0;
    sigprocmask(SIG_SETMASK, NULL, &inherited);
    memcpy(&bits, &inherited, sizeof bits);
    printf("inherited_sigmask=%016llx\n", (unsigned long long)bits);
    print_seccomp_state();
    long action = SECCOMP_RET_TRAP;
    printf("seccomp_trap=%d\n", syscall(SYS_seccomp, SECCOMP_GET_ACTION_AVAIL, 0, &action) == 0);
    printf("syscall_user_dispatch=%d\n", prctl(PR_SET_SYSCALL_USER_DISPATCH, 0, 0, 0, 0) == 0);
    int m = (int)syscall(SYS_memfd_create, "probe", 0);
    printf("memfd_create=%d\n", m >= 0);
    if (m >= 0) close(m);
    int p = (int)syscall(SYS_pidfd_open, getpid(), 0);
    printf("pidfd_open=%d\n", p >= 0);
    if (p >= 0) close(p);
    char a[8] = "probe", b[8] = {0};
    struct iovec l = {b, sizeof b}, r = {a, sizeof a};
    printf("process_vm_readv=%d\n", process_vm_readv(getpid(), &l, 1, &r, 1, 0) == (ssize_t)sizeof a);
    printf("page_size_4k=%d\n", sysconf(_SC_PAGESIZE) == 4096);
}

static long emulated_call_ns(void) {
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    for (int i = 0; i < TIMING_CALLS; i++) guest_getpid();
    clock_gettime(CLOCK_MONOTONIC, &b);
    return ((b.tv_sec - a.tv_sec) * 1000000000L + (b.tv_nsec - a.tv_nsec)) / TIMING_CALLS;
}

static int selftest(void) {
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, NULL);
    vu_loader_config loader = {probe_open_image, NULL, -1};
    vu_loader_init(&loader);
    int rc = vu_gate_install(probe_handler, NULL);
    printf("gate_install=%s\n", vu_error_name(rc));
    if (rc != VU_OK) {
        printf("gate_errno=%d\n", errno);
        return 2;
    }
    int bad = 0;
    bad += check("getpid", guest_getpid() == FAKE_PID);
    bad += check("getuid_raw", guest_syscall(SYS_getuid, 0, 0, 0, 0, 0, 0) == 0);
    char buf[64] = {0};
    long fd = guest_syscall(SYS_openat, AT_FDCWD, (long)"/virtual/hello", O_RDONLY, 0, 0, 0);
    long n = fd >= 0 ? guest_syscall(SYS_read, fd, (long)buf, sizeof(buf) - 1, 0, 0, 0) : -1;
    bad += check("virtual_file", n > 0 && strncmp(buf, "hello", 5) == 0);
    bad += check("virtual_missing", guest_syscall(SYS_openat, AT_FDCWD, (long)"/virtual/none", O_RDONLY, 0, 0, 0) == -ENOENT);
    int pfd[2];
    bad += check("pipe_passthrough", pipe(pfd) == 0 && write(pfd[1], "x", 1) == 1);
    bad += run_isolated("fork_inherits", t_fork_exit);
    bad += run_isolated("sigmask", t_sigmask);
    bad += run_isolated("thread", t_thread);
    bad += run_isolated("signal_raw", t_signal_raw);
    bad += run_isolated("signal_raise", t_signal_raise);
    bad += run_isolated("thread_stress", t_stress);
    bad += run_isolated("loader_start", t_loader_start);
    bad += run_isolated("loader_exec", t_loader_exec);
    printf("emulated_call_ns=%ld\n", emulated_call_ns());
    vu_stats stats;
    vu_gate_stats(&stats);
    printf("trapped=%lu\nhandled=%lu\npassthrough=%lu\n", stats.trapped, stats.handled, stats.passthrough);
    bad += check("trapped", stats.trapped > 0 && stats.handled >= 4);
    return bad;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    const char *mode = argc > 1 ? argv[1] : "all";
    if (strcmp(mode, "blocked") == 0) {
        sigset_t art;
        sigemptyset(&art);
        sigaddset(&art, SIGUSR1);
        sigaddset(&art, SIGQUIT);
        sigaddset(&art, SIGPIPE);
        sigprocmask(SIG_BLOCK, &art, NULL);
        char *again[] = {argv[0], "all", NULL};
        execv("/proc/self/exe", again);
        return 3;
    }
    printf("vu_probe=1\n");
    if (strcmp(mode, "all") == 0 || strcmp(mode, "caps") == 0) caps();
    int bad = 0;
    if (strcmp(mode, "all") == 0 || strcmp(mode, "selftest") == 0) {
        bad = selftest();
        printf("result=%s\n", bad ? "fail" : "pass");
    }
    return bad ? 1 : 0;
}
