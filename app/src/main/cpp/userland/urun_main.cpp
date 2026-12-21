#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/un.h>
#include <thread>
#include <csignal>
#include <ucontext.h>
#include <unistd.h>

extern "C" {
#include "gate.h"
#include "loader.h"
#include "vfs.h"
}

#include "banyan_binder64.h"
#include "banyan_input.h"
#include "banyan_net.h"
#include "banyan_props.h"

extern char **environ;

#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001u
#endif
#ifndef __NR_memfd_create
#define __NR_memfd_create 279
#endif
#ifndef SYS_memfd_create
#define SYS_memfd_create __NR_memfd_create
#endif

static inline long sc(long nr, long a0 = 0, long a1 = 0, long a2 = 0, long a3 = 0, long a4 = 0, long a5 = 0) {
    return vu_raw_syscall(nr, a0, a1, a2, a3, a4, a5);
}

static banyan_vfs_config_t g_vfs{};
static int g_vfs_enabled = 0;
static int g_fb_fd = -1;
static uint32_t g_fb_w = 1080;
static uint32_t g_fb_h = 1920;
static char g_binder_sock_path[256] = {};
static char g_session_id[96] = {};
static char g_props_path[512] = {};
static int g_debug_syscalls = 0;
static int g_log_main_fd = -1;
static int g_log_stderr = 0;
static uint32_t g_fake_ruid = 0, g_fake_euid = 0, g_fake_suid = 0;
static uint32_t g_fake_rgid = 0, g_fake_egid = 0, g_fake_sgid = 0;
static uint32_t g_host_uid = 0;

// Tiny async-signal-safe spinlock (never calls libc mutex/futex inside SIGSYS handler).
struct SpinLock {
    std::atomic_flag f = ATOMIC_FLAG_INIT;
    void lock() {
        while (f.test_and_set(std::memory_order_acquire)) {
#if defined(__aarch64__)
            __asm__ volatile("yield" ::: "memory");
#else
            __asm__ volatile("pause" ::: "memory");
#endif
        }
    }
    void unlock() { f.clear(std::memory_order_release); }
};

static SpinLock g_state_lock;

enum FdKind : uint8_t {
    FD_NORMAL = 0,
    FD_FB0 = 1,
    FD_INPUT0 = 2,
    FD_ASHMEM = 3,
    FD_BINDER = 4,
    FD_PROPS = 5,
    FD_LOGD = 6,
    FD_UEVENT = 7,
};

#define MAX_TRACKED_FDS 4096
static uint8_t g_fd_kind[MAX_TRACKED_FDS];
static uint32_t g_ashmem_size[MAX_TRACKED_FDS];

static inline void set_fd_kind(long fd, uint8_t kind) {
    if (fd >= 0 && fd < MAX_TRACKED_FDS) {
        g_fd_kind[fd] = kind;
        if (kind != FD_ASHMEM) g_ashmem_size[fd] = 0;
    }
}

static inline uint8_t get_fd_kind(long fd) {
    if (fd >= 0 && fd < MAX_TRACKED_FDS) return g_fd_kind[fd];
    return FD_NORMAL;
}

static long sc_write_all(long fd, const void *buf, size_t len) {
    const uint8_t *p = static_cast<const uint8_t *>(buf);
    while (len > 0) {
        long n = sc(SYS_write, fd, (long)p, (long)len);
        if (n == -EINTR) continue;
        if (n <= 0) return n < 0 ? n : -EPIPE;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

static void dbg_str(const char *s) {
    if (!g_debug_syscalls || !s) return;
    sc(SYS_write, 2, (long)s, (long)strlen(s));
}

static void dbg_u64(const char *prefix, uint64_t v) {
    if (!g_debug_syscalls) return;
    char buf[96];
    size_t pl = strlen(prefix);
    if (pl > 60) pl = 60;
    memcpy(buf, prefix, pl);
    char hex[17];
    static const char kHex[] = "0123456789abcdef";
    int n = 0;
    if (v == 0) {
        hex[n++] = '0';
    } else {
        uint64_t t = v;
        while (t) {
            hex[n++] = kHex[t & 0xfu];
            t >>= 4;
        }
    }
    for (int i = 0; i < n; ++i) buf[pl + i] = hex[n - 1 - i];
    buf[pl + n] = '\n';
    sc(SYS_write, 2, (long)buf, (long)(pl + n + 1));
}

static long sc_send_all(long fd, const void *buf, size_t len) {
    const uint8_t *p = static_cast<const uint8_t *>(buf);
    while (len > 0) {
        long n = sc(SYS_sendto, fd, (long)p, (long)len, MSG_NOSIGNAL, 0, 0);
        if (n == -EINTR) continue;
        if (n <= 0) return n < 0 ? n : -EPIPE;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

static long sc_recv_all(long fd, void *buf, size_t len) {
    uint8_t *p = static_cast<uint8_t *>(buf);
    while (len > 0) {
        long n = sc(SYS_recvfrom, fd, (long)p, (long)len, 0, 0, 0);
        if (n == -EINTR) continue;
        if (n <= 0) return n < 0 ? n : -EPIPE;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

static long sc_send_fds(long sock, const int *fds, size_t count) {
    if (count == 0) return 0;
    if (count > 32) return -EINVAL;
    char dummy = 'F';
    struct iovec iov{};
    iov.iov_base = &dummy;
    iov.iov_len = 1;
    uint8_t cbuf[CMSG_SPACE(sizeof(int) * 32)];
    memset(cbuf, 0, CMSG_SPACE(sizeof(int) * count));
    struct msghdr msg{};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = cbuf;
    msg.msg_controllen = CMSG_SPACE(sizeof(int) * count);
    struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg);
    cmsg->cmsg_level = SOL_SOCKET;
    cmsg->cmsg_type = SCM_RIGHTS;
    cmsg->cmsg_len = CMSG_LEN(sizeof(int) * count);
    memcpy(CMSG_DATA(cmsg), fds, sizeof(int) * count);
    long r;
    do {
        r = sc(SYS_sendmsg, sock, (long)&msg, MSG_NOSIGNAL);
    } while (r == -EINTR);
    return r == 1 ? 0 : (r < 0 ? r : -EIO);
}

static long sc_recv_fds(long sock, size_t count, int *out_fds) {
    if (count == 0) return 0;
    if (count > 32) return -EINVAL;
    char dummy = 0;
    struct iovec iov{};
    iov.iov_base = &dummy;
    iov.iov_len = 1;
    uint8_t cbuf[CMSG_SPACE(sizeof(int) * 32)];
    memset(cbuf, 0, CMSG_SPACE(sizeof(int) * count));
    struct msghdr msg{};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = cbuf;
    msg.msg_controllen = CMSG_SPACE(sizeof(int) * count);
    long r;
    do {
        r = sc(SYS_recvmsg, sock, (long)&msg, 0);
    } while (r == -EINTR);
    if (r <= 0) return r < 0 ? r : -EPIPE;
    struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg);
    if (!cmsg || cmsg->cmsg_level != SOL_SOCKET || cmsg->cmsg_type != SCM_RIGHTS) return -EPROTO;
    size_t bytes = cmsg->cmsg_len - CMSG_LEN(0);
    size_t got = bytes / sizeof(int);
    if (got < count) return -EPROTO;
    memcpy(out_fds, CMSG_DATA(cmsg), sizeof(int) * count);
    return 0;
}

static long read_guest_path(long guest_ptr, char *buf, size_t cap) {
    if (guest_ptr == 0 || cap == 0) return -EFAULT;
    size_t pos = 0;
    while (pos < cap) {
        size_t chunk = 64;
        if (pos + chunk > cap) chunk = cap - pos;
        size_t page_rem = 4096u - (((size_t)guest_ptr + pos) & 4095u);
        if (chunk > page_rem) chunk = page_rem;
        long rc = vu_copy_from_guest(buf + pos, guest_ptr + (long)pos, chunk);
        if (rc < 0) {
            // Fall back to byte-by-byte near end of mapped region.
            char c = 0;
            if (vu_copy_from_guest(&c, guest_ptr + (long)pos, 1) < 0) return -EFAULT;
            buf[pos] = c;
            if (c == '\0') return (long)pos;
            pos++;
            continue;
        }
        const void *nul = memchr(buf + pos, '\0', chunk);
        if (nul) return (long)((const char *)nul - buf);
        pos += chunk;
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
        return sc(SYS_openat, AT_FDCWD, (long)host, O_RDONLY | O_CLOEXEC, 0);
    }
    return sc(SYS_openat, AT_FDCWD, (long)path, O_RDONLY | O_CLOEXEC, 0);
}

static long open_memfd_text(const char *name, const char *text) {
    long fd = sc(SYS_memfd_create, (long)name, MFD_CLOEXEC);
    if (fd >= 0) {
        sc_write_all(fd, text, strlen(text));
        sc(SYS_lseek, fd, 0, SEEK_SET);
    }
    return fd;
}

static size_t append_hex_u64(char *dst, uint64_t v) {
    static const char kHex[] = "0123456789abcdef";
    char tmp[16];
    int n = 0;
    if (v == 0) {
        tmp[n++] = '0';
    } else {
        while (v) {
            tmp[n++] = kHex[v & 0xfu];
            v >>= 4;
        }
    }
    for (int i = 0; i < n; ++i) dst[i] = tmp[n - 1 - i];
    return (size_t)n;
}

static long open_virtual_proc_maps(const char *path) {
    (void)path;
    const char *real_path = "/proc/self/maps";
    unsigned long sbase = 0, slen = 0;
    vu_loader_get_stack(&sbase, &slen);
    if (sbase == 0 || slen == 0) {
        return sc(SYS_openat, AT_FDCWD, (long)real_path, O_RDONLY | O_CLOEXEC, 0);
    }
    long src = sc(SYS_openat, AT_FDCWD, (long)real_path, O_RDONLY | O_CLOEXEC, 0);
    if (src < 0) return src;
    long dst = sc(SYS_memfd_create, (long)"proc_maps", MFD_CLOEXEC);
    if (dst < 0) {
        sc(SYS_close, src);
        return dst;
    }
    char in_buf[4096];
    char line[1024];
    size_t lpos = 0;
    auto flush_line = [&](const char *ln, size_t n) {
        // Strip "[stack]" tag from the host runner's original stack line and replace with guest stack VMA.
        bool is_host_stack = false;
        if (n >= 7) {
            for (size_t i = 0; i + 7 <= n; ++i) {
                if (memcmp(ln + i, "[stack]", 7) == 0) {
                    is_host_stack = true;
                    break;
                }
            }
        }
        if (is_host_stack) return;
        // Skip the mmap'd guest stack range so we emit one clean "[stack]" line for it.
        uint64_t addr = 0;
        size_t p = 0;
        while (p < n) {
            char c = ln[p];
            if (c >= '0' && c <= '9') addr = (addr << 4) | (uint64_t)(c - '0');
            else if (c >= 'a' && c <= 'f') addr = (addr << 4) | (uint64_t)(c - 'a' + 10);
            else break;
            p++;
        }
        if (addr >= (uint64_t)sbase && addr < (uint64_t)(sbase + slen)) return;
        sc_write_all(dst, ln, n);
    };
    for (;;) {
        long r = sc(SYS_read, src, (long)in_buf, (long)sizeof(in_buf));
        if (r == -EINTR) continue;
        if (r <= 0) break;
        for (long i = 0; i < r; ++i) {
            if (lpos < sizeof(line) - 1) line[lpos++] = in_buf[i];
            if (in_buf[i] == '\n') {
                flush_line(line, lpos);
                lpos = 0;
            }
        }
    }
    if (lpos > 0) flush_line(line, lpos);
    sc(SYS_close, src);

    char sline[128];
    size_t sp = 0;
    sp += append_hex_u64(sline + sp, (uint64_t)sbase);
    sline[sp++] = '-';
    sp += append_hex_u64(sline + sp, (uint64_t)(sbase + slen));
    static const char kTail[] = " rw-p 00000000 00:00 0 [stack]\n";
    memcpy(sline + sp, kTail, sizeof(kTail) - 1);
    sp += sizeof(kTail) - 1;
    sc_write_all(dst, sline, sp);
    sc(SYS_lseek, dst, 0, SEEK_SET);
    return dst;
}

static long open_virtual_proc_mounts(void) {
    static const char kMounts[] =
        "rootfs / rootfs rw 0 0\n"
        "tmpfs /dev tmpfs rw,nosuid,relatime 0 0\n"
        "/dev/block/system /system ext4 ro,relatime 0 0\n"
        "/dev/block/userdata /data ext4 rw,nosuid,nodev,relatime 0 0\n"
        "proc /proc proc rw,relatime 0 0\n"
        "sysfs /sys sysfs rw,relatime 0 0\n";
    return open_memfd_text("proc_mounts", kMounts);
}

static long open_virtual_proc_meminfo(void) {
    static const char kMeminfo[] =
        "MemTotal:        2097152 kB\n"
        "MemFree:         1400000 kB\n"
        "MemAvailable:    1600000 kB\n"
        "Buffers:           65536 kB\n"
        "Cached:           327680 kB\n"
        "SwapCached:            0 kB\n"
        "Active:           262144 kB\n"
        "Inactive:         131072 kB\n"
        "SwapTotal:       1048576 kB\n"
        "SwapFree:        1048576 kB\n"
        "Dirty:                 0 kB\n"
        "Writeback:             0 kB\n"
        "AnonPages:        196608 kB\n"
        "Mapped:           131072 kB\n"
        "Shmem:             16384 kB\n";
    return open_memfd_text("proc_meminfo", kMeminfo);
}

static long open_virtual_proc_net_dev(void) {
    static const char kNetDev[] =
        "Inter-|   Receive                                                |  Transmit\n"
        " face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n"
        "    lo:       0       0    0    0    0     0          0         0        0       0    0    0    0     0       0          0\n"
        " wlan0:  102400     256    0    0    0     0          0         0    51200     128    0    0    0     0       0          0\n";
    return open_memfd_text("proc_net_dev", kNetDev);
}

static long open_virtual_proc_version(void) {
    static const char kVer[] =
        "Linux version 3.10.0-banyan (banyan@localhost) (gcc version 4.9) #1 SMP PREEMPT\n";
    return open_memfd_text("proc_version", kVer);
}

static long open_virtual_proc_cmdline(void) {
    static const char kCmd[] =
        "androidboot.hardware=banyan androidboot.selinux=permissive console=ttyS0\n";
    return open_memfd_text("proc_cmdline", kCmd);
}

static long open_virtual_input0(void) {
    long fd = sc(SYS_socket, AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return fd;
    struct sockaddr_un au{};
    au.sun_family = AF_UNIX;
    au.sun_path[0] = '\0';
    size_t n = 0;
    if (g_session_id[0]) {
        const char pfx[] = "banyan_input_";
        memcpy(au.sun_path + 1, pfx, sizeof(pfx) - 1);
        n = sizeof(pfx) - 1;
        size_t sl = strlen(g_session_id);
        if (n + sl > sizeof(au.sun_path) - 2) sl = sizeof(au.sun_path) - 2 - n;
        memcpy(au.sun_path + 1 + n, g_session_id, sl);
        n += sl;
    } else {
        const char pfx[] = "banyan_input";
        memcpy(au.sun_path + 1, pfx, sizeof(pfx) - 1);
        n = sizeof(pfx) - 1;
    }
    socklen_t len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + n);
    if (sc(SYS_bind, fd, (long)&au, len) < 0) {
        sc(SYS_close, fd);
        return -ENOENT;
    }
    set_fd_kind(fd, FD_INPUT0);
    return fd;
}

static long handle_fb_ioctl(uint32_t cmd, long arg) {
    if (arg == 0) return -EFAULT;
    if (cmd == 0x4600u /* FBIOGET_VSCREENINFO */) {
        uint8_t out[160];
        memset(out, 0, sizeof(out));
        uint32_t bpp = 32;
        uint32_t yvirt = g_fb_h * 2u;
        uint32_t red_off = 0, red_len = 8, grn_off = 8, grn_len = 8, blu_off = 16, blu_len = 8, tr_off = 24, tr_len = 8;
        uint32_t xmm = 70, ymm = 148;
        uint32_t pixclock = (uint32_t)(1000000000000ULL / (60ULL * (uint64_t)g_fb_w * (uint64_t)g_fb_h));
        memcpy(out + 0, &g_fb_w, 4);
        memcpy(out + 4, &g_fb_h, 4);
        memcpy(out + 8, &g_fb_w, 4);
        memcpy(out + 12, &yvirt, 4);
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
        // ARM64 struct fb_fix_screeninfo is 80 bytes (smem_start is 8-byte unsigned long).
        uint8_t out[80];
        memset(out, 0, sizeof(out));
        memcpy(out, "banyanfb", 8);
        uint32_t line = g_fb_w * 4u;
        uint32_t smem = line * g_fb_h * 2u;
        uint32_t visual_true = 2u;
        memcpy(out + 24, &smem, 4);
        memcpy(out + 36, &visual_true, 4);
        memcpy(out + 48, &line, 4);
        return vu_copy_to_guest(arg, out, sizeof(out));
    }
    return 0;
}

static long handle_ashmem_ioctl(long fd, uint32_t cmd, long arg) {
    uint32_t nr = cmd & 0xffu;
    if (nr == 1 /* ASHMEM_SET_NAME */ || nr == 2 /* ASHMEM_GET_NAME */) return 0;
    if (nr == 3 /* ASHMEM_SET_SIZE */) {
        uint64_t sz = (uint64_t)(uintptr_t)arg;
        if (sz == 0 || sz > 1024ULL * 1024ULL * 1024ULL) return -EINVAL;
        long rc = sc(SYS_ftruncate, fd, (long)sz);
        if (rc == 0 && fd >= 0 && fd < MAX_TRACKED_FDS) g_ashmem_size[fd] = (uint32_t)sz;
        return rc;
    }
    if (nr == 4 /* ASHMEM_GET_SIZE */) {
        if (fd >= 0 && fd < MAX_TRACKED_FDS && g_ashmem_size[fd] > 0) return (long)g_ashmem_size[fd];
        struct stat st{};
        if (sc(SYS_fstat, fd, (long)&st) == 0) return (long)st.st_size;
        return 0;
    }
    if (nr == 5 /* ASHMEM_SET_PROT_MASK */ || nr == 6 /* ASHMEM_GET_PROT_MASK */) return nr == 6 ? (PROT_READ | PROT_WRITE) : 0;
    if (nr == 7 /* ASHMEM_PIN */ || nr == 8 /* ASHMEM_UNPIN */) return 0; /* ASHMEM_NOT_PURGED */
    if (nr == 9 /* ASHMEM_GET_PIN_STATUS */) return 1; /* ASHMEM_IS_PINNED */
    return 0;
}

// ---------- Per-process 64-bit Binder client (pure raw syscalls, zero libc allocation) ----------
struct BinderFreeBlock {
    uint32_t off;
    uint32_t len;
};

struct BinderPendingReply {
    int32_t server_tid;
    int32_t caller_pid;
    int32_t caller_tid;
    uint64_t async_binder_ptr;
    uint8_t active;
};

static uint8_t *g_binder_arena = nullptr;
static size_t g_binder_arena_size = 0;
static int g_binder_arena_pid = 0;
static BinderFreeBlock g_binder_free[256];
static int g_binder_free_count = 0;
static BinderPendingReply g_binder_pending[128];
static uint32_t g_binder_pending_idx = 0;
struct BinderAsyncBuf {
    uint64_t data_addr;
    uint64_t binder_ptr;
};
static BinderAsyncBuf g_async_bufs[256];
static int32_t g_thread_want_reply[128];
struct BinderTidSock {
    int32_t tid;
    int32_t sock;
};
static BinderTidSock g_binder_tid_socks[128];
static std::atomic<int> g_binder_max_threads{0};
static std::atomic<int> g_binder_total_threads{0};
static std::atomic<int> g_binder_idle_threads{0};
static std::atomic<int> g_binder_spawn_requested{0};
struct BinderRefPair {
    uint64_t ptr;
    uint64_t cookie;
};
static uint64_t g_held_local_binders[512];
static uint32_t g_held_local_count = 0;
static BinderRefPair g_pending_refs[256];
static uint32_t g_pending_refs_head = 0;
static uint32_t g_pending_refs_tail = 0;

static void enqueue_pending_ref(uint64_t ptr, uint64_t cookie) {
    g_state_lock.lock();
    uint32_t next = (g_pending_refs_tail + 1u) & 255u;
    if (next != g_pending_refs_head) {
        g_pending_refs[g_pending_refs_tail] = BinderRefPair{ptr, cookie};
        g_pending_refs_tail = next;
    }
    g_state_lock.unlock();
}

static bool dequeue_pending_ref(BinderRefPair &out) {
    g_state_lock.lock();
    if (g_pending_refs_head == g_pending_refs_tail) {
        g_state_lock.unlock();
        return false;
    }
    out = g_pending_refs[g_pending_refs_head];
    g_pending_refs_head = (g_pending_refs_head + 1u) & 255u;
    g_state_lock.unlock();
    return true;
}

static bool mark_local_binder_held(uint64_t binder_ptr) {
    if (binder_ptr == 0) return false;
    g_state_lock.lock();
    for (uint32_t i = 0; i < g_held_local_count; ++i) {
        if (g_held_local_binders[i] == binder_ptr) {
            g_state_lock.unlock();
            return false;
        }
    }
    if (g_held_local_count < 512) {
        g_held_local_binders[g_held_local_count++] = binder_ptr;
    }
    g_state_lock.unlock();
    return true;
}

static void set_thread_want_reply(int32_t tid, bool want) {
    g_state_lock.lock();
    int empty = -1;
    for (int i = 0; i < 128; ++i) {
        if (g_thread_want_reply[i] == tid) {
            if (!want) g_thread_want_reply[i] = 0;
            g_state_lock.unlock();
            return;
        }
        if (empty < 0 && g_thread_want_reply[i] == 0) empty = i;
    }
    if (want && empty >= 0) g_thread_want_reply[empty] = tid;
    g_state_lock.unlock();
}

static bool get_thread_want_reply(int32_t tid) {
    g_state_lock.lock();
    for (int i = 0; i < 128; ++i) {
        if (g_thread_want_reply[i] == tid) {
            g_state_lock.unlock();
            return true;
        }
    }
    g_state_lock.unlock();
    return false;
}

static void close_thread_binder_sock(int32_t tid) {
    int sock = -1;
    g_state_lock.lock();
    for (int i = 0; i < 128; ++i) {
        if (g_binder_tid_socks[i].tid == tid && g_binder_tid_socks[i].sock >= 0) {
            sock = g_binder_tid_socks[i].sock;
            g_binder_tid_socks[i].tid = 0;
            g_binder_tid_socks[i].sock = -1;
            break;
        }
    }
    g_state_lock.unlock();
    if (sock >= 0) sc(SYS_close, sock);
}

static void binder_reset_if_forked() {
    long pid = sc(SYS_getpid);
    if (g_binder_arena_pid != (int)pid) {
        int old_socks[128];
        int n_old = 0;
        g_state_lock.lock();
        if (g_binder_arena_pid != (int)pid) {
            g_binder_arena_pid = (int)pid;
            g_binder_arena = nullptr;
            g_binder_arena_size = 0;
            g_binder_free_count = 0;
            g_held_local_count = 0;
            g_pending_refs_head = 0;
            g_pending_refs_tail = 0;
            /* Preserve g_binder_max_threads across fork() because Zygote may call
             * BINDER_SET_MAX_THREADS before forking system_server / app processes. */
            g_binder_total_threads.store(0, std::memory_order_relaxed);
            g_binder_idle_threads.store(0, std::memory_order_relaxed);
            g_binder_spawn_requested.store(0, std::memory_order_relaxed);
            memset(g_binder_pending, 0, sizeof(g_binder_pending));
            memset(g_async_bufs, 0, sizeof(g_async_bufs));
            memset(g_thread_want_reply, 0, sizeof(g_thread_want_reply));
            for (int i = 0; i < 128; ++i) {
                if (g_binder_tid_socks[i].tid != 0 && g_binder_tid_socks[i].sock >= 0) {
                    old_socks[n_old++] = g_binder_tid_socks[i].sock;
                }
                g_binder_tid_socks[i].tid = 0;
                g_binder_tid_socks[i].sock = -1;
            }
        }
        g_state_lock.unlock();
        for (int i = 0; i < n_old; ++i) sc(SYS_close, old_socks[i]);
    }
}

static uint64_t binder_arena_alloc(size_t need) {
    if (!g_binder_arena || g_binder_arena_size == 0) return 0;
    size_t sz = (need + 7u) & ~size_t(7u);
    if (sz == 0) sz = 8;
    g_state_lock.lock();
    for (int i = 0; i < g_binder_free_count; ++i) {
        if (g_binder_free[i].len >= sz) {
            uint32_t off = g_binder_free[i].off;
            if (g_binder_free[i].len == sz) {
                g_binder_free[i] = g_binder_free[--g_binder_free_count];
            } else {
                g_binder_free[i].off += (uint32_t)sz;
                g_binder_free[i].len -= (uint32_t)sz;
            }
            g_state_lock.unlock();
            return (uint64_t)(uintptr_t)(g_binder_arena + off);
        }
    }
    g_state_lock.unlock();
    return 0;
}

static void binder_arena_free(uint64_t ptr, uint32_t approx_len) {
    if (!g_binder_arena || ptr < (uint64_t)(uintptr_t)g_binder_arena) return;
    uint64_t off64 = ptr - (uint64_t)(uintptr_t)g_binder_arena;
    if (off64 >= g_binder_arena_size) return;
    (void)approx_len;
    // Simple bump reset safety: track per-alloc header right before payload!
    if (off64 < 8) return;
    uint32_t sz = 0;
    memcpy(&sz, g_binder_arena + off64 - 8, 4);
    uint32_t real_off = (uint32_t)(off64 - 8);
    if (sz == 0 || real_off + sz > g_binder_arena_size) return;
    g_state_lock.lock();
    // Coalesce with adjacent blocks.
    for (int i = 0; i < g_binder_free_count; ) {
        if (g_binder_free[i].off + g_binder_free[i].len == real_off) {
            real_off = g_binder_free[i].off;
            sz += g_binder_free[i].len;
            g_binder_free[i] = g_binder_free[--g_binder_free_count];
            continue;
        }
        if (real_off + sz == g_binder_free[i].off) {
            sz += g_binder_free[i].len;
            g_binder_free[i] = g_binder_free[--g_binder_free_count];
            continue;
        }
        ++i;
    }
    if (g_binder_free_count < 256) {
        g_binder_free[g_binder_free_count++] = BinderFreeBlock{real_off, sz};
    }
    g_state_lock.unlock();
}

static uint64_t binder_arena_alloc_tagged(size_t payload_sz) {
    size_t total = ((payload_sz + 8u + 7u) & ~size_t(7u));
    uint64_t raw = binder_arena_alloc(total);
    if (!raw) return 0;
    uint32_t sz32 = (uint32_t)total;
    memcpy((void *)(uintptr_t)raw, &sz32, 4);
    return raw + 8u;
}

static long connect_binder_broker_raw() {
    if (!g_binder_sock_path[0]) return -ENOENT;
    long fd = sc(SYS_socket, AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return fd;
    struct sockaddr_un au{};
    au.sun_family = AF_UNIX;
    size_t sl = strlen(g_binder_sock_path);
    if (sl >= sizeof(au.sun_path)) {
        sc(SYS_close, fd);
        return -ENAMETOOLONG;
    }
    memcpy(au.sun_path, g_binder_sock_path, sl + 1);
    long rc = sc(SYS_connect, fd, (long)&au, (long)sizeof(au));
    if (rc < 0) {
        sc(SYS_close, fd);
        return rc;
    }
    return fd;
}

static long connect_binder_broker() {
    long fd = connect_binder_broker_raw();
    if (fd >= 0) set_fd_kind(fd, FD_BINDER);
    return fd;
}

static long get_thread_binder_sock(long fallback_fd) {
    binder_reset_if_forked();
    const int32_t my_tid = (int32_t)sc(SYS_gettid);
    g_state_lock.lock();
    for (int i = 0; i < 128; ++i) {
        if (g_binder_tid_socks[i].tid == my_tid && g_binder_tid_socks[i].sock >= 0) {
            long s = g_binder_tid_socks[i].sock;
            g_state_lock.unlock();
            return s;
        }
    }
    g_state_lock.unlock();
    long nfd = connect_binder_broker_raw();
    if (nfd < 0) return fallback_fd;
    g_state_lock.lock();
    int empty = -1;
    for (int i = 0; i < 128; ++i) {
        if (g_binder_tid_socks[i].tid == my_tid && g_binder_tid_socks[i].sock >= 0) {
            long existing = g_binder_tid_socks[i].sock;
            g_state_lock.unlock();
            sc(SYS_close, nfd);
            return existing;
        }
        if (empty < 0 && g_binder_tid_socks[i].tid == 0) empty = i;
    }
    if (empty >= 0) {
        g_binder_tid_socks[empty] = BinderTidSock{my_tid, (int32_t)nfd};
        g_state_lock.unlock();
        return nfd;
    }
    g_state_lock.unlock();
    sc(SYS_close, nfd);
    return fallback_fd;
}

static long binder_rpc_simple(long sock, uint32_t op, uint64_t target, uint64_t cookie, int32_t pid, int32_t tid) {
    banyan::binder64::BrokerHeader64 h{};
    h.op = op;
    h.target = target;
    h.cookie = cookie;
    h.pid = pid;
    h.tid = tid;
    if (sc_send_all(sock, &h, sizeof(h)) < 0) return -EPIPE;
    int32_t rc = 0;
    if (sc_recv_all(sock, &rc, sizeof(rc)) < 0) return -EPIPE;
    return rc;
}

static void record_pending_reply(int32_t server_tid, int32_t caller_pid, int32_t caller_tid, uint64_t async_ptr) {
    g_state_lock.lock();
    for (int i = 0; i < 128; ++i) {
        if (!g_binder_pending[i].active) {
            g_binder_pending[i] = BinderPendingReply{server_tid, caller_pid, caller_tid, async_ptr, 1};
            g_state_lock.unlock();
            return;
        }
    }
    uint32_t idx = (g_binder_pending_idx++) & 127u;
    g_binder_pending[idx] = BinderPendingReply{server_tid, caller_pid, caller_tid, async_ptr, 1};
    g_state_lock.unlock();
}

static void record_async_buf(uint64_t data_addr, uint64_t binder_ptr) {
    if (data_addr == 0 || binder_ptr == 0) return;
    g_state_lock.lock();
    for (int i = 0; i < 256; ++i) {
        if (g_async_bufs[i].data_addr == 0) {
            g_async_bufs[i] = BinderAsyncBuf{data_addr, binder_ptr};
            g_state_lock.unlock();
            return;
        }
    }
    g_state_lock.unlock();
}

static uint64_t pop_async_buf(uint64_t data_addr) {
    if (data_addr == 0) return 0;
    g_state_lock.lock();
    for (int i = 0; i < 256; ++i) {
        if (g_async_bufs[i].data_addr == data_addr) {
            uint64_t bp = g_async_bufs[i].binder_ptr;
            g_async_bufs[i].data_addr = 0;
            g_async_bufs[i].binder_ptr = 0;
            g_state_lock.unlock();
            return bp;
        }
    }
    g_state_lock.unlock();
    return 0;
}

static bool pop_pending_reply(int32_t server_tid, BinderPendingReply &out) {
    g_state_lock.lock();
    for (int i = 0; i < 128; ++i) {
        if (g_binder_pending[i].active && g_binder_pending[i].server_tid == server_tid &&
            g_binder_pending[i].async_binder_ptr == 0) {
            out = g_binder_pending[i];
            g_binder_pending[i].active = 0;
            g_state_lock.unlock();
            return true;
        }
    }
    g_state_lock.unlock();
    return false;
}

static bool pop_pending_async(int32_t server_tid, BinderPendingReply &out) {
    g_state_lock.lock();
    for (int i = 0; i < 128; ++i) {
        if (g_binder_pending[i].active && g_binder_pending[i].server_tid == server_tid &&
            g_binder_pending[i].async_binder_ptr != 0) {
            out = g_binder_pending[i];
            g_binder_pending[i].active = 0;
            g_state_lock.unlock();
            return true;
        }
    }
    g_state_lock.unlock();
    return false;
}

static long handle_binder_write_read(long guest_fd, long guest_bwr_ptr) {
    binder_reset_if_forked();
    const long fd = get_thread_binder_sock(guest_fd);
    banyan::binder64::BinderWriteRead64 bwr{};
    if (vu_copy_from_guest(&bwr, guest_bwr_ptr, sizeof(bwr)) < 0) return -EFAULT;

    const int32_t my_pid = (int32_t)sc(SYS_getpid);
    const int32_t my_tid = (int32_t)sc(SYS_gettid);
    uint8_t br_buf[1024];
    size_t br_used = 0;
    auto push_u32 = [&](uint32_t v) {
        if (br_used + 4 <= sizeof(br_buf)) {
            memcpy(br_buf + br_used, &v, 4);
            br_used += 4;
        }
    };
    auto push_bytes = [&](const void *p, size_t n) {
        if (br_used + n <= sizeof(br_buf)) {
            memcpy(br_buf + br_used, p, n);
            br_used += n;
        }
    };

    const size_t max_br = (bwr.read_size > 0 && (size_t)bwr.read_size < sizeof(br_buf))
        ? (size_t)bwr.read_size
        : sizeof(br_buf);

    // Drain any queued BR_INCREFS/BR_ACQUIRE pairs first (never truncating mid-command).
    while (bwr.read_size > 0 && bwr.read_buffer != 0 && br_used + 44 <= max_br) {
        BinderRefPair rp{};
        if (!dequeue_pending_ref(rp)) break;
        push_u32(banyan::binder64::kBrIncrefs);
        push_bytes(&rp, 16);
        push_u32(banyan::binder64::kBrAcquire);
        push_bytes(&rp, 16);
    }

    bool want_reply = false;
    bool sent_reply = false;

    if (bwr.write_size > 0 && bwr.write_buffer != 0) {
        size_t wsize = (size_t)bwr.write_size;
        if (wsize > 65536) wsize = 65536;
        uint8_t wbuf[4096];
        size_t pos = 0;
        while (pos + 4 <= wsize) {
            uint32_t cmd = 0;
            if (vu_copy_from_guest(&cmd, (long)(bwr.write_buffer + pos), 4) < 0) break;
            pos += 4;
            uint32_t payload_sz = (cmd >> 16) & 0x3fffu;
            if (pos + payload_sz > wsize) break;

            if (cmd == banyan::binder64::kBcTransaction || cmd == banyan::binder64::kBcReply) {
                banyan::binder64::BinderTxnData64 tr{};
                if (payload_sz != sizeof(tr)) break;
                if (vu_copy_from_guest(&tr, (long)(bwr.write_buffer + pos), sizeof(tr)) < 0) break;
                pos += sizeof(tr);

                bool is_reply = (cmd == banyan::binder64::kBcReply);
                bool is_oneway = (tr.flags & banyan::binder64::kTfOneWay) != 0;

                uint8_t data_stack[16384];
                uint8_t *data_ptr = data_stack;
                uint64_t data_mmap = 0;
                size_t dlen = (size_t)tr.data_size;
                if (dlen > 16u * 1024u * 1024u) dlen = 16u * 1024u * 1024u;
                if (dlen > sizeof(data_stack)) {
                    long m = sc(SYS_mmap, 0, (long)((dlen + 4095u) & ~4095u), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
                    if (m > 0 || m < -4096) {
                        data_mmap = (uint64_t)m;
                        data_ptr = (uint8_t *)data_mmap;
                    } else {
                        dlen = 0;
                    }
                }
                if (dlen > 0 && tr.data_ptr != 0) {
                    (void)vu_copy_from_guest(data_ptr, (long)tr.data_ptr, dlen);
                }

                uint64_t offs_stack[128];
                size_t olen = (size_t)tr.offsets_size;
                if (olen > sizeof(offs_stack)) olen = sizeof(offs_stack);
                size_t off_count = olen / 8u;
                if (off_count > 0 && tr.offsets_ptr != 0) {
                    (void)vu_copy_from_guest(offs_stack, (long)tr.offsets_ptr, off_count * 8u);
                }

                int send_fds[32];
                uint32_t fd_count = 0;
                struct { uint64_t ptr; uint64_t cookie; } new_refs[16];
                uint32_t new_ref_count = 0;
                for (size_t i = 0; i < off_count; ++i) {
                    uint64_t off = offs_stack[i];
                    if (off + sizeof(banyan::binder64::FlatBinderObject64) > dlen) continue;
                    banyan::binder64::FlatBinderObject64 obj{};
                    memcpy(&obj, data_ptr + off, sizeof(obj));
                    if (obj.type == banyan::binder64::kBinderTypeFd && fd_count < 32) {
                        send_fds[fd_count++] = (int)obj.binder;
                    } else if (obj.type == banyan::binder64::kBinderTypeBinder && obj.binder != 0 && obj.cookie != 0) {
                        if (new_ref_count < 16 && mark_local_binder_held(obj.binder)) {
                            new_refs[new_ref_count].ptr = obj.binder;
                            new_refs[new_ref_count].cookie = obj.cookie;
                            new_ref_count++;
                        }
                    }
                }

                banyan::binder64::BrokerHeader64 hdr{};
                hdr.code = tr.code;
                hdr.flags = tr.flags;
                hdr.pid = my_pid;
                hdr.tid = my_tid;
                hdr.euid = g_fake_euid;
                hdr.target = tr.target;
                hdr.cookie = tr.cookie;
                hdr.data_len = (uint32_t)dlen;
                hdr.offsets_len = (uint32_t)(off_count * 8u);
                hdr.fd_count = fd_count;

                if (is_reply) {
                    BinderPendingReply pr{};
                    if (pop_pending_reply(my_tid, pr)) {
                        hdr.op = (uint32_t)banyan::binder64::BrokerOp::SendReply;
                        hdr.reply_pid = pr.caller_pid;
                        hdr.reply_tid = pr.caller_tid;
                    } else {
                        hdr.op = (uint32_t)banyan::binder64::BrokerOp::SendReply;
                    }
                    sent_reply = true;
                } else {
                    hdr.op = (uint32_t)banyan::binder64::BrokerOp::SendTransaction;
                }

                long r = sc_send_all(fd, &hdr, sizeof(hdr));
                if (r == 0 && dlen > 0) r = sc_send_all(fd, data_ptr, dlen);
                if (r == 0 && off_count > 0) r = sc_send_all(fd, offs_stack, off_count * 8u);
                if (r == 0 && fd_count > 0) r = sc_send_fds(fd, send_fds, fd_count);

                if (data_mmap) {
                    sc(SYS_munmap, (long)data_mmap, (long)((dlen + 4095u) & ~4095u));
                }

                int32_t ack = -EPIPE;
                if (r == 0) (void)sc_recv_all(fd, &ack, sizeof(ack));
                if (ack == 0) {
                    for (uint32_t ri = 0; ri < new_ref_count; ++ri) {
                        if (bwr.read_size > 0 && br_used + 44 <= max_br) {
                            push_u32(banyan::binder64::kBrIncrefs);
                            push_bytes(&new_refs[ri], 16);
                            push_u32(banyan::binder64::kBrAcquire);
                            push_bytes(&new_refs[ri], 16);
                        } else {
                            enqueue_pending_ref(new_refs[ri].ptr, new_refs[ri].cookie);
                        }
                    }
                    if (br_used + 4 <= max_br) {
                        push_u32(banyan::binder64::kBrTransactionComplete);
                    }
                    if (!is_reply && !is_oneway) {
                        want_reply = true;
                        set_thread_want_reply(my_tid, true);
                    }
                } else {
                    push_u32(banyan::binder64::kBrDeadReply);
                    set_thread_want_reply(my_tid, false);
                }
            } else if (cmd == banyan::binder64::kBcFreeBuffer) {
                uint64_t ptr = 0;
                if (payload_sz == 8) {
                    (void)vu_copy_from_guest(&ptr, (long)(bwr.write_buffer + pos), 8);
                }
                pos += payload_sz;
                binder_arena_free(ptr, 0);
                // Match the freed buffer pointer directly (freeBuffer may run on any thread).
                uint64_t async_bp = pop_async_buf(ptr);
                if (async_bp != 0) {
                    (void)binder_rpc_simple(fd, (uint32_t)banyan::binder64::BrokerOp::AsyncDone, async_bp, 0, my_pid, my_tid);
                } else {
                    BinderPendingReply pr{};
                    if (pop_pending_async(my_tid, pr)) {
                        (void)binder_rpc_simple(fd, (uint32_t)banyan::binder64::BrokerOp::AsyncDone, pr.async_binder_ptr, 0, my_pid, my_tid);
                    }
                }
            } else if (cmd == banyan::binder64::kBcRequestDeathNotification && payload_sz == 12) {
                banyan::binder64::HandleCookiePacked64 hc{};
                (void)vu_copy_from_guest(&hc, (long)(bwr.write_buffer + pos), sizeof(hc));
                pos += payload_sz;
                (void)binder_rpc_simple(fd, (uint32_t)banyan::binder64::BrokerOp::RequestDeath, hc.handle, hc.cookie, my_pid, my_tid);
            } else if (cmd == banyan::binder64::kBcClearDeathNotification && payload_sz == 12) {
                banyan::binder64::HandleCookiePacked64 hc{};
                (void)vu_copy_from_guest(&hc, (long)(bwr.write_buffer + pos), sizeof(hc));
                pos += payload_sz;
                (void)binder_rpc_simple(fd, (uint32_t)banyan::binder64::BrokerOp::ClearDeath, hc.handle, hc.cookie, my_pid, my_tid);
                push_u32(banyan::binder64::kBrClearDeathNotificationDone);
                uint64_t c = hc.cookie;
                push_bytes(&c, 8);
            } else if (cmd == banyan::binder64::kBcEnterLooper) {
                pos += payload_sz;
                g_binder_total_threads.fetch_add(1, std::memory_order_relaxed);
            } else if (cmd == banyan::binder64::kBcRegisterLooper) {
                pos += payload_sz;
                g_binder_total_threads.fetch_add(1, std::memory_order_relaxed);
                int req = g_binder_spawn_requested.load(std::memory_order_relaxed);
                while (req > 0 && !g_binder_spawn_requested.compare_exchange_weak(
                    req, req - 1, std::memory_order_relaxed)) {}
            } else if (cmd == banyan::binder64::kBcExitLooper) {
                pos += payload_sz;
                int tot = g_binder_total_threads.load(std::memory_order_relaxed);
                while (tot > 0 && !g_binder_total_threads.compare_exchange_weak(
                    tot, tot - 1, std::memory_order_relaxed)) {}
            } else {
                // BC_INCREFS/ACQUIRE/RELEASE/DECREFS/DEAD_BINDER_DONE
                (void)wbuf;
                pos += payload_sz;
            }
        }
        bwr.write_consumed = (int64_t)pos;
    }

    (void)sent_reply;

    if (!want_reply && bwr.read_size > 0 && bwr.read_buffer != 0 && br_used == 0) {
        want_reply = get_thread_want_reply(my_tid);
    }
    if (bwr.read_size > 0 && bwr.read_buffer != 0 && br_used == 0) {
        banyan::binder64::BrokerHeader64 req{};
        req.op = want_reply
            ? (uint32_t)banyan::binder64::BrokerOp::RecvReply
            : (uint32_t)banyan::binder64::BrokerOp::RecvTransaction;
        req.pid = my_pid;
        req.tid = my_tid;
        req.flags = want_reply ? 5000u : 250u;

        banyan::binder64::BrokerHeader64 resp{};
        if (!want_reply) g_binder_idle_threads.fetch_add(1, std::memory_order_relaxed);
        const long sr_ok = (sc_send_all(fd, &req, sizeof(req)) == 0 && sc_recv_all(fd, &resp, sizeof(resp)) == 0) ? 0 : -1;
        if (!want_reply) g_binder_idle_threads.fetch_sub(1, std::memory_order_relaxed);
        if (sr_ok == 0) {
            if (resp.op == 0xFFFFFFFFu) {
                set_thread_want_reply(my_tid, false);
                push_u32(banyan::binder64::kBrDeadReply);
            } else if (resp.op == 0xFFFFFFFEu) {
                push_u32(banyan::binder64::kBrDeadBinder);
                uint64_t c = resp.cookie;
                push_bytes(&c, 8);
            } else if (resp.op == req.op) {
                uint64_t data_addr = 0;
                uint64_t offs_addr = 0;
                if (resp.data_len > 0) {
                    data_addr = binder_arena_alloc_tagged(resp.data_len);
                    if (data_addr) {
                        (void)sc_recv_all(fd, (void *)(uintptr_t)data_addr, resp.data_len);
                    } else {
                        char eb[96];
                        int en = snprintf(eb, sizeof(eb), "[binder64-err] arena OOM dlen=%u pid=%d\n", resp.data_len, my_pid);
                        if (en > 0) sc_write_all(2, eb, (size_t)en);
                    }
                }
                if (resp.offsets_len > 0) {
                    offs_addr = binder_arena_alloc_tagged(resp.offsets_len);
                    if (offs_addr) {
                        (void)sc_recv_all(fd, (void *)(uintptr_t)offs_addr, resp.offsets_len);
                    } else {
                        char eb[96];
                        int en = snprintf(eb, sizeof(eb), "[binder64-err] arena OOM olen=%u pid=%d\n", resp.offsets_len, my_pid);
                        if (en > 0) sc_write_all(2, eb, (size_t)en);
                    }
                }
                if (resp.fd_count > 0 && resp.fd_count <= 32) {
                    int rfds[32];
                    if (sc_recv_fds(fd, resp.fd_count, rfds) == 0 && data_addr && offs_addr) {
                        size_t off_n = resp.offsets_len / 8u;
                        size_t fi = 0;
                        for (size_t i = 0; i < off_n && fi < resp.fd_count; ++i) {
                            uint64_t off = 0;
                            memcpy(&off, (void *)(uintptr_t)(offs_addr + i * 8u), 8);
                            if (off + sizeof(banyan::binder64::FlatBinderObject64) > resp.data_len) continue;
                            banyan::binder64::FlatBinderObject64 obj{};
                            memcpy(&obj, (void *)(uintptr_t)(data_addr + off), sizeof(obj));
                            if (obj.type == banyan::binder64::kBinderTypeFd) {
                                obj.binder = (uint64_t)rfds[fi++];
                                memcpy((void *)(uintptr_t)(data_addr + off), &obj, sizeof(obj));
                            }
                        }
                    }
                }
                banyan::binder64::BinderTxnData64 tr{};
                tr.target = resp.target;
                tr.cookie = resp.cookie;
                tr.code = resp.code;
                tr.flags = resp.flags;
                tr.sender_pid = resp.pid;
                tr.sender_euid = resp.euid;
                tr.data_size = resp.data_len;
                tr.offsets_size = resp.offsets_len;
                tr.data_ptr = data_addr;
                tr.offsets_ptr = offs_addr;

                if (want_reply) {
                    set_thread_want_reply(my_tid, false);
                    push_u32(banyan::binder64::kBrReply);
                    push_bytes(&tr, sizeof(tr));
                } else {
                    if (!(resp.flags & banyan::binder64::kTfOneWay)) {
                        record_pending_reply(my_tid, resp.pid, resp.tid, 0);
                    } else if (resp.target != 0 && resp.data_len > 0) {
                        if (data_addr != 0) record_async_buf(data_addr, resp.target);
                        else record_pending_reply(my_tid, 0, 0, resp.target);
                    }
                    const int max_t = g_binder_max_threads.load(std::memory_order_relaxed);
                    const int idle_now = g_binder_idle_threads.load(std::memory_order_relaxed);
                    const int tot_now = g_binder_total_threads.load(std::memory_order_relaxed);
                    const int req_now = g_binder_spawn_requested.load(std::memory_order_relaxed);
                    if (max_t > 0 && br_used + 4u + 4u + sizeof(tr) <= max_br &&
                        idle_now <= 0 && (tot_now + req_now) < max_t) {
                        const int sp = g_binder_spawn_requested.fetch_add(1, std::memory_order_relaxed) + 1;
                        if (tot_now + sp <= 4) {
                            char sb[96];
                            int sn = snprintf(sb, sizeof(sb), "[binder64] BR_SPAWN_LOOPER pid=%d tot=%d req=%d max=%d\n",
                                              my_pid, tot_now, sp, max_t);
                            if (sn > 0) sc_write_all(2, sb, (size_t)sn);
                        }
                        push_u32(banyan::binder64::kBrSpawnLooper);
                    }
                    push_u32(banyan::binder64::kBrTransaction);
                    push_bytes(&tr, sizeof(tr));
                }
            } else {
                push_u32(banyan::binder64::kBrNoop);
            }
        } else {
            push_u32(banyan::binder64::kBrNoop);
        }
    }

    if (bwr.read_size > 0 && bwr.read_buffer != 0 && br_used > 0) {
        size_t copy_n = br_used;
        if (copy_n > (size_t)bwr.read_size) copy_n = (size_t)bwr.read_size;
        (void)vu_copy_to_guest((long)bwr.read_buffer, br_buf, copy_n);
        bwr.read_consumed = (int64_t)copy_n;
    }

    (void)vu_copy_to_guest(guest_bwr_ptr, &bwr, sizeof(bwr));
    return 0;
}

static long handle_binder_ioctl(long fd, uint32_t cmd, long arg) {
    if (cmd == banyan::binder64::kIoctlBinderVersion) {
        int32_t ver = (int32_t)banyan::binder64::kProtocolVersion;
        if (arg == 0) return -EFAULT;
        return vu_copy_to_guest(arg, &ver, 4);
    }
    if (cmd == banyan::binder64::kIoctlBinderSetContextMgr) {
        int32_t my_pid = (int32_t)sc(SYS_getpid);
        int32_t my_tid = (int32_t)sc(SYS_gettid);
        long s = get_thread_binder_sock(fd);
        return binder_rpc_simple(s, (uint32_t)banyan::binder64::BrokerOp::SetContextMgr, 0, 0, my_pid, my_tid);
    }
    if (cmd == banyan::binder64::kIoctlBinderWriteRead) {
        return handle_binder_write_read(fd, arg);
    }
    if (cmd == banyan::binder64::kIoctlBinderThreadExit) {
        int32_t my_tid = (int32_t)sc(SYS_gettid);
        set_thread_want_reply(my_tid, false);
        close_thread_binder_sock(my_tid);
        return 0;
    }
    if (cmd == banyan::binder64::kIoctlBinderSetMaxThreads || cmd == 0x40086205u) {
        uint32_t mx = 0;
        if (arg != 0 && vu_copy_from_guest(&mx, arg, 4) == 0) {
            if (mx > 15u) mx = 15u;
            g_binder_max_threads.store((int)mx, std::memory_order_relaxed);
            char sb[80];
            int sn = snprintf(sb, sizeof(sb), "[binder64] SET_MAX_THREADS pid=%d max=%u\n", (int)sc(SYS_getpid), mx);
            if (sn > 0) sc_write_all(2, sb, (size_t)sn);
        }
        return 0;
    }
    // SET_IDLE_TIMEOUT, SET_IDLE_PRIORITY
    return 0;
}

static inline long guest_tid_compat(long real_tid) {
    // AOSP 5.1.1 bionic stores mutex owner TIDs in 16 bits (expects kernel pid_max <= 32768).
    // On desktop Linux (pid_max = 4194304), fold >32767 TIDs into [100..30099] so recursive mutexes never self-deadlock.
    if (real_tid > 0 && real_tid <= 32767) return real_tid;
    return 100 + (real_tid % 30000);
}

static void (*g_guest_segv_action)(int, siginfo_t *, void *) = nullptr;
static void segv_spy_write(const char *s, size_t n) {
    sc_write_all(2, s, n);
    if (g_log_main_fd >= 0) sc_write_all(g_log_main_fd, s, n);
}
static void segv_spy_handler(int sig, siginfo_t *si, void *vuc) {
    uintptr_t fa = si ? (uintptr_t)si->si_addr : 0;
#if defined(__aarch64__)
    if (sig == SIGUSR2 || fa == 0xb8u || (fa < 0x1000u && fa != 0)) {
        ucontext_t *uc = (ucontext_t *)vuc;
        uintptr_t pc = (uintptr_t)uc->uc_mcontext.pc;
        uintptr_t lr = (uintptr_t)uc->uc_mcontext.regs[30];
        char buf[256];
        int n = snprintf(buf, sizeof(buf),
                         "\n[SEGV-ARM64] sig=%d fa=0x%lx pc=0x%lx lr=0x%lx x0=0x%lx x1=0x%lx x8=0x%lx x19=0x%lx\n",
                         sig, (unsigned long)fa, (unsigned long)pc, (unsigned long)lr,
                         (unsigned long)uc->uc_mcontext.regs[0], (unsigned long)uc->uc_mcontext.regs[1],
                         (unsigned long)uc->uc_mcontext.regs[8], (unsigned long)uc->uc_mcontext.regs[19]);
        if (n > 0) segv_spy_write(buf, (size_t)n);
        long mfd = sc(SYS_openat, AT_FDCWD, (long)"/proc/self/maps", O_RDONLY | O_CLOEXEC, 0);
        if (mfd >= 0) {
            char mbuf[4096];
            char line[512];
            size_t lp = 0;
            long r;
            while ((r = sc(SYS_read, mfd, (long)mbuf, (long)sizeof(mbuf))) > 0) {
                for (long i = 0; i < r; ++i) {
                    if (lp < sizeof(line) - 1) line[lp++] = mbuf[i];
                    if (mbuf[i] == '\n') {
                        line[lp] = '\0';
                        unsigned long lo = 0, hi = 0;
                        if (sscanf(line, "%lx-%lx", &lo, &hi) == 2 &&
                            ((pc >= lo && pc < hi) || (lr >= lo && lr < hi))) {
                            segv_spy_write("[SEGV-MAP] ", 11);
                            segv_spy_write(line, lp);
                        }
                        lp = 0;
                    }
                }
            }
            sc(SYS_close, mfd);
        }
        if (sig == SIGUSR2) return;
    }
#else
    if (fa == 1u || fa == 0x200001u || (fa > 0 && fa < 0x1000000u && (fa & 0xffffu) == 1u)) {
        ucontext_t *uc = (ucontext_t *)vuc;
        const auto *gr = uc->uc_mcontext.gregs;
        char buf[512];
        int n = snprintf(buf, sizeof(buf),
                         "\n[SEGV-SPY] fa=0x%lx rip=0x%llx rsp=0x%llx rax=0x%llx rbx=0x%llx rcx=0x%llx rdx=0x%llx rsi=0x%llx rdi=0x%llx rbp=0x%llx r12=0x%llx r13=0x%llx r14=0x%llx r15=0x%llx\n",
                         (unsigned long)fa,
                         (unsigned long long)gr[REG_RIP], (unsigned long long)gr[REG_RSP],
                         (unsigned long long)gr[REG_RAX], (unsigned long long)gr[REG_RBX],
                         (unsigned long long)gr[REG_RCX], (unsigned long long)gr[REG_RDX],
                         (unsigned long long)gr[REG_RSI], (unsigned long long)gr[REG_RDI],
                         (unsigned long long)gr[REG_RBP], (unsigned long long)gr[REG_R12],
                         (unsigned long long)gr[REG_R13], (unsigned long long)gr[REG_R14],
                         (unsigned long long)gr[REG_R15]);
        if (n > 0) sc_write_all(2, buf, (size_t)n);
        long mfd = sc(SYS_openat, AT_FDCWD, (long)"/proc/self/maps", O_RDONLY | O_CLOEXEC, 0);
        if (mfd >= 0) {
            char mbuf[4096];
            long r;
            uintptr_t rip = (uintptr_t)gr[REG_RIP];
            uintptr_t rbp = (uintptr_t)gr[REG_RBP];
            (void)rbp;
            char line[512];
            size_t lp = 0;
            while ((r = sc(SYS_read, mfd, (long)mbuf, (long)sizeof(mbuf))) > 0) {
                for (long i = 0; i < r; ++i) {
                    if (lp < sizeof(line) - 1) line[lp++] = mbuf[i];
                    if (mbuf[i] == '\n') {
                        line[lp] = '\0';
                        unsigned long lo = 0, hi = 0;
                        if (sscanf(line, "%lx-%lx", &lo, &hi) == 2) {
                            if (rip >= lo && rip < hi) {
                                sc_write_all(2, "[SEGV-MAP] ", 11);
                                sc_write_all(2, line, lp);
                            }
                        }
                        lp = 0;
                    }
                }
            }
            sc(SYS_close, mfd);
        }
        // Dump stack words near RSP to see return addresses.
        uint64_t *sp = (uint64_t *)(uintptr_t)gr[REG_RSP];
        for (int i = 0; i < 8; ++i) {
            int wn = snprintf(buf, sizeof(buf), "[SEGV-STK+%02x] 0x%016llx\n", i * 8, (unsigned long long)sp[i]);
            if (wn > 0) sc_write_all(2, buf, (size_t)wn);
        }
        sc(SYS_exit_group, 139);
    }
#endif
    if (g_guest_segv_action) g_guest_segv_action(sig, si, vuc);
}
static int g_trace_segv = 0;

static long banyan_vfs_syscall(const vu_call *call, int *handled) {
    if (!g_vfs_enabled) return 0;

    char guest[BANYAN_VFS_MAX_PATH];
    char host[BANYAN_VFS_MAX_PATH];
    long nr = call->nr;
    const long *a = call->args;

    if (g_trace_segv && nr == SYS_rt_sigaction && a[0] == SIGSEGV && a[1] != 0) {
        struct ksa64 { void *h; unsigned long flags; void *restorer; uint64_t mask; };
        ksa64 req{};
        if (vu_copy_from_guest(&req, a[1], sizeof(req)) == 0 &&
            req.h != (void *)SIG_DFL && req.h != (void *)SIG_IGN && req.h != (void *)segv_spy_handler) {
            g_guest_segv_action = (void (*)(int, siginfo_t *, void *))req.h;
            req.h = (void *)segv_spy_handler;
            req.flags |= SA_SIGINFO;
            *handled = 1;
            return sc(SYS_rt_sigaction, SIGSEGV, (long)&req, a[2], a[3]);
        }
    }

    if (nr == SYS_gettid) {
        *handled = 1;
        return guest_tid_compat(sc(SYS_gettid));
    }
    if (nr == SYS_set_tid_address) {
        *handled = 1;
        return guest_tid_compat(sc(SYS_set_tid_address, a[0]));
    }
    if (nr == SYS_tgkill) {
        long real_pid = sc(SYS_getpid);
        long real_tid = sc(SYS_gettid);
        if (a[0] == real_pid && a[1] == guest_tid_compat(real_tid)) {
            *handled = 1;
            return sc(SYS_tgkill, real_pid, real_tid, a[2]);
        }
        return 0;
    }

    // Root identity spoofing so Android system daemons (servicemanager, installd, surfaceflinger, app_process64) run rootless.
    if (nr == SYS_sched_getparam || nr == SYS_sched_getscheduler || nr == SYS_sched_setscheduler) {
        long real_tid = sc(SYS_gettid);
        if (a[0] == guest_tid_compat(real_tid)) {
            *handled = 1;
            return sc(nr, real_tid, a[1], a[2]);
        }
        return 0;
    }
    if (nr == SYS_getuid) { *handled = 1; return (long)g_fake_ruid; }
    if (nr == SYS_geteuid) { *handled = 1; return (long)g_fake_euid; }
    if (nr == SYS_getgid) { *handled = 1; return (long)g_fake_rgid; }
    if (nr == SYS_getegid) { *handled = 1; return (long)g_fake_egid; }
    if (nr == SYS_setuid) {
        g_fake_ruid = g_fake_euid = g_fake_suid = (uint32_t)a[0];
        *handled = 1;
        return 0;
    }
    if (nr == SYS_setgid) {
        g_fake_rgid = g_fake_egid = g_fake_sgid = (uint32_t)a[0];
        *handled = 1;
        return 0;
    }
    if (nr == SYS_setreuid) {
        if ((int32_t)a[0] != -1) g_fake_ruid = (uint32_t)a[0];
        if ((int32_t)a[1] != -1) g_fake_euid = (uint32_t)a[1];
        *handled = 1;
        return 0;
    }
    if (nr == SYS_setregid) {
        if ((int32_t)a[0] != -1) g_fake_rgid = (uint32_t)a[0];
        if ((int32_t)a[1] != -1) g_fake_egid = (uint32_t)a[1];
        *handled = 1;
        return 0;
    }
    if (nr == SYS_setresuid) {
        if ((int32_t)a[0] != -1) g_fake_ruid = (uint32_t)a[0];
        if ((int32_t)a[1] != -1) g_fake_euid = (uint32_t)a[1];
        if ((int32_t)a[2] != -1) g_fake_suid = (uint32_t)a[2];
        *handled = 1;
        return 0;
    }
    if (nr == SYS_setresgid) {
        if ((int32_t)a[0] != -1) g_fake_rgid = (uint32_t)a[0];
        if ((int32_t)a[1] != -1) g_fake_egid = (uint32_t)a[1];
        if ((int32_t)a[2] != -1) g_fake_sgid = (uint32_t)a[2];
        *handled = 1;
        return 0;
    }
    if (nr == SYS_setgroups ||
        nr == SYS_capset || nr == SYS_fchown || nr == SYS_fchownat || nr == SYS_fchmod || nr == SYS_fchmodat ||
#ifdef SYS_chmod
        nr == SYS_chmod ||
#endif
#ifdef SYS_chown
        nr == SYS_chown ||
#endif
#ifdef SYS_lchown
        nr == SYS_lchown ||
#endif
        nr == SYS_unshare || nr == SYS_mount || nr == SYS_umount2 || nr == SYS_setpriority || nr == SYS_setrlimit || nr == SYS_settimeofday) {
        *handled = 1;
        return 0;
    }
    if (nr == SYS_prctl) {
        long opt = a[0];
        if (opt == 24 /* PR_CAPBSET_DROP */ || opt == 8 /* PR_SET_KEEPCAPS */ ||
            opt == 38 /* PR_SET_NO_NEW_PRIVS */ || opt == 22 /* PR_SET_SECCOMP */ ||
            opt == 4 /* PR_SET_DUMPABLE */) {
            *handled = 1;
            return 0;
        }
        if (opt == 23 /* PR_CAPBSET_READ */) {
            *handled = 1;
            return (a[1] >= 0 && a[1] <= 37) ? 1 : -EINVAL;
        }
        return 0;
    }
    if (nr == SYS_getresuid) {
        if (a[0]) vu_copy_to_guest(a[0], &g_fake_ruid, 4);
        if (a[1]) vu_copy_to_guest(a[1], &g_fake_euid, 4);
        if (a[2]) vu_copy_to_guest(a[2], &g_fake_suid, 4);
        *handled = 1;
        return 0;
    }
    if (nr == SYS_getresgid) {
        if (a[0]) vu_copy_to_guest(a[0], &g_fake_rgid, 4);
        if (a[1]) vu_copy_to_guest(a[1], &g_fake_egid, 4);
        if (a[2]) vu_copy_to_guest(a[2], &g_fake_sgid, 4);
        *handled = 1;
        return 0;
    }

    if (nr == SYS_close) {
        set_fd_kind(a[0], FD_NORMAL);
        return 0;
    }
    if (nr == SYS_dup) {
        uint8_t k = get_fd_kind(a[0]);
        if (k != FD_NORMAL) {
            *handled = 1;
            long nfd = sc(SYS_dup, a[0]);
            if (nfd >= 0) set_fd_kind(nfd, k);
            return nfd;
        }
        return 0;
    }
    if (nr == SYS_dup3) {
        uint8_t k = get_fd_kind(a[0]);
        *handled = 1;
        long nfd = sc(SYS_dup3, a[0], a[1], a[2]);
        if (nfd >= 0) set_fd_kind(nfd, k);
        return nfd;
    }
    if (nr == SYS_mmap) {
        long fd = a[4];
        if (fd >= 0 && get_fd_kind(fd) == FD_BINDER) {
            *handled = 1;
            size_t len = (size_t)a[1];
            if (len < 65536u) len = 65536u;
            if (len > 4u * 1024u * 1024u) len = 4u * 1024u * 1024u;
            long m = sc(SYS_mmap, a[0], (long)len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (m > 0 || m < -4096) {
                binder_reset_if_forked();
                g_state_lock.lock();
                g_binder_arena = (uint8_t *)m;
                g_binder_arena_size = len;
                g_binder_free[0] = BinderFreeBlock{0u, (uint32_t)len};
                g_binder_free_count = 1;
                g_state_lock.unlock();
            }
            return m;
        }
        return 0;
    }
    if (nr == SYS_ioctl) {
        uint8_t kind = get_fd_kind(a[0]);
        if (kind == FD_BINDER) {
            *handled = 1;
            return handle_binder_ioctl(a[0], (uint32_t)a[1], a[2]);
        }
        if (kind == FD_ASHMEM) {
            *handled = 1;
            return handle_ashmem_ioctl(a[0], (uint32_t)a[1], a[2]);
        }
        if (kind == FD_FB0) {
            *handled = 1;
            return handle_fb_ioctl((uint32_t)a[1], a[2]);
        }
        if (kind == FD_INPUT0) {
            *handled = 1;
            uint8_t out[256];
            long rc = 0;
            uint32_t wlen = 0;
            if (banyan::input::handle_evdev_ioctl((uint32_t)a[1], out, sizeof(out), g_fb_w, g_fb_h, &rc, &wlen)) {
                if (wlen > 0 && a[2] != 0) (void)vu_copy_to_guest(a[2], out, wlen);
                return rc;
            }
            return 0;
        }
        // Android 5.1.1 Linux 3.10 sync fence ioctls ('>' = 0x3e) on eventfd-backed virtual fences.
        if (((uint32_t)a[1] >> 8 & 0xffu) == '>') {
            const uint32_t cmd = (uint32_t)a[1];
            *handled = 1;
            if (cmd == 0x40043e00u /* SYNC_IOC_WAIT */) {
                return 0;
            }
            if (cmd == 0xc0283e01u /* SYNC_IOC_MERGE */ && a[2] != 0) {
                long nfd = sc(SYS_dup, a[0]);
                if (nfd < 0) return nfd;
                int32_t f = (int32_t)nfd;
                (void)vu_copy_to_guest(a[2] + 36, &f, 4);
                return 0;
            }
            if (cmd == 0xc0283e02u /* SYNC_IOC_FENCE_INFO */ && a[2] != 0) {
                uint8_t info[40];
                memset(info, 0, sizeof(info));
                uint32_t ilen = 40u;
                memcpy(info, &ilen, 4);
                memcpy(info + 4, "banyan", 6);
                int32_t status = 1; /* signaled */
                memcpy(info + 36, &status, 4);
                (void)vu_copy_to_guest(a[2], info, sizeof(info));
                return 0;
            }
            return 0;
        }
        return 0;
    }
    if (nr == SYS_writev && get_fd_kind(a[0]) == FD_LOGD) {
        *handled = 1;
        // Android 5.1.1 liblog writes {android_log_header_t, prio(1B), tag\0, msg\0} over /dev/socket/logdw.
        int iovcnt = (int)a[2];
        if (iovcnt < 0 || iovcnt > 16 || a[1] == 0) return 0;
        struct iovec iovs[16];
        if (vu_copy_from_guest(iovs, a[1], (size_t)iovcnt * sizeof(struct iovec)) < 0) return -EFAULT;
        uint8_t msg[4096];
        size_t total = 0;
        for (int i = 0; i < iovcnt && total < sizeof(msg) - 1; ++i) {
            size_t len = iovs[i].iov_len;
            if (len > sizeof(msg) - 1 - total) len = sizeof(msg) - 1 - total;
            if (len > 0 && iovs[i].iov_base != nullptr) {
                if (vu_copy_from_guest(msg + total, (long)iovs[i].iov_base, len) == 0) {
                    total += len;
                }
            }
        }
        // Skip header (11 bytes on AOSP 5.1.1: id u8, tid u16, tv_sec u32, tv_nsec u32) if present.
        size_t start = (total > 12 && msg[0] <= 4 && msg[11] >= 2 && msg[11] <= 7) ? 11 : 0;
        if (total > start) {
            uint8_t prio = msg[start];
            char line[4160];
            size_t lp = 0;
            const char pchar = (prio == 2) ? 'V' : (prio == 3) ? 'D' : (prio == 4) ? 'I' : (prio == 5) ? 'W' : (prio == 6) ? 'E' : (prio == 7) ? 'F' : '?';
            line[lp++] = pchar;
            line[lp++] = '/';
            size_t p = start + 1;
            while (p < total && msg[p] != '\0' && lp < sizeof(line) - 4) line[lp++] = (char)msg[p++];
            line[lp++] = ':';
            line[lp++] = ' ';
            if (p < total && msg[p] == '\0') p++;
            while (p < total && lp < sizeof(line) - 2) {
                char c = (char)msg[p++];
                if (c == '\0') break;
                line[lp++] = c;
            }
            if (lp == 0 || line[lp - 1] != '\n') line[lp++] = '\n';
            if (g_log_main_fd >= 0) sc_write_all(g_log_main_fd, line, lp);
            if (g_log_stderr || prio >= 6) sc_write_all(2, line, lp);
        }
        return (long)total;
    }
    if (nr == SYS_read && get_fd_kind(a[0]) == FD_INPUT0) {
        *handled = 1;
        if (a[1] == 0 || a[2] < (long)sizeof(banyan::input::InputEvent64)) return -EAGAIN;
        const size_t cap = (size_t)a[2];
        uint8_t out[sizeof(banyan::input::InputEvent64) * 64];
        const size_t max_bytes = (cap < sizeof(out)) ? cap : sizeof(out);
        size_t total_bytes = 0;
        static int s_in_log = 0;
        while (total_bytes + sizeof(banyan::input::InputEvent64) * 8u <= max_bytes) {
            banyan::input::HostInputMsg msg{};
            long n = sc(SYS_recvfrom, a[0], (long)&msg, (long)sizeof(msg), MSG_DONTWAIT, 0, 0);
            if (n != (long)sizeof(msg)) break;
            banyan::input::InputEvent64 evs[12];
            size_t cnt = banyan::input::translate_msg_to_evdev(msg, evs, 12);
            size_t bytes = cnt * sizeof(banyan::input::InputEvent64);
            if (bytes == 0 || total_bytes + bytes > max_bytes) break;
            memcpy(out + total_bytes, evs, bytes);
            total_bytes += bytes;
            if (s_in_log < 12) {
                ++s_in_log;
                char ib[96];
                int in = snprintf(ib, sizeof(ib), "[input] read kind=%u slot=%d (%d,%d) evs=%zu\n",
                                  msg.kind, msg.slot, msg.x, msg.y, cnt);
                if (in > 0) sc_write_all(2, ib, (size_t)in);
            }
        }
        if (total_bytes == 0) return -EAGAIN;
        (void)vu_copy_to_guest(a[1], out, total_bytes);
        return (long)total_bytes;
    }
    if (nr == SYS_fstat) {
        *handled = 1;
        struct stat st{};
        long rc = sc(SYS_fstat, a[0], (long)&st);
        if (rc == 0) {
            if (get_fd_kind(a[0]) == FD_PROPS) {
                // Android 5.1.1 bionic __system_properties_init rejects /dev/__properties__ unless uid==0, gid==0, !(mode & 022).
                st.st_uid = 0;
                st.st_gid = 0;
                st.st_mode &= ~022u;
            } else if (g_host_uid != 0 && st.st_uid == g_host_uid) {
                st.st_uid = 0;
                st.st_gid = 0;
            }
            if (a[1]) (void)vu_copy_to_guest(a[1], &st, sizeof(st));
        }
        return rc;
    }
    if (nr == SYS_openat) {
        if (read_guest_path(a[1], guest, sizeof(guest)) < 0) { *handled = 1; return -EFAULT; }
        dbg_str("[open] "); dbg_str(guest); dbg_str("\n");
        if (strcmp(guest, "/dev/qemu_pipe") == 0 || strcmp(guest, "/dev/goldfish_pipe") == 0) {
            *handled = 1;
            return -ENOENT;
        }
        if (strcmp(guest, "/dev/binder") == 0) {
            *handled = 1;
            return connect_binder_broker();
        }
        if (strcmp(guest, "/dev/ashmem") == 0) {
            *handled = 1;
            long fd = sc(SYS_memfd_create, (long)"banyan_ashmem", MFD_CLOEXEC);
            if (fd >= 0) set_fd_kind(fd, FD_ASHMEM);
            return fd;
        }
        if (strcmp(guest, "/dev/__properties__") == 0 && g_props_path[0]) {
            *handled = 1;
            long fd = sc(SYS_openat, AT_FDCWD, (long)g_props_path, O_RDONLY | O_CLOEXEC, 0);
            if (fd >= 0) set_fd_kind(fd, FD_PROPS);
            return fd;
        }
        if (strcmp(guest, "/proc/self/maps") == 0) {
            *handled = 1;
            return open_virtual_proc_maps(guest);
        }
        if (strncmp(guest, "/proc/self/task/", 16) == 0) {
            const char *rest = guest + 16;
            long real_tid = sc(SYS_gettid);
            long g_tid = guest_tid_compat(real_tid);
            long parsed = 0;
            bool ok = false;
            while (*rest >= '0' && *rest <= '9') {
                parsed = parsed * 10 + (*rest - '0');
                rest++;
                ok = true;
            }
            if (ok && (parsed == real_tid || parsed == g_tid) && strcmp(rest, "/maps") == 0) {
                *handled = 1;
                return open_virtual_proc_maps("/proc/self/maps");
            }
            if (ok && parsed == g_tid && strcmp(rest, "/comm") == 0) {
                *handled = 1;
                return sc(SYS_openat, AT_FDCWD, (long)"/proc/self/comm", a[2], a[3]);
            }
        }
        if (strncmp(guest, "/proc/", 6) == 0) {
            const char *rest = guest + 6;
            long mypid = sc(SYS_getpid);
            long parsed = 0;
            bool ok = false;
            while (*rest >= '0' && *rest <= '9') {
                parsed = parsed * 10 + (*rest - '0');
                rest++;
                ok = true;
            }
            if (ok && parsed == mypid && strcmp(rest, "/maps") == 0) {
                *handled = 1;
                return open_virtual_proc_maps(guest);
            }
        }
        if (strcmp(guest, "/proc/mounts") == 0 || strcmp(guest, "/proc/self/mounts") == 0) {
            *handled = 1;
            return open_virtual_proc_mounts();
        }
        if (strcmp(guest, "/proc/meminfo") == 0) {
            *handled = 1;
            return open_virtual_proc_meminfo();
        }
        if (strcmp(guest, "/proc/net/dev") == 0) {
            *handled = 1;
            return open_virtual_proc_net_dev();
        }
        if (strcmp(guest, "/proc/version") == 0) {
            *handled = 1;
            return open_virtual_proc_version();
        }
        if (strcmp(guest, "/proc/cmdline") == 0) {
            *handled = 1;
            return open_virtual_proc_cmdline();
        }
        if (strcmp(guest, "/dev/input/event0") == 0) {
            *handled = 1;
            return open_virtual_input0();
        }
        if ((strcmp(guest, "/dev/graphics/fb0") == 0 || strcmp(guest, "/dev/fb0") == 0) && g_fb_fd >= 0) {
            *handled = 1;
            long dfd = sc(SYS_dup, g_fb_fd);
            if (dfd >= 0) set_fd_kind(dfd, FD_FB0);
            return dfd;
        }
        if (translate_guest_str(guest, host, sizeof(host)) < 0) { *handled = 1; return -EFAULT; }
        *handled = 1;
        long flags = a[2];
        if (strncmp(guest, "/dev/log/", 9) == 0) flags |= O_APPEND;
        return sc(nr, a[0], (long)host, flags, a[3], a[4], a[5]);
    }
#ifdef SYS_open
    if (nr == SYS_open) {
        if (read_guest_path(a[0], guest, sizeof(guest)) < 0) { *handled = 1; return -EFAULT; }
        if (strcmp(guest, "/dev/qemu_pipe") == 0 || strcmp(guest, "/dev/goldfish_pipe") == 0) { *handled = 1; return -ENOENT; }
        if (strcmp(guest, "/dev/binder") == 0) { *handled = 1; return connect_binder_broker(); }
        if (strcmp(guest, "/dev/ashmem") == 0) {
            *handled = 1;
            long fd = sc(SYS_memfd_create, (long)"banyan_ashmem", MFD_CLOEXEC);
            if (fd >= 0) set_fd_kind(fd, FD_ASHMEM);
            return fd;
        }
        if (strcmp(guest, "/dev/__properties__") == 0 && g_props_path[0]) {
            *handled = 1;
            long fd = sc(SYS_openat, AT_FDCWD, (long)g_props_path, O_RDONLY | O_CLOEXEC, 0);
            if (fd >= 0) set_fd_kind(fd, FD_PROPS);
            return fd;
        }
        if (strcmp(guest, "/proc/self/maps") == 0) { *handled = 1; return open_virtual_proc_maps(guest); }
        if (strncmp(guest, "/proc/self/task/", 16) == 0) {
            const char *rest = guest + 16;
            long real_tid = sc(SYS_gettid), g_tid = guest_tid_compat(real_tid), parsed = 0; bool ok = false;
            while (*rest >= '0' && *rest <= '9') { parsed = parsed * 10 + (*rest - '0'); rest++; ok = true; }
            if (ok && (parsed == real_tid || parsed == g_tid) && strcmp(rest, "/maps") == 0) { *handled = 1; return open_virtual_proc_maps("/proc/self/maps"); }
            if (ok && parsed == g_tid && strcmp(rest, "/comm") == 0) { *handled = 1; return sc(SYS_openat, AT_FDCWD, (long)"/proc/self/comm", a[1], a[2]); }
        }
        if (strcmp(guest, "/proc/mounts") == 0 || strcmp(guest, "/proc/self/mounts") == 0) { *handled = 1; return open_virtual_proc_mounts(); }
        if (strcmp(guest, "/proc/meminfo") == 0) { *handled = 1; return open_virtual_proc_meminfo(); }
        if (strcmp(guest, "/proc/net/dev") == 0) { *handled = 1; return open_virtual_proc_net_dev(); }
        if (strcmp(guest, "/proc/version") == 0) { *handled = 1; return open_virtual_proc_version(); }
        if (strcmp(guest, "/proc/cmdline") == 0) { *handled = 1; return open_virtual_proc_cmdline(); }
        if (strcmp(guest, "/dev/input/event0") == 0) { *handled = 1; return open_virtual_input0(); }
        if ((strcmp(guest, "/dev/graphics/fb0") == 0 || strcmp(guest, "/dev/fb0") == 0) && g_fb_fd >= 0) {
            *handled = 1;
            long dfd = sc(SYS_dup, g_fb_fd);
            if (dfd >= 0) set_fd_kind(dfd, FD_FB0);
            return dfd;
        }
        if (translate_guest_str(guest, host, sizeof(host)) < 0) { *handled = 1; return -EFAULT; }
        *handled = 1;
        long flags = a[1];
        if (strncmp(guest, "/dev/log/", 9) == 0) flags |= O_APPEND;
        return sc(SYS_openat, AT_FDCWD, (long)host, flags, a[2]);
    }
#endif
#ifdef SYS_stat
    if (nr == SYS_stat || nr == SYS_lstat) {
        if (read_guest_path(a[0], guest, sizeof(guest)) < 0) { *handled = 1; return -EFAULT; }
        if (strcmp(guest, "/dev/binder") == 0 || strcmp(guest, "/dev/ashmem") == 0 || strcmp(guest, "/dev/input/event0") == 0) {
            *handled = 1;
            return sc(SYS_newfstatat, AT_FDCWD, (long)"/dev/null", a[1], 0);
        }
        if (translate_guest_str(guest, host, sizeof(host)) < 0) { *handled = 1; return -EFAULT; }
        *handled = 1;
        return sc(SYS_newfstatat, AT_FDCWD, (long)host, a[1], (nr == SYS_lstat) ? AT_SYMLINK_NOFOLLOW : 0);
    }
#endif
#ifdef SYS_access
    if (nr == SYS_access) {
        if (read_guest_path(a[0], guest, sizeof(guest)) < 0) { *handled = 1; return -EFAULT; }
        if (strcmp(guest, "/dev/binder") == 0 || strcmp(guest, "/dev/ashmem") == 0 || strcmp(guest, "/dev/input/event0") == 0) {
            *handled = 1; return 0;
        }
        if (translate_guest_str(guest, host, sizeof(host)) < 0) { *handled = 1; return -EFAULT; }
        *handled = 1;
        return sc(SYS_faccessat, AT_FDCWD, (long)host, a[1], 0);
    }
#endif
#ifdef SYS_readlink
    if (nr == SYS_readlink) {
        if (translate_path(a[0], host, sizeof(host)) < 0) { *handled = 1; return -EFAULT; }
        *handled = 1;
        return sc(SYS_readlinkat, AT_FDCWD, (long)host, a[1], a[2]);
    }
#endif
#ifdef SYS_mkdir
    if (nr == SYS_mkdir) {
        if (translate_path(a[0], host, sizeof(host)) < 0) { *handled = 1; return -EFAULT; }
        *handled = 1;
        return sc(SYS_mkdirat, AT_FDCWD, (long)host, a[1]);
    }
#endif
#ifdef SYS_unlink
    if (nr == SYS_unlink) {
        if (translate_path(a[0], host, sizeof(host)) < 0) { *handled = 1; return -EFAULT; }
        *handled = 1;
        return sc(SYS_unlinkat, AT_FDCWD, (long)host, 0);
    }
#endif
#ifdef SYS_rmdir
    if (nr == SYS_rmdir) {
        if (translate_path(a[0], host, sizeof(host)) < 0) { *handled = 1; return -EFAULT; }
        *handled = 1;
        return sc(SYS_unlinkat, AT_FDCWD, (long)host, AT_REMOVEDIR);
    }
#endif
#ifdef SYS_rename
    if (nr == SYS_rename) {
        char host2[BANYAN_VFS_MAX_PATH];
        if (translate_path(a[0], host, sizeof(host)) < 0 || translate_path(a[1], host2, sizeof(host2)) < 0) { *handled = 1; return -EFAULT; }
        *handled = 1;
        return sc(SYS_renameat, AT_FDCWD, (long)host, AT_FDCWD, (long)host2);
    }
#endif
    if (nr == SYS_newfstatat || nr == SYS_faccessat || nr == SYS_mkdirat || nr == SYS_unlinkat || nr == SYS_readlinkat) {
        if (read_guest_path(a[1], guest, sizeof(guest)) < 0) { *handled = 1; return -EFAULT; }
        if (nr == SYS_newfstatat || nr == SYS_faccessat) {
            if (strcmp(guest, "/dev/binder") == 0 || strcmp(guest, "/dev/ashmem") == 0 || strcmp(guest, "/dev/input/event0") == 0) {
                if (nr == SYS_faccessat) { *handled = 1; return 0; }
                // Stat /dev/null as a safe character-device template.
                *handled = 1;
                return sc(SYS_newfstatat, AT_FDCWD, (long)"/dev/null", a[2], a[3]);
            }
        }
        if (translate_guest_str(guest, host, sizeof(host)) < 0) { *handled = 1; return -EFAULT; }
        *handled = 1;
        long rc = sc(nr, a[0], (long)host, a[2], a[3], a[4], a[5]);
        if (nr == SYS_newfstatat && rc == 0 && a[2] != 0 && g_host_uid != 0) {
            struct stat st{};
            if (vu_copy_from_guest(&st, a[2], sizeof(st)) == 0 && st.st_uid == g_host_uid) {
                st.st_uid = 0;
                st.st_gid = 0;
                (void)vu_copy_to_guest(a[2], &st, sizeof(st));
            }
        }
        return rc;
    }
#ifdef SYS_faccessat2
    if (nr == SYS_faccessat2) {
        if (translate_path(a[1], host, sizeof(host)) < 0) { *handled = 1; return -EFAULT; }
        *handled = 1;
        return sc(nr, a[0], (long)host, a[2], a[3], a[4], a[5]);
    }
#endif
    if (nr == SYS_renameat) {
        char host2[BANYAN_VFS_MAX_PATH];
        if (translate_path(a[1], host, sizeof(host)) < 0 || translate_path(a[3], host2, sizeof(host2)) < 0) {
            *handled = 1; return -EFAULT;
        }
        *handled = 1;
        return sc(SYS_renameat, a[0], (long)host, a[2], (long)host2);
    }
    if (nr == SYS_symlinkat) {
        char target[BANYAN_VFS_MAX_PATH];
        if (read_guest_path(a[0], guest, sizeof(guest)) < 0 || translate_path(a[2], host, sizeof(host)) < 0) {
            *handled = 1; return -EFAULT;
        }
        if (translate_guest_str(guest, target, sizeof(target)) < 0) { *handled = 1; return -EFAULT; }
        *handled = 1;
        return sc(SYS_symlinkat, (long)target, a[1], (long)host);
    }
    if (nr == SYS_statfs) {
        if (translate_path(a[0], host, sizeof(host)) < 0) { *handled = 1; return -EFAULT; }
        *handled = 1;
        return sc(SYS_statfs, (long)host, a[1]);
    }
    if (nr == SYS_chdir) {
        if (translate_path(a[0], host, sizeof(host)) < 0) { *handled = 1; return -EFAULT; }
        *handled = 1;
        return sc(SYS_chdir, (long)host);
    }
    if (nr == SYS_utimensat && a[1] != 0) {
        if (translate_path(a[1], host, sizeof(host)) < 0) { *handled = 1; return -EFAULT; }
        *handled = 1;
        return sc(SYS_utimensat, a[0], (long)host, a[2], a[3]);
    }
#ifdef SYS_inotify_add_watch
    if (nr == SYS_inotify_add_watch && a[1] != 0) {
        if (translate_path(a[1], host, sizeof(host)) < 0) { *handled = 1; return -EFAULT; }
        *handled = 1;
        return sc(SYS_inotify_add_watch, a[0], (long)host, a[2]);
    }
#endif
    if (nr == SYS_socket && a[0] == 16 /* AF_NETLINK */ &&
        (a[2] == 15 /* NETLINK_KOBJECT_UEVENT */ || a[2] == 0 /* NETLINK_ROUTE */)) {
        // Android 16 SELinux blocks raw NETLINK sockets for untrusted apps; return a quiet dummy DGRAM fd
        // so UEventObserver and Chromium AddressTrackerLinux sleep cleanly instead of failing/crashing.
        long fd = sc(SYS_socket, AF_UNIX, SOCK_DGRAM | (a[1] & (SOCK_NONBLOCK | SOCK_CLOEXEC)), 0);
        if (fd >= 0) set_fd_kind(fd, FD_UEVENT);
        *handled = 1;
        return fd;
    }
#ifdef SYS_timerfd_create
    if (nr == SYS_timerfd_create) {
        long clk = a[0];
        if (clk == 8 /* CLOCK_REALTIME_ALARM */) clk = CLOCK_REALTIME;
        else if (clk == 9 /* CLOCK_BOOTTIME_ALARM */) clk = CLOCK_BOOTTIME;
        long rc = sc(SYS_timerfd_create, clk, a[1]);
        if (rc < 0 && a[0] == 9) rc = sc(SYS_timerfd_create, CLOCK_MONOTONIC, a[1]);
        *handled = 1;
        return rc;
    }
#endif
    if (nr == SYS_getsockopt && a[1] == SOL_SOCKET && a[2] == SO_PEERCRED && a[3] != 0) {
        long rc = sc(SYS_getsockopt, a[0], a[1], a[2], a[3], a[4]);
        if (rc == 0) {
            struct ucred uc{};
            if (vu_copy_from_guest(&uc, a[3], sizeof(uc)) == 0) {
                // Host Linux returns the unprivileged app UID (e.g. 10896 on Android 16);
                // ZygoteConnection rejects non-root/non-system peers with ZygoteSecurityException.
                uc.uid = 0;
                uc.gid = 0;
                (void)vu_copy_to_guest(a[3], &uc, sizeof(uc));
            }
        }
        *handled = 1;
        return rc;
    }
    if (nr == SYS_setsockopt && get_fd_kind(a[0]) == FD_UEVENT) {
        *handled = 1;
        return 0;
    }
    if (nr == SYS_bind && get_fd_kind(a[0]) == FD_UEVENT) {
        *handled = 1;
        return 0;
    }
    if (nr == SYS_sendto && get_fd_kind(a[0]) == FD_UEVENT) {
        *handled = 1;
        return a[2];
    }
    if (nr == SYS_sendmsg && get_fd_kind(a[0]) == FD_UEVENT) {
        *handled = 1;
        return 0;
    }
    if ((nr == SYS_recvfrom || nr == SYS_recvmsg) && get_fd_kind(a[0]) == FD_UEVENT) {
        *handled = 1;
        return -EAGAIN;
    }
    if (nr == SYS_connect && a[1] != 0 && a[2] >= (long)(sizeof(sa_family_t) + 2)) {
        struct sockaddr_un sun{};
        size_t sl = (size_t)a[2] < sizeof(sun) ? (size_t)a[2] : sizeof(sun);
        if (vu_copy_from_guest(&sun, a[1], sl) == 0 && sun.sun_family == AF_UNIX && sun.sun_path[0] == '\0' &&
            sl > offsetof(struct sockaddr_un, sun_path) + 1) {
            size_t name_max = sl - offsetof(struct sockaddr_un, sun_path) - 1;
            size_t name_len = strnlen(sun.sun_path + 1, name_max);
            if (name_len > 0 && !(name_len >= 7 && memcmp(sun.sun_path + 1, "banyan_", 7) == 0)) {
                struct sockaddr_un au{};
                au.sun_family = AF_UNIX;
                au.sun_path[0] = '\0';
                const char pfx[] = "banyan_g_";
                size_t n = sizeof(pfx) - 1;
                memcpy(au.sun_path + 1, pfx, n);
                size_t copy_n = name_len;
                size_t sfx = g_session_id[0] ? (1 + strlen(g_session_id)) : 0;
                if (n + copy_n + sfx > sizeof(au.sun_path) - 2) {
                    copy_n = (sizeof(au.sun_path) - 2 > n + sfx) ? (sizeof(au.sun_path) - 2 - n - sfx) : 0;
                }
                memcpy(au.sun_path + 1 + n, sun.sun_path + 1, copy_n);
                n += copy_n;
                if (g_session_id[0]) {
                    au.sun_path[1 + n++] = '_';
                    size_t slen = strlen(g_session_id);
                    if (n + slen > sizeof(au.sun_path) - 2) slen = sizeof(au.sun_path) - 2 - n;
                    memcpy(au.sun_path + 1 + n, g_session_id, slen);
                    n += slen;
                }
                *handled = 1;
                return sc(SYS_connect, a[0], (long)&au, (long)(offsetof(struct sockaddr_un, sun_path) + 1 + n));
            }
        }
        if (vu_copy_from_guest(&sun, a[1], sl) == 0 && sun.sun_family == AF_UNIX && sun.sun_path[0] == '/') {
            const char *base = nullptr;
            if (strcmp(sun.sun_path, "/dev/socket/zygote") == 0) base = "banyan_zygote";
            else if (strcmp(sun.sun_path, "/dev/socket/installd") == 0) base = "banyan_installd";
            else if (strcmp(sun.sun_path, "/dev/socket/dnsproxyd") == 0) base = "banyan_dns";
            else if (strcmp(sun.sun_path, "/dev/socket/property_service") == 0) base = "banyan_prop";
            else if (strcmp(sun.sun_path, "/dev/socket/vold") == 0) base = "banyan_vold";
            else if (strcmp(sun.sun_path, "/dev/socket/netd") == 0) base = "banyan_netd";
            else if (strcmp(sun.sun_path, "/dev/socket/mdns") == 0 || strcmp(sun.sun_path, "/dev/socket/mdnsd") == 0) base = "banyan_mdns";
            else if (strcmp(sun.sun_path, "/dev/socket/lmkd") == 0) base = "banyan_lmkd";
            else if (strcmp(sun.sun_path, "/dev/socket/fwmarkd") == 0) {
                *handled = 1;
                return -ENOENT;
            }
            else if (strcmp(sun.sun_path, "/dev/socket/logdw") == 0) {
                set_fd_kind(a[0], FD_LOGD);
                *handled = 1;
                return 0;
            }
            if (base) {
                struct sockaddr_un au{};
                au.sun_family = AF_UNIX;
                au.sun_path[0] = '\0';
                size_t bl = strlen(base);
                size_t n = 0;
                memcpy(au.sun_path + 1, base, bl);
                n = bl;
                if (g_session_id[0]) {
                    au.sun_path[1 + n++] = '_';
                    size_t slen = strlen(g_session_id);
                    if (n + slen > sizeof(au.sun_path) - 2) slen = sizeof(au.sun_path) - 2 - n;
                    memcpy(au.sun_path + 1 + n, g_session_id, slen);
                    n += slen;
                }
                *handled = 1;
                return sc(SYS_connect, a[0], (long)&au, (long)(offsetof(struct sockaddr_un, sun_path) + 1 + n));
            }
        }
    }
    if (nr == SYS_bind && a[1] != 0 && a[2] >= (long)(sizeof(sa_family_t) + 2)) {
        struct sockaddr_un sun{};
        size_t sl = (size_t)a[2] < sizeof(sun) ? (size_t)a[2] : sizeof(sun);
        if (vu_copy_from_guest(&sun, a[1], sl) == 0 && sun.sun_family == AF_UNIX && sun.sun_path[0] == '\0' &&
            sl > offsetof(struct sockaddr_un, sun_path) + 1) {
            size_t name_max = sl - offsetof(struct sockaddr_un, sun_path) - 1;
            size_t name_len = strnlen(sun.sun_path + 1, name_max);
            if (name_len > 0 && !(name_len >= 7 && memcmp(sun.sun_path + 1, "banyan_", 7) == 0)) {
                struct sockaddr_un au{};
                au.sun_family = AF_UNIX;
                au.sun_path[0] = '\0';
                const char pfx[] = "banyan_g_";
                size_t n = sizeof(pfx) - 1;
                memcpy(au.sun_path + 1, pfx, n);
                size_t copy_n = name_len;
                size_t sfx = g_session_id[0] ? (1 + strlen(g_session_id)) : 0;
                if (n + copy_n + sfx > sizeof(au.sun_path) - 2) {
                    copy_n = (sizeof(au.sun_path) - 2 > n + sfx) ? (sizeof(au.sun_path) - 2 - n - sfx) : 0;
                }
                memcpy(au.sun_path + 1 + n, sun.sun_path + 1, copy_n);
                n += copy_n;
                if (g_session_id[0]) {
                    au.sun_path[1 + n++] = '_';
                    size_t slen = strlen(g_session_id);
                    if (n + slen > sizeof(au.sun_path) - 2) slen = sizeof(au.sun_path) - 2 - n;
                    memcpy(au.sun_path + 1 + n, g_session_id, slen);
                    n += slen;
                }
                *handled = 1;
                return sc(SYS_bind, a[0], (long)&au, (long)(offsetof(struct sockaddr_un, sun_path) + 1 + n));
            }
        }
        if (vu_copy_from_guest(&sun, a[1], sl) == 0 && sun.sun_family == AF_UNIX && sun.sun_path[0] == '/') {
            const char *base = nullptr;
            if (strcmp(sun.sun_path, "/dev/socket/zygote") == 0) base = "banyan_zygote";
            else if (strcmp(sun.sun_path, "/dev/socket/installd") == 0) base = "banyan_installd";
            if (base) {
                struct sockaddr_un au{};
                au.sun_family = AF_UNIX;
                au.sun_path[0] = '\0';
                size_t bl = strlen(base);
                size_t n = bl;
                memcpy(au.sun_path + 1, base, bl);
                if (g_session_id[0]) {
                    au.sun_path[1 + n++] = '_';
                    size_t slen = strlen(g_session_id);
                    if (n + slen > sizeof(au.sun_path) - 2) slen = sizeof(au.sun_path) - 2 - n;
                    memcpy(au.sun_path + 1 + n, g_session_id, slen);
                    n += slen;
                }
                *handled = 1;
                return sc(SYS_bind, a[0], (long)&au, (long)(offsetof(struct sockaddr_un, sun_path) + 1 + n));
            }
        }
    }

    (void)dbg_u64;
    return 0;
}

static long run_handler(const vu_call *call, void *user, int *handled) {
    (void)user;
    long r = vu_loader_syscall(call, handled);
    if (*handled) return r;
    return banyan_vfs_syscall(call, handled);
}

static void start_aux_abstract_server(const char *base, const char *sid, void (*handler)(int), int sock_type = SOCK_STREAM) {
    std::string name = (sid && sid[0]) ? (std::string(base) + "_" + sid) : std::string(base);
    std::thread([name, handler, sock_type]() {
        int srv = socket(AF_UNIX, sock_type | SOCK_CLOEXEC, 0);
        if (srv < 0) return;
        struct sockaddr_un au{};
        au.sun_family = AF_UNIX;
        au.sun_path[0] = '\0';
        size_t n = std::min(name.size(), sizeof(au.sun_path) - 2);
        memcpy(au.sun_path + 1, name.data(), n);
        socklen_t len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + n);
        if (bind(srv, reinterpret_cast<struct sockaddr *>(&au), len) != 0 || listen(srv, 32) != 0) {
            close(srv);
            return;
        }
        for (;;) {
            int cfd = accept(srv, nullptr, nullptr);
            if (cfd < 0) {
                if (errno == EINTR) continue;
                break;
            }
            std::thread([cfd, handler]() { handler(cfd); }).detach();
        }
        close(srv);
    }).detach();
}

static int bind_android_socket_env(const char *env_name, const char *base, const char *sid) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);  // intentionally NOT SOCK_CLOEXEC so child daemons inherit it
    if (fd < 0) return -1;
    struct sockaddr_un au{};
    au.sun_family = AF_UNIX;
    au.sun_path[0] = '\0';
    int n = (sid && sid[0])
        ? snprintf(au.sun_path + 1, sizeof(au.sun_path) - 2, "%s_%s", base, sid)
        : snprintf(au.sun_path + 1, sizeof(au.sun_path) - 2, "%s", base);
    if (n <= 0) { close(fd); return -1; }
    socklen_t len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + (size_t)n);
    if (bind(fd, reinterpret_cast<struct sockaddr *>(&au), len) != 0 || listen(fd, 16) != 0) {
        close(fd);
        return -1;
    }
    char fdbuf[16];
    snprintf(fdbuf, sizeof(fdbuf), "%d", fd);
    setenv(env_name, fdbuf, 1);
    return fd;
}

static void handle_vold_conn(int cfd) {
    banyan::net::handle_native_daemon_conn(cfd, true, false);
}

static void handle_netd_conn(int cfd) {
    banyan::net::handle_native_daemon_conn(cfd, false, false);
}

static void handle_mdns_conn(int cfd) {
    banyan::net::handle_native_daemon_conn(cfd, false, true);
}

static void handle_lmkd_conn(int cfd) {
    uint8_t buf[256];
    for (;;) {
        const ssize_t n = recv(cfd, buf, sizeof(buf), 0);
        if (n <= 0) break;
    }
    close(cfd);
}

static void handle_prop_service_conn(int cfd) {
    uint8_t buf[256];
    (void)recv(cfd, buf, sizeof(buf), 0);
    close(cfd);
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s PROGRAM [ARGS...] | --binder-broker64 SOCK [SESSION_ID]\n", argv[0]);
        return 2;
    }

    if (strcmp(argv[1], "--binder-broker64") == 0) {
        if (argc < 3) return 2;
        const char *sid = (argc >= 4) ? argv[3] : getenv("BANYAN_SESSION_ID");
        start_aux_abstract_server("banyan_dns", sid, banyan::net::handle_dnsproxyd_conn64);
        start_aux_abstract_server("banyan_prop", sid, handle_prop_service_conn);
        start_aux_abstract_server("banyan_vold", sid, handle_vold_conn);
        start_aux_abstract_server("banyan_netd", sid, handle_netd_conn);
        start_aux_abstract_server("banyan_mdns", sid, handle_mdns_conn);
        start_aux_abstract_server("banyan_lmkd", sid, handle_lmkd_conn, SOCK_SEQPACKET);
        return banyan::binder64::run_broker_server(argv[2], sid);
    }

    const char *rootfs = getenv("BANYAN_ROOTFS");
    if (rootfs && rootfs[0] != '\0') {
        g_host_uid = (uint32_t)getuid();
        g_vfs.rootfs = rootfs;
        g_vfs.data_dir = getenv("BANYAN_DATA");
        g_vfs.tmp_dir = getenv("BANYAN_TMP");
        g_vfs_enabled = 1;
        snprintf(g_props_path, sizeof(g_props_path), "%s/dev/__properties__", rootfs);
        if (!getenv("BANYAN_SKIP_PROPS_BUILD")) {
            banyan::props::populate_kitkat_properties(rootfs, g_props_path);
        }
    }
    if (const char *bs = getenv("BANYAN_BINDER_SOCK"); bs && bs[0]) {
        snprintf(g_binder_sock_path, sizeof(g_binder_sock_path), "%s", bs);
    }
    if (const char *sid = getenv("BANYAN_SESSION_ID"); sid && sid[0]) {
        snprintf(g_session_id, sizeof(g_session_id), "%s", sid);
    }
    if (getenv("BANYAN_URUN_DEBUG")) g_debug_syscalls = 1;
    if (getenv("BANYAN_URUN_LOG_STDERR")) g_log_stderr = 1;
    if (const char *ts = getenv("BANYAN_TRACE_SEGV"); ts && ts[0] == '1') {
        g_trace_segv = 1;
        struct sigaction sa{};
        sa.sa_sigaction = segv_spy_handler;
        sa.sa_flags = SA_SIGINFO | SA_RESTART;
        sigaction(SIGUSR2, &sa, nullptr);
    }
    if (rootfs && rootfs[0] != '\0') {
        char logp[512];
        snprintf(logp, sizeof(logp), "%s/dev/log/main", rootfs);
        g_log_main_fd = open(logp, O_WRONLY | O_CREAT | O_APPEND, 0644);
    }

    const char *wenv = getenv("BANYAN_WIDTH");
    const char *henv = getenv("BANYAN_HEIGHT");
    if (wenv && atoi(wenv) > 0) g_fb_w = (uint32_t)atoi(wenv);
    if (henv && atoi(henv) > 0) g_fb_h = (uint32_t)atoi(henv);

    const char *fbp = getenv("BANYAN_FB_PATH");
    if (fbp && fbp[0]) {
        g_fb_fd = open(fbp, O_RDWR | O_CREAT, 0644);
        if (g_fb_fd >= 0) {
            const int ft_rc = ftruncate(g_fb_fd, (off_t)((size_t)g_fb_w * (size_t)g_fb_h * 4u * 2u));
            (void)ft_rc;
            set_fd_kind(g_fb_fd, FD_FB0);
        }
    }
    // Pre-bind init-style inherited control sockets only for the shell launcher or the matching daemon.
    if (g_vfs_enabled && argv[1]) {
        const bool is_shell = (strcmp(argv[1], "/system/bin/sh") == 0 || strcmp(argv[1], "/system/bin/mksh") == 0);
        if ((is_shell || strstr(argv[1], "app_process") != nullptr) && !getenv("ANDROID_SOCKET_zygote")) {
            (void)bind_android_socket_env("ANDROID_SOCKET_zygote", "banyan_zygote", g_session_id);
        }
        if ((is_shell || strstr(argv[1], "installd") != nullptr) && !getenv("ANDROID_SOCKET_installd")) {
            (void)bind_android_socket_env("ANDROID_SOCKET_installd", "banyan_installd", g_session_id);
        }
    }

    vu_loader_config cfg{};
    cfg.open_exec = g_vfs_enabled ? vfs_open_exec : NULL;
    cfg.user = NULL;
    cfg.keep_fd_from = -1;
    vu_loader_init(&cfg);

    if (getenv("BANYAN_LOG_PASSTHROUGH")) {
        const char *m = "G:pre_gate\n";
        (void)write(2, m, strlen(m));
    }
    int rc = vu_gate_install(run_handler, NULL);
    if (rc != VU_OK) {
        fprintf(stderr, "banyan_urun: gate install failed: %s\n", vu_error_name(rc));
        return 126;
    }
    if (getenv("BANYAN_LOG_PASSTHROUGH")) {
        const char *m = "G:gate_ok\n";
        (void)vu_raw_syscall(SYS_write, 2, (long)m, (long)strlen(m), 0, 0, 0);
    }
    long err = vu_loader_start(argv[1], argv + 1, environ);
    fprintf(stderr, "banyan_urun: cannot start %s: %s\n", argv[1], strerror((int)-err));
    return 127;
}
