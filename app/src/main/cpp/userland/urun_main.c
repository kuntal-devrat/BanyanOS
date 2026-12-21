#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include "gate.h"
#include "loader.h"
#include "vfs.h"

extern char **environ;

static banyan_vfs_config_t g_vfs;
static int g_vfs_enabled = 0;
static int g_fb_fd = -1;
static uint32_t g_fb_w = 1080;
static uint32_t g_fb_h = 1920;

#define MAX_TRACKED_FDS 4096
static uint8_t g_fd_kind[MAX_TRACKED_FDS]; /* 0=normal, 1=fb0, 2=input0 */

static void set_fd_kind(long fd, uint8_t kind) {
    if (fd >= 0 && fd < MAX_TRACKED_FDS) g_fd_kind[fd] = kind;
}

static uint8_t get_fd_kind(long fd) {
    if (fd >= 0 && fd < MAX_TRACKED_FDS) return g_fd_kind[fd];
    return 0;
}

static long read_guest_path(long guest_ptr, char *buf, size_t cap) {
    if (guest_ptr == 0 || cap == 0) return -EFAULT;
    for (size_t i = 0; i < cap; i++) {
        char c = 0;
        long rc = vu_copy_from_guest(&c, guest_ptr + (long)i, 1);
        if (rc < 0) return rc;
        buf[i] = c;
        if (c == '\0') return (long)i;
    }
    buf[cap - 1] = '\0';
    return -ENAMETOOLONG;
}

static long translate_guest_str(const char *guest, char *host_buf, size_t host_cap) {
    if (guest[0] != '/') {
        size_t len = strlen(guest);
        if (len + 1 > host_cap) return -ENAMETOOLONG;
        memcpy(host_buf, guest, len + 1);
        return 0;
    }
    int rc = banyan_vfs_resolve(&g_vfs, guest, host_buf, host_cap);
    return (rc < 0) ? rc : 0;
}

static long translate_path(long guest_ptr, char *host_buf, size_t host_cap) {
    char guest[BANYAN_VFS_MAX_PATH];
    long len = read_guest_path(guest_ptr, guest, sizeof(guest));
    if (len < 0) return len;
    return translate_guest_str(guest, host_buf, host_cap);
}

static long vfs_open_exec(const char *path, void *user) {
    (void)user;
    char host[BANYAN_VFS_MAX_PATH];
    if (g_vfs_enabled && path && path[0] == '/') {
        int rc = banyan_vfs_resolve(&g_vfs, path, host, sizeof(host));
        if (rc < 0) return rc;
        return vu_raw_syscall(SYS_openat, AT_FDCWD, (long)host, O_RDONLY | O_CLOEXEC, 0, 0, 0);
    }
    return vu_raw_syscall(SYS_openat, AT_FDCWD, (long)path, O_RDONLY | O_CLOEXEC, 0, 0, 0);
}

static long open_virtual_proc_mounts(void) {
    static const char kMounts[] =
        "rootfs / rootfs rw 0 0\n"
        "tmpfs /dev tmpfs rw,nosuid,relatime 0 0\n"
        "/dev/block/system /system ext4 ro,relatime 0 0\n"
        "/dev/block/userdata /data ext4 rw,nosuid,nodev,relatime 0 0\n"
        "proc /proc proc rw,relatime 0 0\n"
        "sysfs /sys sysfs rw,relatime 0 0\n";
    long fd = vu_raw_syscall(SYS_memfd_create, (long)"proc_mounts", 0, 0, 0, 0, 0);
    if (fd >= 0) {
        (void)vu_raw_syscall(SYS_write, fd, (long)kMounts, (long)(sizeof(kMounts) - 1), 0, 0, 0);
        (void)vu_raw_syscall(SYS_lseek, fd, 0, SEEK_SET, 0, 0, 0);
    }
    return fd;
}

static long open_virtual_input0(void) {
    long fd = vu_raw_syscall(SYS_socket, AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, 0, 0, 0);
    if (fd < 0) return fd;
    const char *sid = getenv("BANYAN_SESSION_ID");
    char name[96];
    if (sid && sid[0]) {
        snprintf(name, sizeof(name), "banyan_input_%s", sid);
    } else {
        snprintf(name, sizeof(name), "banyan_input");
    }
    struct sockaddr_un au;
    memset(&au, 0, sizeof(au));
    au.sun_family = AF_UNIX;
    au.sun_path[0] = '\0';
    size_t n = strlen(name);
    if (n > sizeof(au.sun_path) - 2) n = sizeof(au.sun_path) - 2;
    memcpy(au.sun_path + 1, name, n);
    socklen_t len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + n);
    if (vu_raw_syscall(SYS_bind, fd, (long)&au, len, 0, 0, 0) < 0) {
        vu_raw_syscall(SYS_close, fd, 0, 0, 0, 0, 0);
        return -ENOENT;
    }
    set_fd_kind(fd, 2);
    return fd;
}

static long handle_fb_ioctl(uint32_t cmd, long arg) {
    if (arg == 0) return -EFAULT;
    if (cmd == 0x4600u /* FBIOGET_VSCREENINFO */) {
        uint8_t out[160];
        memset(out, 0, sizeof(out));
        uint32_t bpp = 32;
        uint32_t red_off = 0, red_len = 8, grn_off = 8, grn_len = 8, blu_off = 16, blu_len = 8, tr_off = 24, tr_len = 8;
        uint32_t xmm = 70, ymm = 148;
        uint32_t pixclock = (uint32_t)(1000000000000ULL / (60ULL * (uint64_t)g_fb_w * (uint64_t)g_fb_h));
        memcpy(out + 0, &g_fb_w, 4);
        memcpy(out + 4, &g_fb_h, 4);
        memcpy(out + 8, &g_fb_w, 4);
        memcpy(out + 12, &g_fb_h, 4);
        memcpy(out + 24, &bpp, 4);
        memcpy(out + 32, &red_off, 4); memcpy(out + 36, &red_len, 4);
        memcpy(out + 44, &grn_off, 4); memcpy(out + 48, &grn_len, 4);
        memcpy(out + 56, &blu_off, 4); memcpy(out + 60, &blu_len, 4);
        memcpy(out + 68, &tr_off, 4);  memcpy(out + 72, &tr_len, 4);
        memcpy(out + 88, &ymm, 4);
        memcpy(out + 92, &xmm, 4);
        memcpy(out + 100, &pixclock, 4);
        return vu_copy_to_guest(arg, out, sizeof(out));
    }
    if (cmd == 0x4602u /* FBIOGET_FSCREENINFO */) {
        uint8_t out[68];
        memset(out, 0, sizeof(out));
        memcpy(out, "banyanfb", 8);
        uint32_t line = g_fb_w * 4u;
        uint32_t smem = line * g_fb_h;
        uint32_t visual_true = 2u;
        memcpy(out + 20, &smem, 4);
        memcpy(out + 32, &visual_true, 4);
        memcpy(out + 44, &line, 4);
        return vu_copy_to_guest(arg, out, sizeof(out));
    }
    return 0;
}

static long banyan_vfs_syscall(const vu_call *call, int *handled) {
    if (!g_vfs_enabled) return 0;

    char guest[BANYAN_VFS_MAX_PATH];
    char host[BANYAN_VFS_MAX_PATH];
    long nr = call->nr;
    const long *a = call->args;

    if (nr == SYS_close) {
        set_fd_kind(a[0], 0);
        return 0; /* let kernel close it */
    }
    if (nr == SYS_ioctl) {
        uint8_t kind = get_fd_kind(a[0]);
        if (kind == 1) {
            *handled = 1;
            return handle_fb_ioctl((uint32_t)a[1], a[2]);
        }
        if (kind == 2) {
            *handled = 1;
            uint32_t cmd = (uint32_t)a[1];
            uint32_t type = (cmd >> 8) & 0xffu;
            uint32_t nr_io = cmd & 0xffu;
            uint32_t sz = (cmd >> 16) & 0x3fffu;
            if (type == 'E' && a[2] != 0) {
                if (nr_io == 0x01 && sz >= 4) {
                    uint32_t ver = 0x00010001u;
                    vu_copy_to_guest(a[2], &ver, 4);
                    return 0;
                }
                if (nr_io == 0x06) {
                    const char nm[] = "banyan-touch";
                    size_t cn = sizeof(nm) < sz ? sizeof(nm) : sz;
                    vu_copy_to_guest(a[2], nm, cn);
                    return (long)cn;
                }
            }
            return 0;
        }
        return 0;
    }
    if (nr == SYS_openat) {
        if (read_guest_path(a[1], guest, sizeof(guest)) < 0) { *handled = 1; return -EFAULT; }
        if (strcmp(guest, "/proc/mounts") == 0 || strcmp(guest, "/proc/self/mounts") == 0) {
            *handled = 1;
            return open_virtual_proc_mounts();
        }
        if (strcmp(guest, "/dev/input/event0") == 0) {
            *handled = 1;
            return open_virtual_input0();
        }
        if ((strcmp(guest, "/dev/graphics/fb0") == 0 || strcmp(guest, "/dev/fb0") == 0) && g_fb_fd >= 0) {
            *handled = 1;
            long dfd = vu_raw_syscall(SYS_dup, g_fb_fd, 0, 0, 0, 0, 0);
            set_fd_kind(dfd, 1);
            return dfd;
        }
        if (translate_guest_str(guest, host, sizeof(host)) < 0) { *handled = 1; return -EFAULT; }
        *handled = 1;
        long flags = a[2];
        if (strncmp(guest, "/dev/log/", 9) == 0) flags |= O_APPEND;
        return vu_raw_syscall(nr, a[0], (long)host, flags, a[3], a[4], a[5]);
    }
#ifdef SYS_open
    if (nr == SYS_open) {
        if (translate_path(a[0], host, sizeof(host)) < 0) return -EFAULT;
        *handled = 1;
        return vu_raw_syscall(SYS_openat, AT_FDCWD, (long)host, a[1], a[2], 0, 0);
    }
#endif
    if (nr == SYS_newfstatat || nr == SYS_faccessat || nr == SYS_mkdirat || nr == SYS_unlinkat || nr == SYS_readlinkat) {
        if (translate_path(a[1], host, sizeof(host)) < 0) { *handled = 1; return -EFAULT; }
        *handled = 1;
        return vu_raw_syscall(nr, a[0], (long)host, a[2], a[3], a[4], a[5]);
    }
#ifdef SYS_faccessat2
    if (nr == SYS_faccessat2) {
        if (translate_path(a[1], host, sizeof(host)) < 0) { *handled = 1; return -EFAULT; }
        *handled = 1;
        return vu_raw_syscall(nr, a[0], (long)host, a[2], a[3], a[4], a[5]);
    }
#endif
#ifdef SYS_renameat
    if (nr == SYS_renameat) {
        char host2[BANYAN_VFS_MAX_PATH];
        if (translate_path(a[1], host, sizeof(host)) < 0 || translate_path(a[3], host2, sizeof(host2)) < 0) {
            *handled = 1; return -EFAULT;
        }
        *handled = 1;
        return vu_raw_syscall(SYS_renameat, a[0], (long)host, a[2], (long)host2, 0, 0);
    }
#endif
#ifdef SYS_symlinkat
    if (nr == SYS_symlinkat) {
        char target[BANYAN_VFS_MAX_PATH];
        if (read_guest_path(a[0], guest, sizeof(guest)) < 0 || translate_path(a[2], host, sizeof(host)) < 0) {
            *handled = 1; return -EFAULT;
        }
        if (translate_guest_str(guest, target, sizeof(target)) < 0) { *handled = 1; return -EFAULT; }
        *handled = 1;
        return vu_raw_syscall(SYS_symlinkat, (long)target, a[1], (long)host, 0, 0, 0);
    }
#endif
    if (nr == SYS_chdir) {
        if (translate_path(a[0], host, sizeof(host)) < 0) { *handled = 1; return -EFAULT; }
        *handled = 1;
        return vu_raw_syscall(SYS_chdir, (long)host, 0, 0, 0, 0, 0);
    }
    if (nr == SYS_connect && a[1] != 0 && a[2] >= (long)(sizeof(sa_family_t) + 2)) {
        struct sockaddr_un sun;
        size_t sl = (size_t)a[2] < sizeof(sun) ? (size_t)a[2] : sizeof(sun);
        memset(&sun, 0, sizeof(sun));
        if (vu_copy_from_guest(&sun, a[1], sl) == 0 && sun.sun_family == AF_UNIX && sun.sun_path[0] == '/') {
            if (strcmp(sun.sun_path, "/dev/socket/zygote") == 0 || strcmp(sun.sun_path, "/dev/socket/installd") == 0) {
                const char *sid = getenv("BANYAN_SESSION_ID");
                const char *base = (strcmp(sun.sun_path, "/dev/socket/zygote") == 0) ? "banyan_zygote" : "banyan_installd";
                struct sockaddr_un au;
                memset(&au, 0, sizeof(au));
                au.sun_family = AF_UNIX;
                au.sun_path[0] = '\0';
                int n = (sid && sid[0])
                    ? snprintf(au.sun_path + 1, sizeof(au.sun_path) - 2, "%s_%s", base, sid)
                    : snprintf(au.sun_path + 1, sizeof(au.sun_path) - 2, "%s", base);
                if (n > 0) {
                    *handled = 1;
                    return vu_raw_syscall(SYS_connect, a[0], (long)&au,
                                          (long)(offsetof(struct sockaddr_un, sun_path) + 1 + (size_t)n), 0, 0, 0);
                }
            }
        }
    }

    return 0;
}

static long run_handler(const vu_call *call, void *user, int *handled) {
    (void)user;
    long r = vu_loader_syscall(call, handled);
    if (*handled) return r;
    return banyan_vfs_syscall(call, handled);
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s PROGRAM [ARGS...]\n", argv[0]);
        return 2;
    }

    const char *rootfs = getenv("BANYAN_ROOTFS");
    if (rootfs && rootfs[0] != '\0') {
        g_vfs.rootfs = rootfs;
        g_vfs.data_dir = getenv("BANYAN_DATA");
        g_vfs.tmp_dir = getenv("BANYAN_TMP");
        g_vfs_enabled = 1;
    }
    const char *wenv = getenv("BANYAN_WIDTH");
    const char *henv = getenv("BANYAN_HEIGHT");
    if (wenv && atoi(wenv) > 0) g_fb_w = (uint32_t)atoi(wenv);
    if (henv && atoi(henv) > 0) g_fb_h = (uint32_t)atoi(henv);

    const char *fbp = getenv("BANYAN_FB_PATH");
    if (fbp && fbp[0]) {
        g_fb_fd = open(fbp, O_RDWR | O_CREAT, 0644);
        if (g_fb_fd >= 0) {
            (void)ftruncate(g_fb_fd, (off_t)((size_t)g_fb_w * (size_t)g_fb_h * 4u));
            set_fd_kind(g_fb_fd, 1);
        }
    }

    vu_loader_config cfg = {
        .open_exec = g_vfs_enabled ? vfs_open_exec : NULL,
        .user = NULL,
        .keep_fd_from = -1,
    };
    vu_loader_init(&cfg);

    int rc = vu_gate_install(run_handler, NULL);
    if (rc != VU_OK) {
        fprintf(stderr, "banyan_urun: gate install failed: %s\n", vu_error_name(rc));
        return 126;
    }
    long err = vu_loader_start(argv[1], argv + 1, environ);
    fprintf(stderr, "banyan_urun: cannot start %s: %s\n", argv[1], strerror((int)-err));
    return 127;
}
