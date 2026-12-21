#ifndef BANYAN_VFS_H
#define BANYAN_VFS_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Banyan Engine Phase T1: In-process virtual filesystem path resolver.
 *
 * Maps guest absolute paths (e.g. "/system/lib64/libc.so", "/data/app/foo", "/home/deck")
 * into an isolated host rootfs directory while preventing directory traversal ("..")
 * escapes and selectively passing through safe host pseudo-devices (/dev/null, /dev/urandom, etc.).
 *
 * Designed to run inside the seccomp SIGSYS handler: no dynamic allocation, no libc errno use.
 */

#define BANYAN_VFS_MAX_PATH 4096

typedef enum banyan_vfs_status {
    BANYAN_VFS_OK = 0,
    BANYAN_VFS_PASSTHROUGH = 1,
    BANYAN_VFS_ERR_INVALID = -22,       /* -EINVAL */
    BANYAN_VFS_ERR_TOOLONG = -36,       /* -ENAMETOOLONG */
} banyan_vfs_status_t;

typedef struct banyan_vfs_config {
    const char* rootfs;     /* Absolute host path to the guest root directory (no trailing slash preferred). */
    const char* data_dir;   /* Optional host path mapped to guest "/data" (NULL -> inside rootfs). */
    const char* tmp_dir;    /* Optional host path mapped to guest "/tmp" (NULL -> inside rootfs). */
} banyan_vfs_config_t;

/**
 * Normalizes `guest_path` lexically (collapses "//", ".", and ".." clamped at guest "/")
 * into `out` (capacity `out_size`). Returns BANYAN_VFS_OK or a negative error code.
 */
int banyan_vfs_normalize(const char* guest_path, char* out, size_t out_size);

/**
 * Resolves `guest_path` under `cfg` into a host path in `out` (capacity `out_size`).
 * Returns:
 *   BANYAN_VFS_OK          - `out` holds the redirected host path inside the sandbox.
 *   BANYAN_VFS_PASSTHROUGH - `out` holds a safe host pseudo-device/proc path.
 *   negative error         - invalid arguments or buffer too small.
 */
int banyan_vfs_resolve(const banyan_vfs_config_t* cfg, const char* guest_path, char* out, size_t out_size);

#ifdef __cplusplus
}
#endif

#endif /* BANYAN_VFS_H */
