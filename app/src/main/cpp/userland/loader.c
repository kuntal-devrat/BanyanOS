#define _GNU_SOURCE
#include "loader.h"

#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "arch.h"

#ifndef SYS_rseq
#define SYS_rseq VU_FALLBACK_RSEQ
#endif
#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif
#ifndef MAP_STACK
#define MAP_STACK 0x20000
#endif
#ifndef AT_EMPTY_PATH
#define AT_EMPTY_PATH 0x1000
#endif

enum {
    VU_AT_NULL = 0,
    VU_AT_PHDR = 3,
    VU_AT_PHENT = 4,
    VU_AT_PHNUM = 5,
    VU_AT_PAGESZ = 6,
    VU_AT_BASE = 7,
    VU_AT_FLAGS = 8,
    VU_AT_ENTRY = 9,
    VU_AT_UID = 11,
    VU_AT_EUID = 12,
    VU_AT_GID = 13,
    VU_AT_EGID = 14,
    VU_AT_PLATFORM = 15,
    VU_AT_HWCAP = 16,
    VU_AT_CLKTCK = 17,
    VU_AT_SECURE = 23,
    VU_AT_RANDOM = 25,
    VU_AT_HWCAP2 = 26,
    VU_AT_EXECFN = 31,
    VU_AT_SYSINFO_EHDR = 33,
    VU_AT_MINSIGSTKSZ = 51,
};

#define VU_MAX_PH 32
#define VU_ARENA_SIZE (256 * 1024)
#define VU_MAX_ARGS 4096
#define VU_PATH_MAX 4096
#define VU_INTERP_MAX 256
#define VU_STACK_SIZE (8UL * 1024 * 1024)
#define VU_MAX_SHEBANG 4
#define VU_MAX_AUX 24
#define IS_ERR(v) ((unsigned long)(v) > (unsigned long)-4096L)

typedef long (*reader_fn)(void *dst, long src, size_t len);

typedef struct {
    int fd;
    size_t size;
    Elf64_Ehdr eh;
    Elf64_Phdr ph[VU_MAX_PH];
} elf_file;

typedef struct {
    uintptr_t base;
    size_t len;
} span;

typedef struct {
    uint64_t ino;
    int64_t off;
    uint16_t reclen;
    uint8_t type;
    char name[];
} vu_dirent;

/* Linux kernel sigaction on both x86_64 and aarch64 carries sa_restorer (32 bytes total). */
typedef struct {
    void *handler;
    unsigned long flags;
    void *restorer;
    uint64_t mask;
} ksigaction;

static vu_loader_config g_cfg = {NULL, NULL, -1};
static unsigned long g_pagesz = 4096, g_hwcap, g_hwcap2, g_sysinfo, g_minsigstk;

static char g_arena[VU_ARENA_SIZE];
static size_t g_arena_used;
static const char *g_av[VU_MAX_ARGS + 4];
static const char *g_ev[VU_MAX_ARGS + 1];
static const char *g_tmp[VU_MAX_ARGS + 4];
static unsigned long g_av_addr[VU_MAX_ARGS + 4], g_ev_addr[VU_MAX_ARGS + 1];
static int g_ac, g_ec;
static char g_path[VU_PATH_MAX], g_execfn[VU_PATH_MAX], g_exe[VU_PATH_MAX];
static elf_file g_main, g_interp;

static struct {
    span main, interp, stack;
} g_cur;
static span g_stale;

static long sc(long nr, long a, long b, long c, long d, long e, long f) {
    return vu_raw_syscall(nr, a, b, c, d, e, f);
}

static uintptr_t page_down(uintptr_t v) {
    return v & ~(uintptr_t)(g_pagesz - 1);
}

static uintptr_t page_up(uintptr_t v) {
    return (v + g_pagesz - 1) & ~(uintptr_t)(g_pagesz - 1);
}

static void close_fd(long fd) {
    if (fd >= 0) sc(SYS_close, fd, 0, 0, 0, 0, 0);
}

static void die(void) {
    for (;;) sc(SYS_exit_group, 127, 0, 0, 0, 0, 0);
}

void vu_loader_init(const vu_loader_config *config) {
    if (config) g_cfg = *config;
    unsigned long pg = getauxval(AT_PAGESZ);
    if (pg) g_pagesz = pg;
    g_hwcap = getauxval(AT_HWCAP);
    g_hwcap2 = getauxval(AT_HWCAP2);
    g_sysinfo = getauxval(AT_SYSINFO_EHDR);
    g_minsigstk = getauxval(VU_AT_MINSIGSTKSZ);
}

static long read_string(reader_fn rd, long addr, char *dst, size_t cap, size_t *len_out) {
    size_t n = 0;
    for (;;) {
        size_t to_page = g_pagesz - ((size_t)addr & (g_pagesz - 1));
        size_t want = to_page < 256 ? to_page : 256;
        if (want > cap - n) want = cap - n;
        if (want == 0) return -ERANGE;
        long rc = rd(dst + n, addr, want);
        if (rc) return rc;
        const char *nul = memchr(dst + n, 0, want);
        if (nul) {
            *len_out = (size_t)(nul - dst);
            return 0;
        }
        n += want;
        addr += (long)want;
    }
}

static long append_string(reader_fn rd, long addr, const char **out) {
    size_t len;
    char *dst = g_arena + g_arena_used;
    long rc = read_string(rd, addr, dst, VU_ARENA_SIZE - g_arena_used, &len);
    if (rc) return rc == -ERANGE ? -E2BIG : rc;
    g_arena_used += len + 1;
    *out = dst;
    return 0;
}

static long append_copy(const char *s, size_t len, const char **out) {
    if (len + 1 > VU_ARENA_SIZE - g_arena_used) return -E2BIG;
    char *dst = g_arena + g_arena_used;
    memcpy(dst, s, len);
    dst[len] = 0;
    g_arena_used += len + 1;
    *out = dst;
    return 0;
}

static long collect_guest(reader_fn rd, long vec, const char **refs, int *count) {
    int i = 0;
    while (vec) {
        if (i >= VU_MAX_ARGS) return -E2BIG;
        long p;
        long rc = rd(&p, vec + 8L * i, sizeof p);
        if (rc) return rc;
        if (!p) break;
        rc = append_string(rd, p, &refs[i]);
        if (rc) return rc;
        i++;
    }
    *count = i;
    return 0;
}

static long collect_local(char *const *vec, const char **refs, int *count) {
    int i = 0;
    while (vec && vec[i]) {
        if (i >= VU_MAX_ARGS) return -E2BIG;
        long rc = append_copy(vec[i], strlen(vec[i]), &refs[i]);
        if (rc) return rc;
        i++;
    }
    *count = i;
    return 0;
}

static long pread_all(int fd, void *dst, size_t len, size_t off) {
    char *p = dst;
    while (len) {
        long n = sc(SYS_pread64, fd, (long)p, (long)len, (long)off, 0, 0);
        if (n == -EINTR) continue;
        if (n < 0) return n;
        if (n == 0) return -ENOEXEC;
        p += n;
        len -= (size_t)n;
        off += (size_t)n;
    }
    return 0;
}

static long open_exec_file(const char *path, int check_exec, size_t *size) {
    long fd;
    if (g_cfg.open_exec) {
        fd = g_cfg.open_exec(path, g_cfg.user);
    } else {
        fd = sc(SYS_openat, AT_FDCWD, (long)path, O_RDONLY | O_CLOEXEC, 0, 0, 0);
        if (fd >= 0 && check_exec) {
            long rc = sc(SYS_faccessat, AT_FDCWD, (long)path, X_OK, 0, 0, 0);
            if (rc < 0) {
                close_fd(fd);
                return rc;
            }
        }
    }
    if (fd < 0) return fd;
    struct stat st;
    long rc = sc(SYS_fstat, fd, (long)&st, 0, 0, 0, 0);
    if (rc < 0) {
        close_fd(fd);
        return rc;
    }
    if (!S_ISREG(st.st_mode)) {
        close_fd(fd);
        return -EACCES;
    }
    *size = (size_t)st.st_size;
    return fd;
}

static long elf_read(elf_file *f, int fd, size_t size) {
    f->fd = fd;
    f->size = size;
    long rc = pread_all(fd, &f->eh, sizeof f->eh, 0);
    if (rc) return rc;
    const Elf64_Ehdr *h = &f->eh;
    if (memcmp(h->e_ident, ELFMAG, SELFMAG) != 0) return -ENOEXEC;
    if (h->e_ident[EI_CLASS] != ELFCLASS64 || h->e_ident[EI_DATA] != ELFDATA2LSB) return -ENOEXEC;
    if (h->e_machine != VU_ELF_MACHINE) return -ENOEXEC;
    if (h->e_type != ET_EXEC && h->e_type != ET_DYN) return -ENOEXEC;
    if (h->e_phentsize != sizeof(Elf64_Phdr) || h->e_phnum == 0 || h->e_phnum > VU_MAX_PH) return -ENOEXEC;
    size_t table = (size_t)h->e_phnum * sizeof(Elf64_Phdr);
    if (h->e_phoff > size || table > size - h->e_phoff) return -ENOEXEC;
    rc = pread_all(fd, f->ph, table, h->e_phoff);
    if (rc) return rc;
    int loads = 0;
    for (int i = 0; i < h->e_phnum; i++) {
        const Elf64_Phdr *p = &f->ph[i];
        if (p->p_type != PT_LOAD) continue;
        loads++;
        if (p->p_memsz < p->p_filesz || p->p_vaddr + p->p_memsz < p->p_vaddr) return -ENOEXEC;
        if (p->p_offset > size || p->p_filesz > size - p->p_offset) return -ENOEXEC;
    }
    return loads ? 0 : -ENOEXEC;
}

static void elf_bounds(const elf_file *f, uintptr_t *lo, uintptr_t *hi) {
    *lo = UINTPTR_MAX;
    *hi = 0;
    for (int i = 0; i < f->eh.e_phnum; i++) {
        const Elf64_Phdr *p = &f->ph[i];
        if (p->p_type != PT_LOAD) continue;
        uintptr_t l = page_down(p->p_vaddr), h = page_up(p->p_vaddr + p->p_memsz);
        if (l < *lo) *lo = l;
        if (h > *hi) *hi = h;
    }
}

static int prot_of(uint32_t flags) {
    return ((flags & PF_R) ? PROT_READ : 0) | ((flags & PF_W) ? PROT_WRITE : 0) | ((flags & PF_X) ? PROT_EXEC : 0);
}

static long map_segment(int fd, const Elf64_Phdr *ph, uintptr_t bias) {
    uintptr_t start = bias + ph->p_vaddr;
    uintptr_t page_lo = page_down(start);
    uintptr_t file_end = start + ph->p_filesz;
    uintptr_t file_hi = page_up(file_end);
    uintptr_t mem_hi = page_up(start + ph->p_memsz);
    int prot = prot_of(ph->p_flags);
    uintptr_t anon_lo = page_lo;

    if (ph->p_filesz) {
        size_t len = file_hi - page_lo;
        int mapped = 0;
        if ((ph->p_offset & (g_pagesz - 1)) == (ph->p_vaddr & (g_pagesz - 1))) {
            long off = (long)(ph->p_offset - (ph->p_vaddr & (g_pagesz - 1)));
            long r = sc(SYS_mmap, (long)page_lo, (long)len, prot, MAP_PRIVATE | MAP_FIXED, fd, off);
            mapped = r == (long)page_lo;
        }
        if (mapped) {
            if (ph->p_memsz > ph->p_filesz && (prot & PROT_WRITE) && file_hi > file_end) memset((void *)file_end, 0, file_hi - file_end);
        } else {
            long r = sc(SYS_mmap, (long)page_lo, (long)len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_FIXED | MAP_ANONYMOUS, -1, 0);
            if (IS_ERR(r)) return r;
            long rc = pread_all(fd, (void *)start, ph->p_filesz, ph->p_offset);
            if (rc) return rc;
            if (prot != (PROT_READ | PROT_WRITE)) {
                rc = sc(SYS_mprotect, (long)page_lo, (long)len, prot, 0, 0, 0);
                if (rc < 0) return rc;
            }
        }
        anon_lo = file_hi;
    }
    if (mem_hi > anon_lo) {
        long r = sc(SYS_mmap, (long)anon_lo, (long)(mem_hi - anon_lo), prot, MAP_PRIVATE | MAP_FIXED | MAP_ANONYMOUS, -1, 0);
        if (IS_ERR(r)) return r;
    }
    return 0;
}

static long elf_map(const elf_file *f, span *out, uintptr_t *bias) {
    uintptr_t lo, hi;
    elf_bounds(f, &lo, &hi);
    size_t len = hi - lo;
    long base;
    if (f->eh.e_type == ET_EXEC) {
        base = sc(SYS_mmap, (long)lo, (long)len, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        if (IS_ERR(base)) return base;
        if ((uintptr_t)base != lo) {
            sc(SYS_munmap, base, (long)len, 0, 0, 0, 0);
            return -ENOMEM;
        }
        *bias = 0;
    } else {
        base = sc(SYS_mmap, 0, (long)len, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (IS_ERR(base)) return base;
        *bias = (uintptr_t)base - lo;
    }
    out->base = (uintptr_t)base;
    out->len = len;
    for (int i = 0; i < f->eh.e_phnum; i++) {
        if (f->ph[i].p_type != PT_LOAD) continue;
        long rc = map_segment(f->fd, &f->ph[i], *bias);
        if (rc) {
            sc(SYS_munmap, base, (long)len, 0, 0, 0, 0);
            out->len = 0;
            return rc;
        }
    }
    return 0;
}

static uintptr_t phdr_address(const elf_file *f, uintptr_t bias) {
    for (int i = 0; i < f->eh.e_phnum; i++)
        if (f->ph[i].p_type == PT_PHDR) return bias + f->ph[i].p_vaddr;
    for (int i = 0; i < f->eh.e_phnum; i++) {
        const Elf64_Phdr *p = &f->ph[i];
        if (p->p_type == PT_LOAD && p->p_offset <= f->eh.e_phoff && f->eh.e_phoff < p->p_offset + p->p_filesz)
            return bias + p->p_vaddr + (f->eh.e_phoff - p->p_offset);
    }
    return 0;
}

static long elf_interp_path(const elf_file *f, char *buf, size_t cap) {
    for (int i = 0; i < f->eh.e_phnum; i++) {
        const Elf64_Phdr *p = &f->ph[i];
        if (p->p_type != PT_INTERP) continue;
        if (p->p_filesz < 2 || p->p_filesz > cap) return -ENOEXEC;
        long rc = pread_all(f->fd, buf, p->p_filesz, p->p_offset);
        if (rc) return rc;
        buf[p->p_filesz - 1] = 0;
        return 1;
    }
    return 0;
}

static int count_threads(void) {
    long dfd = sc(SYS_openat, AT_FDCWD, (long)"/proc/self/task", O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0, 0, 0);
    if (dfd < 0) return 1;
    char buf[1024];
    int count = 0;
    for (;;) {
        long n = sc(SYS_getdents64, dfd, (long)buf, sizeof buf, 0, 0, 0);
        if (n <= 0) break;
        for (long off = 0; off < n;) {
            const vu_dirent *d = (const vu_dirent *)(buf + off);
            if (d->name[0] != '.') count++;
            off += d->reclen;
        }
    }
    close_fd(dfd);
    return count;
}

static void close_cloexec(void) {
    long dfd = sc(SYS_openat, AT_FDCWD, (long)"/proc/self/fd", O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0, 0, 0);
    if (dfd < 0) return;
    char buf[1024];
    for (;;) {
        long n = sc(SYS_getdents64, dfd, (long)buf, sizeof buf, 0, 0, 0);
        if (n <= 0) break;
        for (long off = 0; off < n;) {
            const vu_dirent *d = (const vu_dirent *)(buf + off);
            off += d->reclen;
            if (d->name[0] < '0' || d->name[0] > '9') continue;
            long fd = 0;
            for (const char *c = d->name; *c; c++) fd = fd * 10 + (*c - '0');
            if (fd == dfd || (g_cfg.keep_fd_from >= 0 && fd >= g_cfg.keep_fd_from)) continue;
            long flags = sc(SYS_fcntl, fd, F_GETFD, 0, 0, 0, 0);
            if (flags >= 0 && (flags & FD_CLOEXEC)) close_fd(fd);
        }
    }
    close_fd(dfd);
}

static void reset_signal_handlers(void) {
    for (int sig = 1; sig <= 64; sig++) {
        if (sig == SIGKILL || sig == SIGSTOP || sig == SIGSYS) continue;
        ksigaction old;
        if (sc(SYS_rt_sigaction, sig, 0, (long)&old, 8, 0, 0) < 0) continue;
        if (old.handler == NULL || old.handler == (void *)1) continue;
        ksigaction dfl;
        memset(&dfl, 0, sizeof dfl);
        sc(SYS_rt_sigaction, sig, (long)&dfl, 0, 8, 0, 0);
    }
    struct {
        void *sp;
        int flags;
        size_t size;
    } alt = {NULL, 2, 0};
    sc(SYS_sigaltstack, (long)&alt, 0, 0, 0, 0, 0);
}

static void unmap_span(span *s) {
    if (s->len) sc(SYS_munmap, (long)s->base, (long)s->len, 0, 0, 0, 0);
    s->len = 0;
}

static void remember_exe(void) {
    size_t n = strlen(g_path);
    if (g_path[0] == '/') {
        memcpy(g_exe, g_path, n + 1);
        return;
    }
    long cwd = sc(SYS_getcwd, (long)g_exe, sizeof g_exe, 0, 0, 0, 0);
    size_t len = cwd > 0 ? strlen(g_exe) : 0;
    if (len + 1 + n + 1 > sizeof g_exe) {
        memcpy(g_exe, g_path, n < sizeof g_exe ? n + 1 : sizeof g_exe);
        g_exe[sizeof g_exe - 1] = 0;
        return;
    }
    if (len == 0 || g_exe[len - 1] != '/') g_exe[len++] = '/';
    memcpy(g_exe + len, g_path, n + 1);
}

typedef struct {
    unsigned long key, val;
} aux_t;

static long build_stack(uintptr_t phdr, unsigned phnum, uintptr_t interp_base, uintptr_t entry, unsigned long *sp_out, span *stack) {
    long m = sc(SYS_mmap, 0, VU_STACK_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_STACK, -1, 0);
    if (IS_ERR(m)) return m;
    sc(SYS_mprotect, m, (long)g_pagesz, PROT_NONE, 0, 0, 0);
    stack->base = (uintptr_t)m;
    stack->len = VU_STACK_SIZE;

    char *p = (char *)m + VU_STACK_SIZE;
    size_t n = strlen(g_execfn) + 1;
    p -= n;
    memcpy(p, g_execfn, n);
    unsigned long execfn_addr = (unsigned long)p;
    for (int i = g_ec - 1; i >= 0; i--) {
        n = strlen(g_ev[i]) + 1;
        p -= n;
        memcpy(p, g_ev[i], n);
        g_ev_addr[i] = (unsigned long)p;
    }
    for (int i = g_ac - 1; i >= 0; i--) {
        n = strlen(g_av[i]) + 1;
        p -= n;
        memcpy(p, g_av[i], n);
        g_av_addr[i] = (unsigned long)p;
    }
    p -= sizeof VU_PLATFORM;
    memcpy(p, VU_PLATFORM, sizeof VU_PLATFORM);
    unsigned long platform_addr = (unsigned long)p;
    p -= 16;
    unsigned long random_addr = (unsigned long)p;
    memset(p, 0, 16);
    sc(SYS_getrandom, (long)p, 16, 0, 0, 0, 0);
    p = (char *)((uintptr_t)p & ~(uintptr_t)15);

    aux_t aux[VU_MAX_AUX];
    int na = 0;
    aux[na++] = (aux_t){VU_AT_PHDR, phdr};
    aux[na++] = (aux_t){VU_AT_PHENT, sizeof(Elf64_Phdr)};
    aux[na++] = (aux_t){VU_AT_PHNUM, phnum};
    aux[na++] = (aux_t){VU_AT_PAGESZ, g_pagesz};
    aux[na++] = (aux_t){VU_AT_BASE, interp_base};
    aux[na++] = (aux_t){VU_AT_FLAGS, 0};
    aux[na++] = (aux_t){VU_AT_ENTRY, entry};
    aux[na++] = (aux_t){VU_AT_UID, (unsigned long)sc(SYS_getuid, 0, 0, 0, 0, 0, 0)};
    aux[na++] = (aux_t){VU_AT_EUID, (unsigned long)sc(SYS_geteuid, 0, 0, 0, 0, 0, 0)};
    aux[na++] = (aux_t){VU_AT_GID, (unsigned long)sc(SYS_getgid, 0, 0, 0, 0, 0, 0)};
    aux[na++] = (aux_t){VU_AT_EGID, (unsigned long)sc(SYS_getegid, 0, 0, 0, 0, 0, 0)};
    aux[na++] = (aux_t){VU_AT_PLATFORM, platform_addr};
    aux[na++] = (aux_t){VU_AT_HWCAP, g_hwcap};
    aux[na++] = (aux_t){VU_AT_CLKTCK, 100};
    aux[na++] = (aux_t){VU_AT_SECURE, 0};
    aux[na++] = (aux_t){VU_AT_RANDOM, random_addr};
    aux[na++] = (aux_t){VU_AT_HWCAP2, g_hwcap2};
    aux[na++] = (aux_t){VU_AT_EXECFN, execfn_addr};
    if (g_sysinfo) aux[na++] = (aux_t){VU_AT_SYSINFO_EHDR, g_sysinfo};
    if (g_minsigstk) aux[na++] = (aux_t){VU_AT_MINSIGSTKSZ, g_minsigstk};
    aux[na++] = (aux_t){VU_AT_NULL, 0};

    size_t words = 1 + (size_t)g_ac + 1 + (size_t)g_ec + 1 + 2 * (size_t)na;
    unsigned long *sp = (unsigned long *)(((uintptr_t)p - words * 8) & ~(uintptr_t)15);
    if ((uintptr_t)sp < (uintptr_t)m + 2 * g_pagesz) return -E2BIG;
    unsigned long *w = sp;
    *w++ = (unsigned long)g_ac;
    for (int i = 0; i < g_ac; i++) *w++ = g_av_addr[i];
    *w++ = 0;
    for (int i = 0; i < g_ec; i++) *w++ = g_ev_addr[i];
    *w++ = 0;
    for (int i = 0; i < na; i++) {
        *w++ = aux[i].key;
        *w++ = aux[i].val;
    }
    *sp_out = (unsigned long)sp;
    return 0;
}

__attribute__((noreturn)) static void jump_to(unsigned long entry, unsigned long sp) {
#if defined(__x86_64__)
    register unsigned long e __asm__("r11") = entry;
    register unsigned long s __asm__("r10") = sp;
    __asm__ volatile(
        "mov %%r10, %%rsp\n"
        "xor %%eax, %%eax\n xor %%ebx, %%ebx\n xor %%ecx, %%ecx\n xor %%edx, %%edx\n"
        "xor %%esi, %%esi\n xor %%edi, %%edi\n xor %%ebp, %%ebp\n xor %%r8d, %%r8d\n"
        "xor %%r9d, %%r9d\n xor %%r10d, %%r10d\n xor %%r12d, %%r12d\n xor %%r13d, %%r13d\n"
        "xor %%r14d, %%r14d\n xor %%r15d, %%r15d\n"
        "jmp *%%r11\n"
        :
        : "r"(e), "r"(s)
        : "memory");
#else
    register unsigned long e __asm__("x11") = entry;
    register unsigned long s __asm__("x10") = sp;
    __asm__ volatile(
        "mov sp, x10\n"
        "mov x0, xzr\n mov x1, xzr\n mov x2, xzr\n mov x3, xzr\n mov x4, xzr\n mov x5, xzr\n"
        "mov x6, xzr\n mov x7, xzr\n mov x8, xzr\n mov x9, xzr\n mov x10, xzr\n"
        "mov x12, xzr\n mov x13, xzr\n mov x14, xzr\n mov x15, xzr\n mov x16, xzr\n"
        "mov x17, xzr\n mov x18, xzr\n mov x19, xzr\n mov x20, xzr\n mov x21, xzr\n"
        "mov x22, xzr\n mov x23, xzr\n mov x24, xzr\n mov x25, xzr\n mov x26, xzr\n"
        "mov x27, xzr\n mov x28, xzr\n mov x29, xzr\n mov x30, xzr\n"
        "br x11\n"
        :
        : "r"(e), "r"(s)
        : "memory");
#endif
    __builtin_unreachable();
}

/* Past this point the old image is gone, so every failure ends the process the way a failed exec does in the kernel. */
static long commit(elf_file *main_elf, elf_file *interp_elf, void *ctx) {
    /* Never block SIGSYS: our seccomp gate (and Android app.policy) relies on SIGSYS delivery. */
    uint64_t all = ~(1ULL << (SIGSYS - 1));
    sc(SYS_rt_sigprocmask, SIG_BLOCK, (long)&all, 0, 8, 0, 0);
    reset_signal_handlers();
    sc(SYS_set_tid_address, 0, 0, 0, 0, 0, 0);
#if !defined(__ANDROID__)
    sc(SYS_set_robust_list, 0, 24, 0, 0, 0, 0);
#endif
    unmap_span(&g_cur.main);
    unmap_span(&g_cur.interp);

    span ms = {0, 0}, is = {0, 0};
    uintptr_t main_bias = 0, interp_bias = 0;
    if (elf_map(main_elf, &ms, &main_bias)) die();
    if (interp_elf && elf_map(interp_elf, &is, &interp_bias)) die();
    close_fd(main_elf->fd);
    if (interp_elf) close_fd(interp_elf->fd);
    close_cloexec();

    uintptr_t entry = main_bias + main_elf->eh.e_entry;
    uintptr_t run_at = interp_elf ? interp_bias + interp_elf->eh.e_entry : entry;
    unsigned long sp;
    span stack;
    if (build_stack(phdr_address(main_elf, main_bias), main_elf->eh.e_phnum, interp_elf ? interp_bias : 0, entry, &sp, &stack)) die();

    g_stale = g_cur.stack;
    g_cur.main = ms;
    g_cur.interp = is;
    g_cur.stack = stack;
    remember_exe();

    if (ctx) {
        vu_ctx_enter(ctx, run_at, sp);
        return 0;
    }
    uint64_t none = 0;
    sc(SYS_rt_sigprocmask, SIG_SETMASK, (long)&none, 0, 8, 0, 0);
    jump_to(run_at, sp);
}

static long rewrite_shebang(const char *head, long n) {
    const char *p = head + 2, *end = head + n;
    const char *line_end = memchr(head, '\n', (size_t)n);
    if (line_end) end = line_end;
    while (p < end && (*p == ' ' || *p == '\t')) p++;
    const char *interp = p;
    while (p < end && *p != ' ' && *p != '\t') p++;
    size_t interp_len = (size_t)(p - interp);
    while (p < end && (*p == ' ' || *p == '\t')) p++;
    const char *arg = p;
    size_t arg_len = (size_t)(end - arg);
    while (arg_len && (arg[arg_len - 1] == ' ' || arg[arg_len - 1] == '\t' || arg[arg_len - 1] == '\r')) arg_len--;
    if (interp_len == 0 || interp_len >= VU_PATH_MAX) return -ENOEXEC;

    const char *interp_ref, *arg_ref = NULL, *script_ref;
    long rc = append_copy(interp, interp_len, &interp_ref);
    if (rc) return rc;
    if (arg_len && (rc = append_copy(arg, arg_len, &arg_ref)) != 0) return rc;
    if ((rc = append_copy(g_path, strlen(g_path), &script_ref)) != 0) return rc;

    int k = 0;
    g_tmp[k++] = interp_ref;
    if (arg_ref) g_tmp[k++] = arg_ref;
    g_tmp[k++] = script_ref;
    for (int i = 1; i < g_ac; i++) {
        if (k >= VU_MAX_ARGS + 3) return -E2BIG;
        g_tmp[k++] = g_av[i];
    }
    for (int i = 0; i < k; i++) g_av[i] = g_tmp[i];
    g_ac = k;
    memcpy(g_path, interp_ref, interp_len + 1);
    return 0;
}

static long run_image(void *ctx) {
    for (int depth = 0;; depth++) {
        size_t size;
        long fd = open_exec_file(g_path, 1, &size);
        if (fd < 0) return fd;
        char head[256];
        long n = sc(SYS_pread64, fd, (long)head, sizeof head, 0, 0, 0);
        if (n >= 2 && head[0] == '#' && head[1] == '!') {
            close_fd(fd);
            if (depth >= VU_MAX_SHEBANG) return -ELOOP;
            long rc = rewrite_shebang(head, n);
            if (rc) return rc;
            continue;
        }
        long rc = elf_read(&g_main, (int)fd, size);
        if (rc) {
            close_fd(fd);
            return rc;
        }
        char interp_path[VU_INTERP_MAX];
        long has_interp = elf_interp_path(&g_main, interp_path, sizeof interp_path);
        if (has_interp < 0) {
            close_fd(fd);
            return has_interp;
        }
        if (has_interp) {
            size_t isize;
            long ifd = open_exec_file(interp_path, 0, &isize);
            if (ifd < 0) {
                close_fd(fd);
                return ifd;
            }
            rc = elf_read(&g_interp, (int)ifd, isize);
            if (!rc && elf_interp_path(&g_interp, interp_path, sizeof interp_path) != 0) rc = -ENOEXEC;
            if (rc) {
                close_fd(fd);
                close_fd(ifd);
                return rc;
            }
        }
        return commit(&g_main, has_interp ? &g_interp : NULL, ctx);
    }
}

static long prepare_and_run(const char *path, void *ctx) {
    size_t n = strlen(path);
    if (n == 0) return -ENOENT;
    if (n >= VU_PATH_MAX) return -ENAMETOOLONG;
    memcpy(g_path, path, n + 1);
    memcpy(g_execfn, path, n + 1);
    return run_image(ctx);
}

static long do_exec(long path_addr, long argv_addr, long envp_addr, void *ctx) {
    if (count_threads() > 1) return -ENOSYS;
    size_t len;
    long rc = read_string(vu_copy_from_guest, path_addr, g_execfn, sizeof g_execfn, &len);
    if (rc) return rc == -ERANGE ? -ENAMETOOLONG : rc;
    g_arena_used = 0;
    g_ac = 0;
    g_ec = 0;
    if ((rc = collect_guest(vu_copy_from_guest, argv_addr, g_av, &g_ac)) != 0) return rc;
    if ((rc = collect_guest(vu_copy_from_guest, envp_addr, g_ev, &g_ec)) != 0) return rc;
    if (len == 0) return -ENOENT;
    memcpy(g_path, g_execfn, len + 1);
    return run_image(ctx);
}

long vu_loader_start(const char *path, char *const argv[], char *const envp[]) {
    g_arena_used = 0;
    g_ac = 0;
    g_ec = 0;
    long rc = collect_local(argv, g_av, &g_ac);
    if (rc) return rc;
    rc = collect_local(envp, g_ev, &g_ec);
    if (rc) return rc;
    return prepare_and_run(path, NULL);
}

static long answer_readlink(long path_addr, long buf, long size, int *handled) {
    char name[32];
    size_t len;
    if (!g_exe[0] || read_string(vu_copy_from_guest, path_addr, name, sizeof name, &len) != 0) return 0;
    if (strcmp(name, "/proc/self/exe") != 0) return 0;
    size_t have = strlen(g_exe);
    size_t n = have < (size_t)size ? have : (size_t)size;
    long rc = vu_copy_to_guest(buf, g_exe, n);
    *handled = 1;
    return rc ? rc : (long)n;
}

void vu_loader_get_stack(unsigned long *base, unsigned long *len) {
    if (base) *base = (unsigned long)g_cur.stack.base;
    if (len) *len = (unsigned long)g_cur.stack.len;
}

long vu_loader_syscall(const vu_call *call, int *handled) {
    if (g_stale.len) unmap_span(&g_stale);
    const long *a = call->args;
    switch (call->nr) {
    case SYS_execve:
        *handled = 1;
        return do_exec(a[0], a[1], a[2], call->ctx);
    case SYS_execveat:
        *handled = 1;
        if (a[0] != AT_FDCWD || (a[4] & AT_EMPTY_PATH)) return -ENOSYS;
        return do_exec(a[1], a[2], a[3], call->ctx);
    case SYS_rseq:
        if (!g_cur.stack.len) return 0;
        *handled = 1;
        return -ENOSYS;
    case SYS_readlinkat:
        return answer_readlink(a[1], a[2], a[3], handled);
#ifdef SYS_readlink
    case SYS_readlink:
        return answer_readlink(a[0], a[1], a[2], handled);
#endif
    default:
        return 0;
    }
}
