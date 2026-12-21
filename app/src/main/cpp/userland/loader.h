#ifndef VINE_USERLAND_LOADER_H
#define VINE_USERLAND_LOADER_H

#include "gate.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct vu_loader_config {
    /* Returns an open, readable descriptor for a guest path, or a negative errno. NULL opens the path on the host. */
    long (*open_exec)(const char *path, void *user);
    void *user;
    /* Descriptors at or above this number are never closed by an exec. Use -1 to protect none. */
    int keep_fd_from;
} vu_loader_config;

/* Call once before the gate is installed. */
void vu_loader_init(const vu_loader_config *config);

/* Loads a program into this process and jumps to it. Only returns when nothing was started, with a negative errno. */
long vu_loader_start(const char *path, char *const argv[], char *const envp[]);

/* Returns the active guest stack mapping (base and length in bytes), if started. */
void vu_loader_get_stack(unsigned long *base, unsigned long *len);

/* Call first from the gate handler. Answers execve, execveat, rseq and readlink of /proc/self/exe. */
long vu_loader_syscall(const vu_call *call, int *handled);

#ifdef __cplusplus
}
#endif

#endif
