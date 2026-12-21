#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001U
#endif
#ifndef MFD_ALLOW_SEALING
#define MFD_ALLOW_SEALING 0x0002U
#endif
#ifndef F_LINUX_SPECIFIC_BASE
#define F_LINUX_SPECIFIC_BASE 1024
#endif
#ifndef F_ADD_SEALS
#define F_ADD_SEALS (F_LINUX_SPECIFIC_BASE + 9)
#endif
#ifndef F_SEAL_FUTURE_WRITE
#define F_SEAL_FUTURE_WRITE 0x0010
#endif
#ifndef __NR_memfd_create
#if defined(__aarch64__)
#define __NR_memfd_create 279
#elif defined(__arm__)
#define __NR_memfd_create 385
#elif defined(__x86_64__)
#define __NR_memfd_create 319
#elif defined(__i386__)
#define __NR_memfd_create 356
#endif
#endif

#define VINE_EXPORT __attribute__((visibility("default")))
#define ASHMEM_NAME_PREFIX "ashmem/"
#define ASHMEM_NAME_MAX 200

static int vine_memfd(const char* name) {
    char full[sizeof(ASHMEM_NAME_PREFIX) + ASHMEM_NAME_MAX];
    snprintf(full, sizeof(full), ASHMEM_NAME_PREFIX "%.*s", ASHMEM_NAME_MAX - 1, name && *name ? name : "dev/ashmem");
    return (int)syscall(__NR_memfd_create, full, MFD_CLOEXEC | MFD_ALLOW_SEALING);
}

VINE_EXPORT int ashmem_valid(int fd) {
    char link[64], target[128];
    snprintf(link, sizeof(link), "/proc/self/fd/%d", fd);
    ssize_t n = readlink(link, target, sizeof(target) - 1);
    if (n <= 0) return 0;
    target[n] = '\0';
    return strncmp(target, "/memfd:" ASHMEM_NAME_PREFIX, sizeof("/memfd:" ASHMEM_NAME_PREFIX) - 1) == 0;
}

VINE_EXPORT int ashmem_create_region(const char* name, size_t size) {
    int fd = vine_memfd(name);
    if (fd < 0) return -1;
    if (ftruncate(fd, (off_t)size) != 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    return fd;
}

VINE_EXPORT int ashmem_set_prot_region(int fd, int prot) {
    if (fd < 0) {
        errno = EBADF;
        return -1;
    }
    if (prot & PROT_WRITE) return 0;
    if (fcntl(fd, F_ADD_SEALS, F_SEAL_FUTURE_WRITE) != 0 && errno != EINVAL) return -1;
    return 0;
}

VINE_EXPORT int ashmem_pin_region(int fd, size_t offset, size_t len) {
    (void)fd;
    (void)offset;
    (void)len;
    return 0;
}

VINE_EXPORT int ashmem_unpin_region(int fd, size_t offset, size_t len) {
    (void)fd;
    (void)offset;
    (void)len;
    return 0;
}

VINE_EXPORT int ashmem_get_size_region(int fd) {
    struct stat st;
    if (fstat(fd, &st) != 0) return -1;
    return (int)st.st_size;
}
