#ifndef VINE_USERLAND_ARCH_H
#define VINE_USERLAND_ARCH_H

#include <linux/audit.h>
#include <sys/syscall.h>
#include <ucontext.h>

#if defined(__x86_64__)
#define VU_AUDIT_ARCH AUDIT_ARCH_X86_64
#define VU_ARCH_NAME "x86_64"
#define VU_ELF_MACHINE 62
#define VU_PLATFORM "x86_64"
#define VU_FALLBACK_SECCOMP 317
#define VU_FALLBACK_MEMFD_CREATE 319
#define VU_FALLBACK_RSEQ 334
#elif defined(__aarch64__)
#define VU_AUDIT_ARCH AUDIT_ARCH_AARCH64
#define VU_ARCH_NAME "aarch64"
#define VU_ELF_MACHINE 183
#define VU_PLATFORM "aarch64"
#define VU_FALLBACK_SECCOMP 277
#define VU_FALLBACK_MEMFD_CREATE 279
#define VU_FALLBACK_RSEQ 293
#else
#error "the userland gate supports x86_64 and aarch64 only"
#endif

#ifndef SYS_seccomp
#define SYS_seccomp VU_FALLBACK_SECCOMP
#endif
#ifndef SYS_memfd_create
#define SYS_memfd_create VU_FALLBACK_MEMFD_CREATE
#endif
#ifndef SYS_pidfd_open
#define SYS_pidfd_open 434
#endif
#ifndef SYS_clone3
#define SYS_clone3 435
#endif

#if defined(__x86_64__)
#define VU_SYSCALL_BODY(nr, a0, a1, a2, a3, a4, a5)                                           \
    long ret;                                                                                 \
    register long r10 __asm__("r10") = (a3);                                                  \
    register long r8 __asm__("r8") = (a4);                                                    \
    register long r9 __asm__("r9") = (a5);                                                    \
    __asm__ volatile("syscall"                                                                \
                     : "=a"(ret)                                                              \
                     : "a"(nr), "D"(a0), "S"(a1), "d"(a2), "r"(r10), "r"(r8), "r"(r9)         \
                     : "rcx", "r11", "memory");                                               \
    return ret;
#define VU_UC_NR(uc) ((long)(uc)->uc_mcontext.gregs[REG_RAX])
#define VU_UC_ARG(uc, i) \
    ((long)(uc)->uc_mcontext.gregs[(const int[]){REG_RDI, REG_RSI, REG_RDX, REG_R10, REG_R8, REG_R9}[i]])
#define VU_UC_SET_RET(uc, v) ((uc)->uc_mcontext.gregs[REG_RAX] = (greg_t)(v))
#define VU_UC_SET_SP(uc, v) ((uc)->uc_mcontext.gregs[REG_RSP] = (greg_t)(v))
#define VU_UC_ENTER(uc, pc, sp)                                              \
    do {                                                                     \
        for (int vu_i = 0; vu_i < REG_RSP; vu_i++) (uc)->uc_mcontext.gregs[vu_i] = 0; \
        (uc)->uc_mcontext.gregs[REG_RSP] = (greg_t)(sp);                     \
        (uc)->uc_mcontext.gregs[REG_RIP] = (greg_t)(pc);                     \
    } while (0)
#else
#define VU_SYSCALL_BODY(nr, a0, a1, a2, a3, a4, a5)                                           \
    register long x8 __asm__("x8") = (nr);                                                    \
    register long x0 __asm__("x0") = (a0);                                                    \
    register long x1 __asm__("x1") = (a1);                                                    \
    register long x2 __asm__("x2") = (a2);                                                    \
    register long x3 __asm__("x3") = (a3);                                                    \
    register long x4 __asm__("x4") = (a4);                                                    \
    register long x5 __asm__("x5") = (a5);                                                    \
    __asm__ volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5) : "memory"); \
    return x0;
#define VU_UC_NR(uc) ((long)(uc)->uc_mcontext.regs[8])
#define VU_UC_ARG(uc, i) ((long)(uc)->uc_mcontext.regs[i])
#define VU_UC_SET_RET(uc, v) ((uc)->uc_mcontext.regs[0] = (unsigned long long)(v))
#define VU_UC_SET_SP(uc, v) ((uc)->uc_mcontext.sp = (unsigned long long)(v))
#define VU_UC_ENTER(uc, pc, sp)                                              \
    do {                                                                     \
        for (int vu_i = 0; vu_i < 31; vu_i++) (uc)->uc_mcontext.regs[vu_i] = 0; \
        (uc)->uc_mcontext.sp = (unsigned long long)(sp);                     \
        (uc)->uc_mcontext.pc = (unsigned long long)(pc);                     \
    } while (0)
#endif

#endif
