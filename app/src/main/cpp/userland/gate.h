#ifndef VINE_USERLAND_GATE_H
#define VINE_USERLAND_GATE_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct vu_call {
    long nr;
    long args[6];
    void *ctx;
} vu_call;

/* Return the result and set *handled to 1 to answer a call, leave *handled at 0 to let it through. */
typedef long (*vu_handler)(const vu_call *call, void *user, int *handled);

typedef struct vu_stats {
    unsigned long trapped;
    unsigned long handled;
    unsigned long passthrough;
} vu_stats;

enum {
    VU_OK = 0,
    VU_ERR_RANGE = -1,
    VU_ERR_SIGACTION = -2,
    VU_ERR_NO_NEW_PRIVS = -3,
    VU_ERR_SECCOMP = -4,
    VU_ERR_ONCE = -5,
};

/* The only code allowed to enter the kernel once the gate is installed. */
long vu_raw_syscall(long nr, long a0, long a1, long a2, long a3, long a4, long a5);

/* Traps every syscall that does not come from vu_raw_syscall and sends it to handler. Process wide, thread inherited, cannot be undone. */
int vu_gate_install(vu_handler handler, void *user);

/* Resume the trapped thread at pc with sp and every register zero when the handler returns. Only valid inside a handler call. */
void vu_ctx_enter(void *ctx, unsigned long pc, unsigned long sp);

void vu_gate_stats(vu_stats *out);
const char *vu_error_name(int code);

/* Copies that fail with -EFAULT instead of crashing on a bad guest pointer. */
long vu_copy_from_guest(void *dst, long guest_src, size_t len);
long vu_copy_to_guest(long guest_dst, const void *src, size_t len);

#ifdef __cplusplus
}
#endif

#endif
