/* vinelinkd: guest side of VineLink. Frames on vsock 5800, agent bridge on 5801, logcat on 5802. AF_UNIX stands in for vsock with VINELINK_HOST_UNIX. */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifndef VINELINK_HOST_UNIX
#include <linux/vm_sockets.h>
#endif

#include "lz4_lite.h"
#include "vinelink_proto.h"
#include "vl_damage.h"

#define VINEFB_MAGIC 0x31424656u
#define VINEFB_VERSION 1u
#define VINEFB_HEADER_SIZE 4096u
#define FRAME_CAP (4u * 1024u * 1024u)
#define TILE_MAX_RAW (1u << 20)
#define MAX_INFLIGHT 2u
#define MAX_FPS 240u
#define DEFAULT_FPS 30u
#define DEFAULT_DPI 320u
#define ACK_STALL_MS 20000
#define SEND_STALL_MS 10000
#define HELLO_WAIT_MS 10000
#define SOURCE_RETRY_MS 500
#define IDLE_POLL_MS 50
#define IDLE_AFTER 60u
#define FB_PROBE_MS 3000
#define CAP_TIMEOUT_MS 8000
#define MAX_BRIDGES 16
#define RX_MAX_PAYLOAD 256u

struct config {
    const char *fb_path;
    const char *agent_path;
    const char *screencap;
    const char *logcat;
    const char *cmdline;
    const char *source;
    const char *unix_prefix;
    uint32_t fps;
    uint32_t cap_interval_ms;
    int no_agent;
    int no_logcat;
};

static struct config g_cfg = {"/vine/vinefb", "/vine/agent.sock", "/system/bin/screencap", "/system/bin/logcat", "/proc/cmdline", "auto", NULL, DEFAULT_FPS, 400, 0, 0};
static volatile sig_atomic_t g_stop;
static uint32_t g_dpi = DEFAULT_DPI;
static int g_live_threads;

static int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void say(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fputs("vinelinkd: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

static int send_all(int fd, const uint8_t *p, size_t n, int stall_ms) {
    size_t sent = 0;
    while (sent < n) {
        if (g_stop) return -1;
        const ssize_t r = send(fd, p + sent, n - sent, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (r > 0) {
            sent += (size_t)r;
            continue;
        }
        if (r < 0 && errno == EINTR) continue;
        if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct pollfd pf = {fd, POLLOUT, 0};
            const int pr = poll(&pf, 1, stall_ms);
            if (pr == 0 || (pr < 0 && errno != EINTR)) return -1;
            continue;
        }
        return -1;
    }
    return 0;
}

/* Reads until want bytes, end of file or the deadline. Returns the byte count or -1. */
static ssize_t read_until(int fd, uint8_t *dst, size_t want, int64_t deadline_ms) {
    size_t got = 0;
    while (got < want && !g_stop) {
        const int64_t left = deadline_ms - now_ms();
        if (left <= 0) return -1;
        struct pollfd pf = {fd, POLLIN, 0};
        const int pr = poll(&pf, 1, (int)left);
        if (pr < 0 && errno != EINTR) return -1;
        if (pr <= 0) continue;
        const ssize_t r = read(fd, dst + got, want - got);
        if (r > 0) {
            got += (size_t)r;
        } else if (r == 0) {
            break;
        } else if (errno != EINTR && errno != EAGAIN) {
            return -1;
        }
    }
    return g_stop ? -1 : (ssize_t)got;
}

static pid_t spawn_read(const char *path, char *const argv[], int *rfd) {
    int p[2];
    if (pipe2(p, O_CLOEXEC) != 0) return -1;
    const pid_t pid = fork();
    if (pid < 0) {
        close(p[0]);
        close(p[1]);
        return -1;
    }
    if (pid == 0) {
        const int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) dup2(nul, 0);
        dup2(p[1], 1);
        signal(SIGPIPE, SIG_DFL);
        execv(path, argv);
        _exit(127);
    }
    close(p[1]);
    *rfd = p[0];
    return pid;
}

static void reap(pid_t pid, int grace_ms) {
    for (int i = 0; i < grace_ms / 10; i++) {
        if (waitpid(pid, NULL, WNOHANG) == pid) return;
        usleep(10000);
    }
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
}

/* Screen sources */

struct vbuf {
    uint8_t *p;
    size_t cap;
};

struct geom {
    uint32_t width, height, format;
};

struct fbhdr {
    uint32_t magic, version, width, height, stride, format, data_offset, capacity;
    uint32_t frame_seq, frame_count;
    uint32_t reserved[6];
};

enum { SRC_NONE = 0, SRC_FB = 1, SRC_CAP = 2 };

struct source {
    int kind;
    int fd;
    uint8_t *map;
    size_t map_len;
    uint32_t last_seq, last_count;
    int have_last;
    int fails;
    int64_t probed_ms;
};

static int vbuf_reserve(struct vbuf *b, size_t n) {
    if (b->cap >= n) return 0;
    uint8_t *q = realloc(b->p, n);
    if (!q) return -1;
    b->p = q;
    b->cap = n;
    return 0;
}

static int geom_ok(uint32_t w, uint32_t h, uint32_t format) {
    return w > 0 && h > 0 && w <= VL_MAX_DIMENSION && h <= VL_MAX_DIMENSION && format <= VL_FMT_RGBX_8888;
}

static int fb_header_ok(const struct fbhdr *c, size_t map_len) {
    if (c->magic != VINEFB_MAGIC || c->version != VINEFB_VERSION || c->data_offset != VINEFB_HEADER_SIZE) return 0;
    if (!geom_ok(c->width, c->height, c->format)) return 0;
    if (c->stride < (uint64_t)c->width * vl_bytes_per_pixel(c->format)) return 0;
    if ((uint64_t)c->stride * c->height > c->capacity) return 0;
    return (uint64_t)VINEFB_HEADER_SIZE + c->capacity <= map_len;
}

static void fb_close(struct source *s) {
    if (s->map) munmap(s->map, s->map_len);
    if (s->fd >= 0) close(s->fd);
    s->map = NULL;
    s->map_len = 0;
    s->fd = -1;
    s->have_last = 0;
}

static int fb_map(struct source *s) {
    struct stat st, ps;
    if (s->fd >= 0 && fstat(s->fd, &st) == 0 && stat(g_cfg.fb_path, &ps) == 0 && (ps.st_ino != st.st_ino || ps.st_dev != st.st_dev)) fb_close(s);
    if (s->fd < 0) {
        s->fd = open(g_cfg.fb_path, O_RDONLY | O_CLOEXEC);
        if (s->fd < 0) return -1;
    }
    if (fstat(s->fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < (off_t)VINEFB_HEADER_SIZE) return -1;
    if (s->map && s->map_len == (size_t)st.st_size) return 0;
    if (s->map) munmap(s->map, s->map_len);
    s->map = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_SHARED, s->fd, 0);
    s->map_len = (size_t)st.st_size;
    if (s->map == MAP_FAILED) {
        s->map = NULL;
        s->map_len = 0;
        return -1;
    }
    return 0;
}

static int fb_probe(struct source *s) {
    struct fbhdr c;
    if (fb_map(s) != 0) return -1;
    memcpy(&c, s->map, sizeof c);
    return fb_header_ok(&c, s->map_len) ? 0 : -1;
}

/* 1 when a new frame was copied into out (tightly packed), 0 when nothing new, -1 when the file is unusable. */
static int fb_grab(struct source *s, struct vbuf *out, struct geom *g, int force) {
    if (fb_map(s) != 0) return -1;
    for (int tries = 0; tries < 4; tries++) {
        const struct fbhdr *h = (const struct fbhdr *)s->map;
        const uint32_t seq1 = __atomic_load_n(&h->frame_seq, __ATOMIC_ACQUIRE);
        if (seq1 & 1u) {
            usleep(1000);
            continue;
        }
        struct fbhdr c;
        memcpy(&c, h, sizeof c);
        if (!fb_header_ok(&c, s->map_len)) return -1;
        if (!force && s->have_last && seq1 == s->last_seq && c.frame_count == s->last_count) return 0;
        const size_t row = (size_t)c.width * vl_bytes_per_pixel(c.format);
        if (vbuf_reserve(out, row * c.height) != 0) return -1;
        const uint8_t *src = s->map + VINEFB_HEADER_SIZE;
        for (uint32_t y = 0; y < c.height; y++) memcpy(out->p + (size_t)y * row, src + (size_t)y * c.stride, row);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&h->frame_seq, __ATOMIC_RELAXED) != seq1) continue;
        s->last_seq = seq1;
        s->last_count = c.frame_count;
        s->have_last = 1;
        g->width = c.width;
        g->height = c.height;
        g->format = c.format;
        return 1;
    }
    return 0;
}

static int cap_format(uint32_t pixel_format) {
    switch (pixel_format) {
        case 1: return VL_FMT_RGBA_8888;
        case 2: return VL_FMT_RGBX_8888;
        case 4: return VL_FMT_RGB_565;
        case 5: return VL_FMT_BGRA_8888;
        default: return -1;
    }
}

/* screencap raw output: width, height, pixel format, an optional colour space word on newer Android, then tight rows. */
static int cap_grab(struct vbuf *out, struct geom *g) {
    char *argv[] = {(char *)g_cfg.screencap, NULL};
    int rfd = -1;
    const pid_t pid = spawn_read(g_cfg.screencap, argv, &rfd);
    if (pid < 0) return -1;
    const int64_t deadline = now_ms() + CAP_TIMEOUT_MS;
    uint8_t head[12];
    int ok = 0;
    if (read_until(rfd, head, sizeof head, deadline) == (ssize_t)sizeof head) {
        const uint32_t w = vl_get32(head), h = vl_get32(head + 4);
        const int fmt = cap_format(vl_get32(head + 8));
        if (fmt >= 0 && geom_ok(w, h, (uint32_t)fmt)) {
            const size_t n = (size_t)w * h * vl_bytes_per_pixel((uint32_t)fmt);
            if (vbuf_reserve(out, n + 4) == 0) {
                const ssize_t got = read_until(rfd, out->p, n + 4, deadline);
                if (got == (ssize_t)(n + 4)) memmove(out->p, out->p + 4, n);
                if (got == (ssize_t)n || got == (ssize_t)(n + 4)) {
                    g->width = w;
                    g->height = h;
                    g->format = (uint32_t)fmt;
                    ok = 1;
                }
            }
        }
    }
    close(rfd);
    reap(pid, ok ? 300 : 0);
    return ok ? 1 : -1;
}

static void src_init(struct source *s) {
    memset(s, 0, sizeof *s);
    s->fd = -1;
}

static void src_select(struct source *s) {
    fb_close(s);
    s->kind = SRC_NONE;
    s->fails = 0;
    if (strcmp(g_cfg.source, "screencap") != 0) {
        if (fb_probe(s) == 0) {
            s->kind = SRC_FB;
            return;
        }
        fb_close(s);
    }
    if (strcmp(g_cfg.source, "fb") != 0 && access(g_cfg.screencap, X_OK) == 0) s->kind = SRC_CAP;
}

static int src_grab(struct source *s, struct vbuf *out, struct geom *g, int force, int64_t now) {
    if (s->kind == SRC_NONE) src_select(s);
    if (s->kind == SRC_CAP && strcmp(g_cfg.source, "screencap") != 0 && now - s->probed_ms >= FB_PROBE_MS) {
        s->probed_ms = now;
        if (fb_probe(s) == 0) s->kind = SRC_FB;
        else fb_close(s);
    }
    int r = -1;
    if (s->kind == SRC_FB) r = fb_grab(s, out, g, force);
    else if (s->kind == SRC_CAP) r = cap_grab(out, g);
    if (r < 0 && ++s->fails >= 10) s->kind = SRC_NONE;
    if (r >= 0) s->fails = 0;
    return r;
}

/* Frame encoder */

struct enc {
    uint8_t *buf;
    size_t cap, len;
    uint32_t tiles;
    uint32_t *table;
    uint8_t *gather;
};

static int enc_init(struct enc *e) {
    e->cap = VL_HEADER_SIZE + FRAME_CAP;
    e->buf = malloc(e->cap);
    e->table = malloc(VL_LZ4_HASH_ENTRIES * sizeof *e->table);
    e->gather = malloc(TILE_MAX_RAW);
    e->len = 0;
    e->tiles = 0;
    return e->buf && e->table && e->gather ? 0 : -1;
}

static void enc_free(struct enc *e) {
    free(e->buf);
    free(e->table);
    free(e->gather);
    memset(e, 0, sizeof *e);
}

static void enc_begin(struct enc *e) {
    e->len = VL_HEADER_SIZE + VL_FRAME_SIZE;
    e->tiles = 0;
}

static uint32_t band_rows(uint32_t w, uint32_t bpp) {
    const uint32_t rows = TILE_MAX_RAW / (w * bpp);
    return rows ? rows : 1;
}

/* Appends one rectangle of a tightly packed frame (at most TILE_MAX_RAW bytes). Returns -1 when the frame is full. */
static int enc_add(struct enc *e, const uint8_t *frame, uint32_t frame_w, uint32_t bpp, uint32_t x, uint32_t y, uint32_t w, uint32_t h, int use_lz4) {
    const size_t raw = (size_t)w * h * bpp;
    const size_t need = VL_TILE_HEADER_SIZE + (use_lz4 ? vl_lz4_bound(raw) : raw);
    if (raw > TILE_MAX_RAW || e->tiles >= VL_MAX_TILES || e->len + need > e->cap) return -1;
    const size_t stride = (size_t)frame_w * bpp, row = (size_t)w * bpp;
    const uint8_t *src = frame + (size_t)y * stride + (size_t)x * bpp;
    if (row != stride) {
        for (uint32_t r = 0; r < h; r++) memcpy(e->gather + (size_t)r * row, src + (size_t)r * stride, row);
        src = e->gather;
    }
    uint8_t *dst = e->buf + e->len + VL_TILE_HEADER_SIZE;
    size_t n = 0;
    uint8_t codec = VL_CODEC_RAW;
    if (use_lz4) {
        n = vl_lz4_compress(src, raw, dst, vl_lz4_bound(raw), e->table);
        if (n > 0 && n < raw) codec = VL_CODEC_LZ4;
    }
    if (codec == VL_CODEC_RAW) {
        memcpy(dst, src, raw);
        n = raw;
    }
    const struct vl_tile t = {(uint16_t)x, (uint16_t)y, (uint16_t)w, (uint16_t)h, codec, (uint32_t)n};
    vl_tile_write(e->buf + e->len, &t);
    e->len += VL_TILE_HEADER_SIZE + n;
    e->tiles++;
    return 0;
}

static void enc_finish(struct enc *e, uint32_t frame_id, uint32_t flags, uint32_t seq) {
    const struct vl_frame f = {frame_id, e->tiles, flags};
    vl_header_write(e->buf, VL_FRAME, 0, (uint32_t)(e->len - VL_HEADER_SIZE), seq);
    vl_frame_write(e->buf + VL_HEADER_SIZE, &f);
}

/* ACK pacing */

struct pacer {
    uint32_t ids[MAX_INFLIGHT];
    int64_t at[MAX_INFLIGHT];
    unsigned n;
    uint32_t next_id;
};

static int pacer_can_send(const struct pacer *p) { return p->n < MAX_INFLIGHT; }

static uint32_t pacer_send(struct pacer *p, int64_t now) {
    if (p->n >= MAX_INFLIGHT) return 0;
    if (++p->next_id == 0) p->next_id = 1;
    p->ids[p->n] = p->next_id;
    p->at[p->n++] = now;
    return p->next_id;
}

static int pacer_ack(struct pacer *p, uint32_t id) {
    for (unsigned i = 0; i < p->n; i++) {
        if (p->ids[i] != id) continue;
        for (unsigned j = i + 1; j < p->n; j++) {
            p->ids[j - 1] = p->ids[j];
            p->at[j - 1] = p->at[j];
        }
        p->n--;
        return 1;
    }
    return 0;
}

/* Receive side parser, phone messages are tiny */

struct rx {
    uint8_t buf[VL_HEADER_SIZE + RX_MAX_PAYLOAD];
    size_t have, used, skip;
};

/* 1 when the socket made progress or had nothing, 0 on end of file, -1 on error. */
static int rx_fill(struct rx *r, int fd) {
    const ssize_t n = recv(fd, r->buf + r->have, sizeof r->buf - r->have, MSG_DONTWAIT);
    if (n > 0) {
        r->have += (size_t)n;
        return 1;
    }
    if (n == 0) return 0;
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? 1 : -1;
}

/* 1 with a complete message (valid until the next call), 0 when more bytes are needed, -1 on a bad header. */
static int rx_next(struct rx *r, struct vl_header *h, const uint8_t **payload) {
    if (r->used) {
        memmove(r->buf, r->buf + r->used, r->have - r->used);
        r->have -= r->used;
        r->used = 0;
    }
    for (;;) {
        if (r->skip && r->have) {
            const size_t n = r->have < r->skip ? r->have : r->skip;
            memmove(r->buf, r->buf + n, r->have - n);
            r->have -= n;
            r->skip -= n;
            continue;
        }
        if (r->skip || r->have < VL_HEADER_SIZE) return 0;
        if (vl_header_read(r->buf, h) < 0) return -1;
        if (h->length > RX_MAX_PAYLOAD) {
            memmove(r->buf, r->buf + VL_HEADER_SIZE, r->have - VL_HEADER_SIZE);
            r->have -= VL_HEADER_SIZE;
            r->skip = h->length;
            continue;
        }
        if (r->have < VL_HEADER_SIZE + h->length) return 0;
        *payload = r->buf + VL_HEADER_SIZE;
        r->used = VL_HEADER_SIZE + h->length;
        return 1;
    }
}

/* Frame session */

struct session {
    int fd;
    uint32_t features, peer_w, peer_h;
    uint32_t tx_seq, fps;
    struct pacer pacer;
    struct source src;
    struct geom geom;
    int have_geom, logged_kind;
    struct vbuf cur, prev;
    uint8_t *dirty;
    size_t dirty_cap;
    struct vd_rect rects[VD_MAX_RECTS];
    uint32_t nrects, rect_i, row_off;
    int work_keyframe, keyframe_req;
    int64_t next_capture_ms;
    uint32_t idle;
    struct enc enc;
    struct rx rx;
};

static int s_send(struct session *s, uint8_t type, const uint8_t *payload, size_t len) {
    uint8_t buf[VL_HEADER_SIZE + 256];
    if (len > 256) return -1;
    vl_header_write(buf, type, 0, (uint32_t)len, s->tx_seq++);
    if (len) memcpy(buf + VL_HEADER_SIZE, payload, len);
    return send_all(s->fd, buf, VL_HEADER_SIZE + len, SEND_STALL_MS);
}

static void s_log(struct session *s, int level, const char *fmt, ...) {
    uint8_t buf[1 + 200];
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf((char *)buf + 1, sizeof buf - 1, fmt, ap);
    va_end(ap);
    say("%s", (char *)buf + 1);
    buf[0] = (uint8_t)level;
    if (n > 0) s_send(s, VL_LOG, buf, 1 + (size_t)(n < 200 ? n : 200));
}

static int s_handshake(struct session *s) {
    const struct vl_hello mine = {VL_VERSION, VL_FEATURE_LZ4 | VL_FEATURE_DAMAGE, VL_MAX_DIMENSION, VL_MAX_DIMENSION};
    uint8_t out[VL_HELLO_SIZE];
    vl_hello_write(out, &mine);
    if (s_send(s, VL_HELLO, out, sizeof out) != 0) return -1;
    const int64_t deadline = now_ms() + HELLO_WAIT_MS;
    for (;;) {
        struct vl_header h;
        const uint8_t *p;
        const int r = rx_next(&s->rx, &h, &p);
        if (r < 0) return -1;
        if (r == 1) {
            struct vl_hello theirs;
            if (h.type != VL_HELLO || vl_hello_read(p, h.length, &theirs) < 0 || theirs.version != VL_VERSION) return -1;
            s->features = mine.features & theirs.features;
            s->peer_w = theirs.max_width;
            s->peer_h = theirs.max_height;
            return 0;
        }
        const int64_t left = deadline - now_ms();
        if (left <= 0 || g_stop) return -1;
        struct pollfd pf = {s->fd, POLLIN, 0};
        if (poll(&pf, 1, (int)left) < 0 && errno != EINTR) return -1;
        if (rx_fill(&s->rx, s->fd) <= 0) return -1;
    }
}

/* 0 to go on, 1 when the phone said goodbye. */
static int s_message(struct session *s, const struct vl_header *h, const uint8_t *p) {
    switch (h->type) {
        case VL_ACK:
            if (h->length >= 4) pacer_ack(&s->pacer, vl_get32(p));
            break;
        case VL_KEYFRAME_REQ:
            s->keyframe_req = 1;
            s->nrects = s->rect_i = s->row_off = 0;
            s->next_capture_ms = 0;
            break;
        case VL_SET_FPS:
            if (h->length >= 4) {
                const uint32_t v = vl_get32(p);
                s->fps = v > MAX_FPS ? MAX_FPS : v;
            }
            break;
        case VL_PING:
            if (h->length >= 8 && s_send(s, VL_PONG, p, 8) != 0) return 1;
            break;
        case VL_BYE: return 1;
        default: break;
    }
    return 0;
}

static int s_drain(struct session *s) {
    struct vl_header h;
    const uint8_t *p;
    int r;
    while ((r = rx_next(&s->rx, &h, &p)) == 1) {
        if (s_message(s, &h, p)) return 1;
    }
    return r < 0 ? -1 : 0;
}

static int s_interval_ms(const struct session *s) {
    uint32_t ms = s->fps ? 1000u / s->fps : 1000u;
    if (s->src.kind == SRC_CAP && ms < g_cfg.cap_interval_ms) ms = g_cfg.cap_interval_ms;
    if (s->idle >= IDLE_AFTER && ms < IDLE_POLL_MS) ms = IDLE_POLL_MS;
    return (int)ms;
}

static void s_full_rect(const struct session *s, struct vd_rect *r) {
    r->x = 0;
    r->y = 0;
    r->w = s->geom.width;
    r->h = s->geom.height;
}

/* 0 on success, -1 when the connection must end. */
static int s_capture(struct session *s, int64_t now) {
    struct geom g = s->geom;
    const int r = src_grab(&s->src, &s->cur, &g, s->keyframe_req || !s->have_geom, now);
    if (s->src.kind != s->logged_kind && s->src.kind != SRC_NONE) {
        s->logged_kind = s->src.kind;
        s_log(s, 2, "screen source: %s", s->src.kind == SRC_FB ? "vinefb" : "screencap");
    }
    s->next_capture_ms = now + (r < 0 ? SOURCE_RETRY_MS : s_interval_ms(s));
    if (r <= 0) return 0;
    const uint32_t bpp = vl_bytes_per_pixel(g.format);
    if (!s->have_geom || g.width != s->geom.width || g.height != s->geom.height || g.format != s->geom.format) {
        if (g.width > s->peer_w || g.height > s->peer_h) {
            s_log(s, 0, "display %ux%u is larger than the phone accepts", g.width, g.height);
            return -1;
        }
        struct vl_display d = {g.width, g.height, g.format, g_dpi, s->fps ? s->fps : DEFAULT_FPS};
        uint8_t out[VL_DISPLAY_SIZE];
        vl_display_write(out, &d);
        if (s_send(s, VL_DISPLAY, out, sizeof out) != 0) return -1;
        s->geom = g;
        s->have_geom = 1;
        s->keyframe_req = 1;
        if (vbuf_reserve(&s->prev, (size_t)g.width * g.height * bpp) != 0) return -1;
    }
    const size_t cells = (size_t)vd_cells(g.width) * vd_cells(g.height);
    if (s->dirty_cap < cells) {
        uint8_t *q = realloc(s->dirty, cells);
        if (!q) return -1;
        s->dirty = q;
        s->dirty_cap = cells;
    }
    s->work_keyframe = 0;
    s->rect_i = s->row_off = 0;
    if (s->keyframe_req) {
        s_full_rect(s, &s->rects[0]);
        s->nrects = 1;
        s->work_keyframe = 1;
        s->keyframe_req = 0;
    } else {
        s->nrects = vd_plan(s->cur.p, s->prev.p, g.width, g.height, bpp, s->dirty, s->rects, VD_MAX_RECTS);
        if (s->nrects && !(s->features & VL_FEATURE_DAMAGE)) {
            s_full_rect(s, &s->rects[0]);
            s->nrects = 1;
            s->work_keyframe = 1;
        }
    }
    s->idle = s->nrects ? 0 : s->idle + 1;
    return 0;
}

/* Sends one frame from the work list. 0 on success, -1 when the connection must end. */
static int s_emit(struct session *s, int64_t now) {
    struct enc *e = &s->enc;
    const uint32_t bpp = vl_bytes_per_pixel(s->geom.format);
    const int lz4 = (s->features & VL_FEATURE_LZ4) != 0;
    enc_begin(e);
    while (s->rect_i < s->nrects) {
        const struct vd_rect *r = &s->rects[s->rect_i];
        const uint32_t rows = vd_min(band_rows(r->w, bpp), r->h - s->row_off);
        if (enc_add(e, s->cur.p, s->geom.width, bpp, r->x, r->y + s->row_off, r->w, rows, lz4) != 0) break;
        s->row_off += rows;
        if (s->row_off >= r->h) {
            s->rect_i++;
            s->row_off = 0;
        }
    }
    if (e->tiles == 0) return -1;
    enc_finish(e, pacer_send(&s->pacer, now), s->work_keyframe ? VL_FRAME_KEYFRAME : 0, s->tx_seq++);
    if (send_all(s->fd, e->buf, e->len, SEND_STALL_MS) != 0) return -1;
    if (s->rect_i >= s->nrects) {
        const struct vbuf t = s->cur;
        s->cur = s->prev;
        s->prev = t;
        s->nrects = s->rect_i = s->row_off = 0;
        s->work_keyframe = 0;
    }
    return 0;
}

/* Runs one connection. Returns a newer connection that took over, or -1. */
static int run_session(int fd, int listen_fd) {
    struct session *s = calloc(1, sizeof *s);
    int next = -1;
    if (!s) {
        close(fd);
        return -1;
    }
    s->fd = fd;
    s->fps = g_cfg.fps;
    s->keyframe_req = 1;
    src_init(&s->src);
    if (enc_init(&s->enc) != 0 || s_handshake(s) != 0) goto done;
    while (!g_stop) {
        const int dr = s_drain(s);
        if (dr != 0) break;
        const int64_t now = now_ms();
        const int can_send = pacer_can_send(&s->pacer);
        const int working = s->rect_i < s->nrects;
        int timeout = 1000;
        if (s->fps != 0 && can_send) {
            const int64_t wait = working ? 0 : s->next_capture_ms - now;
            timeout = wait <= 0 ? 0 : (wait > 1000 ? 1000 : (int)wait);
        }
        struct pollfd pf[2] = {{fd, POLLIN, 0}, {listen_fd, POLLIN, 0}};
        const int pr = poll(pf, 2, timeout);
        if (pr < 0 && errno != EINTR) break;
        if (pr > 0 && (pf[1].revents & POLLIN)) {
            next = accept4(listen_fd, NULL, NULL, SOCK_CLOEXEC);
            if (next >= 0) break;
        }
        if (pr > 0 && (pf[0].revents & (POLLIN | POLLHUP | POLLERR)) && rx_fill(&s->rx, fd) <= 0) break;
        const int64_t t = now_ms();
        if (s->pacer.n > 0 && t - s->pacer.at[0] > ACK_STALL_MS) {
            say("the phone stopped acknowledging frames");
            break;
        }
        if (s->fps == 0 || !pacer_can_send(&s->pacer)) continue;
        if (s->rect_i < s->nrects) {
            if (s_emit(s, t) != 0) break;
        } else if (t >= s->next_capture_ms) {
            if (s_capture(s, t) != 0) break;
        }
    }
done:
    if (!g_stop) s_send(s, VL_BYE, NULL, 0);
    close(fd);
    fb_close(&s->src);
    enc_free(&s->enc);
    free(s->cur.p);
    free(s->prev.p);
    free(s->dirty);
    free(s);
    return next;
}

/* Byte relay with half close, used for the agent bridge */

struct half {
    uint8_t data[16384];
    size_t off, len;
    int eof, shut;
};

static int is_retry(int e) { return e == EAGAIN || e == EWOULDBLOCK || e == EINTR; }

static int relay_read(int from, struct half *h) {
    const ssize_t r = recv(from, h->data, sizeof h->data, MSG_DONTWAIT);
    if (r > 0) {
        h->off = 0;
        h->len = (size_t)r;
        return 0;
    }
    if (r == 0) {
        h->eof = 1;
        return 0;
    }
    return is_retry(errno) ? 0 : -1;
}

static int relay_write(int to, struct half *h) {
    const ssize_t r = send(to, h->data + h->off, h->len - h->off, MSG_NOSIGNAL | MSG_DONTWAIT);
    if (r > 0) {
        h->off += (size_t)r;
        if (h->off == h->len) h->off = h->len = 0;
        return 0;
    }
    return r < 0 && is_retry(errno) ? 0 : -1;
}

/* Copies both ways until both sides have finished. 0 on a clean end, -1 on an error. */
static int vl_relay(int a, int b) {
    struct half *ab = calloc(1, sizeof *ab), *ba = calloc(1, sizeof *ba);
    int rc = 0;
    if (!ab || !ba) rc = -1;
    while (rc == 0 && !g_stop) {
        if (ab->eof && !ab->len && !ab->shut) {
            shutdown(b, SHUT_WR);
            ab->shut = 1;
        }
        if (ba->eof && !ba->len && !ba->shut) {
            shutdown(a, SHUT_WR);
            ba->shut = 1;
        }
        if (ab->shut && ba->shut) break;
        struct pollfd p[2] = {{a, 0, 0}, {b, 0, 0}};
        if (!ab->eof && !ab->len) p[0].events |= POLLIN;
        if (ba->len) p[0].events |= POLLOUT;
        if (!ba->eof && !ba->len) p[1].events |= POLLIN;
        if (ab->len) p[1].events |= POLLOUT;
        if (!p[0].events) p[0].fd = -1;
        if (!p[1].events) p[1].fd = -1;
        if (poll(p, 2, 1000) < 0) {
            if (errno != EINTR) rc = -1;
            continue;
        }
        if ((p[0].revents & (POLLIN | POLLHUP | POLLERR)) && !ab->eof && !ab->len && relay_read(a, ab) != 0) rc = -1;
        if ((p[1].revents & (POLLIN | POLLHUP | POLLERR)) && !ba->eof && !ba->len && relay_read(b, ba) != 0) rc = -1;
        if (ab->len && (p[1].revents & (POLLOUT | POLLERR | POLLHUP)) && relay_write(b, ab) != 0) rc = -1;
        if (ba->len && (p[0].revents & (POLLOUT | POLLERR | POLLHUP)) && relay_write(a, ba) != 0) rc = -1;
    }
    free(ab);
    free(ba);
    return rc;
}

/* Listeners and helper threads */

static int unix_connect(const char *path) {
    struct sockaddr_un a;
    memset(&a, 0, sizeof a);
    a.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof a.sun_path) return -1;
    strcpy(a.sun_path, path);
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    if (connect(fd, (struct sockaddr *)&a, sizeof a) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int listen_on(unsigned port) {
#ifdef VINELINK_HOST_UNIX
    struct sockaddr_un a;
    memset(&a, 0, sizeof a);
    a.sun_family = AF_UNIX;
    if (!g_cfg.unix_prefix || snprintf(a.sun_path, sizeof a.sun_path, "%s.%u", g_cfg.unix_prefix, port) >= (int)sizeof a.sun_path) return -1;
    unlink(a.sun_path);
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
#else
    struct sockaddr_vm a;
    memset(&a, 0, sizeof a);
    a.svm_family = AF_VSOCK;
    a.svm_cid = VMADDR_CID_ANY;
    a.svm_port = port;
    const int fd = socket(AF_VSOCK, SOCK_STREAM | SOCK_CLOEXEC, 0);
#endif
    if (fd < 0) return -1;
    if (bind(fd, (struct sockaddr *)&a, sizeof a) != 0 || listen(fd, 4) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int listen_wait(unsigned port) {
#ifdef VINELINK_HOST_UNIX
    const int fd = listen_on(port);
    if (fd < 0) say("cannot listen on port %u", port);
    return fd;
#else
    int logged = 0;
    for (;;) {
        const int fd = listen_on(port);
        if (fd >= 0) return fd;
        if (!logged++) say("waiting for vsock on port %u (%s)", port, strerror(errno));
        if (g_stop) return -1;
        sleep(1);
    }
#endif
}

static int start_worker(void *(*fn)(void *), int fd) {
    pthread_t t;
    pthread_attr_t attr;
    if (__atomic_add_fetch(&g_live_threads, 1, __ATOMIC_SEQ_CST) > MAX_BRIDGES) goto fail;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    const int rc = pthread_create(&t, &attr, fn, (void *)(intptr_t)fd);
    pthread_attr_destroy(&attr);
    if (rc == 0) return 0;
fail:
    __atomic_sub_fetch(&g_live_threads, 1, __ATOMIC_SEQ_CST);
    return -1;
}

static void *bridge_worker(void *arg) {
    const int c = (int)(intptr_t)arg;
    int u = -1;
    for (int i = 0; i < 25 && u < 0 && !g_stop; i++) {
        u = unix_connect(g_cfg.agent_path);
        if (u < 0) usleep(200000);
    }
    if (u >= 0) {
        vl_relay(c, u);
        close(u);
    }
    close(c);
    __atomic_sub_fetch(&g_live_threads, 1, __ATOMIC_SEQ_CST);
    return NULL;
}

static int client_gone(int c) {
    char tmp[64];
    const ssize_t r = recv(c, tmp, sizeof tmp, MSG_DONTWAIT);
    return r == 0 || (r < 0 && !is_retry(errno));
}

static void *logcat_worker(void *arg) {
    const int c = (int)(intptr_t)arg;
    char *argv[] = {(char *)g_cfg.logcat, "-v", "threadtime", NULL};
    int gone = 0;
    while (!gone && !g_stop) {
        int rfd = -1;
        const pid_t pid = spawn_read(g_cfg.logcat, argv, &rfd);
        if (pid >= 0) {
            for (;;) {
                struct pollfd p[2] = {{rfd, POLLIN, 0}, {c, POLLIN, 0}};
                const int pr = poll(p, 2, 1000);
                if (g_stop || (pr < 0 && errno != EINTR)) {
                    gone = 1;
                    break;
                }
                if (pr <= 0) continue;
                if ((p[1].revents & (POLLIN | POLLHUP | POLLERR)) && client_gone(c)) {
                    gone = 1;
                    break;
                }
                if (p[0].revents & (POLLIN | POLLHUP)) {
                    uint8_t buf[4096];
                    const ssize_t n = read(rfd, buf, sizeof buf);
                    if (n <= 0) break;
                    if (send_all(c, buf, (size_t)n, SEND_STALL_MS) != 0) {
                        gone = 1;
                        break;
                    }
                }
            }
            close(rfd);
            reap(pid, 0);
        }
        for (int i = 0; i < 10 && !gone && !g_stop; i++) {
            struct pollfd p = {c, POLLIN, 0};
            if (poll(&p, 1, 100) > 0 && client_gone(c)) gone = 1;
        }
    }
    close(c);
    __atomic_sub_fetch(&g_live_threads, 1, __ATOMIC_SEQ_CST);
    return NULL;
}

struct acceptor {
    unsigned port;
    void *(*worker)(void *);
};

static void *acceptor_main(void *arg) {
    const struct acceptor *a = arg;
    const int lfd = listen_wait(a->port);
    while (lfd >= 0 && !g_stop) {
        struct pollfd pf = {lfd, POLLIN, 0};
        if (poll(&pf, 1, 500) <= 0) continue;
        const int c = accept4(lfd, NULL, NULL, SOCK_CLOEXEC);
        if (c >= 0 && start_worker(a->worker, c) != 0) close(c);
    }
    if (lfd >= 0) close(lfd);
    return NULL;
}

/* Command line */

static uint32_t parse_dpi(const char *text) {
    const char *k = strstr(text, "androidboot.vine.display=");
    unsigned w = 0, h = 0, dpi = 0;
    if (k && sscanf(k + strlen("androidboot.vine.display="), "%ux%u@%u", &w, &h, &dpi) == 3 && dpi >= 72 && dpi <= 1200) return dpi;
    return DEFAULT_DPI;
}

static void load_dpi(void) {
    char text[4096];
    FILE *f = fopen(g_cfg.cmdline, "r");
    if (!f) return;
    const size_t n = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[n] = 0;
    g_dpi = parse_dpi(text);
}

static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

static int selftest(void);

static int usage(void) {
    fputs("usage: vinelinkd [--selftest] [--fb PATH] [--source auto|fb|screencap] [--fps N] [--agent-sock PATH] [--screencap PATH]\n"
          "                [--logcat PATH] [--cmdline PATH] [--cap-interval MS] [--no-agent] [--no-logcat] [--unix-prefix PATH]\n",
          stderr);
    return 2;
}

static int parse_args(int argc, char **argv, int *run_selftest) {
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--selftest")) *run_selftest = 1;
        else if (!strcmp(a, "--no-agent")) g_cfg.no_agent = 1;
        else if (!strcmp(a, "--no-logcat")) g_cfg.no_logcat = 1;
        else if (!v) return -1;
        else if (!strcmp(a, "--fb")) g_cfg.fb_path = argv[++i];
        else if (!strcmp(a, "--source")) g_cfg.source = argv[++i];
        else if (!strcmp(a, "--agent-sock")) g_cfg.agent_path = argv[++i];
        else if (!strcmp(a, "--screencap")) g_cfg.screencap = argv[++i];
        else if (!strcmp(a, "--logcat")) g_cfg.logcat = argv[++i];
        else if (!strcmp(a, "--cmdline")) g_cfg.cmdline = argv[++i];
        else if (!strcmp(a, "--unix-prefix")) g_cfg.unix_prefix = argv[++i];
        else if (!strcmp(a, "--fps")) g_cfg.fps = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (!strcmp(a, "--cap-interval")) g_cfg.cap_interval_ms = (uint32_t)strtoul(argv[++i], NULL, 10);
        else return -1;
    }
    if (g_cfg.fps > MAX_FPS) g_cfg.fps = MAX_FPS;
    if (strcmp(g_cfg.source, "auto") && strcmp(g_cfg.source, "fb") && strcmp(g_cfg.source, "screencap")) return -1;
    return 0;
}

#ifndef VINELINKD_NO_MAIN
int main(int argc, char **argv) {
    int run_selftest = 0;
    if (parse_args(argc, argv, &run_selftest) != 0) return usage();
    if (run_selftest) return selftest();
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
    load_dpi();
    struct acceptor agent = {VL_PORT_AGENT, bridge_worker}, logcat = {VL_PORT_LOGCAT, logcat_worker};
    pthread_t ta, tl;
    const int has_agent = !g_cfg.no_agent && pthread_create(&ta, NULL, acceptor_main, &agent) == 0;
    const int has_logcat = !g_cfg.no_logcat && pthread_create(&tl, NULL, acceptor_main, &logcat) == 0;
    const int lfd = listen_wait(VL_PORT_FRAMES);
    int rc = lfd >= 0 ? 0 : 1;
    while (lfd >= 0 && !g_stop) {
        struct pollfd pf = {lfd, POLLIN, 0};
        if (poll(&pf, 1, 500) <= 0) continue;
        int c = accept4(lfd, NULL, NULL, SOCK_CLOEXEC);
        while (c >= 0) c = run_session(c, lfd);
    }
    g_stop = 1;
    if (lfd >= 0) close(lfd);
    if (has_agent) pthread_join(ta, NULL);
    if (has_logcat) pthread_join(tl, NULL);
    return rc;
}
#endif

/* Selftest */

static int self_failures, self_checks;
#define CK(c) \
    do { \
        self_checks++; \
        if (!(c)) { \
            self_failures++; \
            fprintf(stderr, "selftest: failed %s (line %d)\n", #c, __LINE__); \
        } \
    } while (0)

static void self_apply(uint8_t *screen, uint32_t w, uint32_t h, uint32_t bpp, const uint8_t *msg, size_t len) {
    struct vl_header hd = {0};
    struct vl_frame f = {0};
    CK(len >= VL_HEADER_SIZE && vl_header_read(msg, &hd) == 0 && hd.type == VL_FRAME && hd.length == len - VL_HEADER_SIZE);
    CK(vl_frame_read(msg + VL_HEADER_SIZE, hd.length, &f) == 0);
    size_t off = VL_HEADER_SIZE + VL_FRAME_SIZE;
    for (uint32_t i = 0; i < f.tile_count; i++) {
        struct vl_tile t = {0};
        CK(vl_tile_read(msg + off, len - off, &t) == 0);
        off += VL_TILE_HEADER_SIZE;
        const int valid = vl_tile_valid(&t, w, h, bpp == 2 ? VL_FMT_RGB_565 : VL_FMT_RGBA_8888, len - off);
        CK(valid);
        if (!valid) break;
        const size_t raw = (size_t)t.w * t.h * bpp;
        uint8_t *tmp = malloc(raw);
        if (t.codec == VL_CODEC_LZ4) {
            CK(vl_lz4_decompress(msg + off, t.data_len, tmp, raw) == (int)raw);
        } else {
            memcpy(tmp, msg + off, raw);
        }
        for (uint32_t r = 0; r < t.h; r++) memcpy(screen + ((size_t)(t.y + r) * w + t.x) * bpp, tmp + (size_t)r * t.w * bpp, (size_t)t.w * bpp);
        free(tmp);
        off += t.data_len;
    }
    CK(off == len);
}

static int selftest(void) {
    enum { W = 150, H = 130, BPP = 4 };
    const size_t size = (size_t)W * H * BPP;
    uint8_t *prev = malloc(size), *cur = malloc(size), *shadow = malloc(size), *dirty = malloc(vd_cells(W) * vd_cells(H));
    struct vd_rect rects[VD_MAX_RECTS];
    struct enc e;
    CK(enc_init(&e) == 0);
    for (size_t i = 0; i < size; i++) prev[i] = (uint8_t)((i / 64) * 5);
    memcpy(cur, prev, size);
    memcpy(shadow, prev, size);
    CK(vd_plan(cur, prev, W, H, BPP, dirty, rects, VD_MAX_RECTS) == 0);
    cur[((size_t)5 * W + 3) * BPP] ^= 0xff;
    cur[((size_t)129 * W + 149) * BPP + 3] ^= 0x55;
    const uint32_t n = vd_plan(cur, prev, W, H, BPP, dirty, rects, VD_MAX_RECTS);
    CK(n == 2 && rects[0].x == 0 && rects[0].y == 0 && rects[0].w == 64 && rects[0].h == 64);
    CK(rects[1].x == 128 && rects[1].y == 128 && rects[1].w == 22 && rects[1].h == 2);
    for (int pass = 0; pass < 2; pass++) {
        enc_begin(&e);
        for (uint32_t i = 0; i < n; i++) CK(enc_add(&e, cur, W, BPP, rects[i].x, rects[i].y, rects[i].w, rects[i].h, pass) == 0);
        enc_finish(&e, 1, 0, 0);
        memcpy(shadow, prev, size);
        self_apply(shadow, W, H, BPP, e.buf, e.len);
        CK(memcmp(shadow, cur, size) == 0);
    }
    struct pacer p;
    memset(&p, 0, sizeof p);
    CK(pacer_send(&p, 0) == 1 && pacer_send(&p, 0) == 2 && !pacer_can_send(&p) && pacer_send(&p, 0) == 0);
    CK(!pacer_ack(&p, 9) && pacer_ack(&p, 1) && pacer_can_send(&p) && pacer_send(&p, 0) == 3);
    CK(parse_dpi("quiet androidboot.vine.display=1080x2400@440 x") == 440 && parse_dpi("quiet") == DEFAULT_DPI);
    enc_free(&e);
    free(prev);
    free(cur);
    free(shadow);
    free(dirty);
    printf("vinelinkd selftest: %d checks, %d failed\n", self_checks, self_failures);
    return self_failures ? 1 : 0;
}
