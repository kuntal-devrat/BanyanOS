#include "vfs.h"

static size_t vfs_strlen(const char* s) {
    size_t n = 0;
    while (s[n] != '\0') {
        n++;
    }
    return n;
}

static int vfs_streq(const char* a, const char* b) {
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) return 0;
        i++;
    }
    return a[i] == b[i];
}

static int vfs_starts_with_dir(const char* path, const char* prefix) {
    size_t plen = vfs_strlen(prefix);
    size_t i = 0;
    for (; i < plen; i++) {
        if (path[i] != prefix[i]) return 0;
    }
    return path[plen] == '\0' || path[plen] == '/';
}

static int vfs_is_passthrough(const char* norm) {
    if (vfs_streq(norm, "/dev/null") ||
        vfs_streq(norm, "/dev/zero") ||
        vfs_streq(norm, "/dev/full") ||
        vfs_streq(norm, "/dev/random") ||
        vfs_streq(norm, "/dev/urandom") ||
        vfs_streq(norm, "/dev/tty") ||
        vfs_streq(norm, "/dev/ptmx") ||
        vfs_starts_with_dir(norm, "/dev/pts") ||
        vfs_starts_with_dir(norm, "/dev/shm") ||
        vfs_starts_with_dir(norm, "/dev/dri") ||
        vfs_streq(norm, "/dev/kgsl-3d0") ||
        vfs_streq(norm, "/dev/mali0") ||
        vfs_streq(norm, "/dev/ion") ||
        vfs_starts_with_dir(norm, "/dev/dma_heap") ||
        vfs_starts_with_dir(norm, "/proc/self") ||
        vfs_streq(norm, "/proc/meminfo") ||
        vfs_streq(norm, "/proc/cpuinfo") ||
        vfs_streq(norm, "/proc/stat") ||
        vfs_streq(norm, "/proc/version") ||
        vfs_starts_with_dir(norm, "/sys/devices/system/cpu")) {
        return 1;
    }
    return 0;
}

static int vfs_copy_two(const char* base, const char* rel, char* out, size_t out_size) {
    size_t blen = vfs_strlen(base);
    while (blen > 1 && base[blen - 1] == '/') {
        blen--;
    }
    size_t rlen = vfs_strlen(rel);
    /* Avoid double slash when rel is "/" */
    if (rlen == 1 && rel[0] == '/') {
        if (blen + 1 > out_size) return BANYAN_VFS_ERR_TOOLONG;
        for (size_t i = 0; i < blen; i++) out[i] = base[i];
        out[blen] = '\0';
        return BANYAN_VFS_OK;
    }
    size_t need = blen + rlen + 1;
    if (need > out_size) return BANYAN_VFS_ERR_TOOLONG;
    size_t pos = 0;
    for (size_t i = 0; i < blen; i++) out[pos++] = base[i];
    for (size_t i = 0; i < rlen; i++) out[pos++] = rel[i];
    out[pos] = '\0';
    return BANYAN_VFS_OK;
}

int banyan_vfs_normalize(const char* guest_path, char* out, size_t out_size) {
    if (!guest_path || !out || out_size < 2) return BANYAN_VFS_ERR_INVALID;
    if (guest_path[0] != '/') return BANYAN_VFS_ERR_INVALID;

    size_t pos = 0;
    out[pos++] = '/';

    const char* p = guest_path;
    while (*p != '\0') {
        while (*p == '/') p++;
        if (*p == '\0') break;

        const char* seg = p;
        size_t slen = 0;
        while (*p != '\0' && *p != '/') {
            p++;
            slen++;
        }

        if (slen == 1 && seg[0] == '.') {
            continue;
        }
        if (slen == 2 && seg[0] == '.' && seg[1] == '.') {
            /* Clamp at guest root "/" so traversal can never escape the sandbox. */
            if (pos > 1) {
                if (out[pos - 1] == '/') pos--;
                while (pos > 1 && out[pos - 1] != '/') pos--;
            }
            continue;
        }

        if (pos > 1) {
            if (pos + 1 >= out_size) return BANYAN_VFS_ERR_TOOLONG;
            out[pos++] = '/';
        }
        if (pos + slen >= out_size) return BANYAN_VFS_ERR_TOOLONG;
        for (size_t i = 0; i < slen; i++) {
            out[pos++] = seg[i];
        }
    }

    out[pos] = '\0';
    return BANYAN_VFS_OK;
}

int banyan_vfs_resolve(const banyan_vfs_config_t* cfg, const char* guest_path, char* out, size_t out_size) {
    if (!cfg || !cfg->rootfs || cfg->rootfs[0] != '/' || !guest_path || !out || out_size < 2) {
        return BANYAN_VFS_ERR_INVALID;
    }

    char norm[BANYAN_VFS_MAX_PATH];
    int rc = banyan_vfs_normalize(guest_path, norm, sizeof(norm));
    if (rc != BANYAN_VFS_OK) return rc;

    if (vfs_is_passthrough(norm)) {
        size_t nlen = vfs_strlen(norm);
        if (nlen + 1 > out_size) return BANYAN_VFS_ERR_TOOLONG;
        for (size_t i = 0; i <= nlen; i++) out[i] = norm[i];
        return BANYAN_VFS_PASSTHROUGH;
    }

    if (cfg->data_dir && cfg->data_dir[0] == '/' && vfs_starts_with_dir(norm, "/data")) {
        const char* rel = norm + 5;
        return vfs_copy_two(cfg->data_dir, (*rel == '\0') ? "/" : rel, out, out_size);
    }
    if (cfg->tmp_dir && cfg->tmp_dir[0] == '/' && vfs_starts_with_dir(norm, "/tmp")) {
        const char* rel = norm + 4;
        return vfs_copy_two(cfg->tmp_dir, (*rel == '\0') ? "/" : rel, out, out_size);
    }

    return vfs_copy_two(cfg->rootfs, norm, out, out_size);
}
