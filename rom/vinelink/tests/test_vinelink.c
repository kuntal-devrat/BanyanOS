/* Unit tests for vinelinkd, built with the daemon source included so static functions are reachable. */

#define VINELINKD_NO_MAIN
#ifndef VINELINK_HOST_UNIX
#define VINELINK_HOST_UNIX
#endif
#include "../vinelinkd.c"

static uint32_t rng = 12345u;
static uint32_t rnd(void) {
    rng = rng * 1664525u + 1013904223u;
    return rng >> 8;
}

static const char *tmp_dir(void) {
    const char *d = getenv("VL_TEST_TMP");
    return d ? d : ".";
}

static void tmp_path(char *out, size_t cap, const char *name) { snprintf(out, cap, "%s/%s", tmp_dir(), name); }

static void put_file(const char *path, const void *data, size_t n, int mode) {
    FILE *f = fopen(path, "wb");
    CK(f != NULL);
    if (!f) return;
    CK(fwrite(data, 1, n, f) == n);
    fclose(f);
    chmod(path, (mode_t)mode);
}

/* Damage detection */

static void flip(uint8_t *px, uint32_t w, uint32_t bpp, uint32_t x, uint32_t y, uint32_t byte) { px[((size_t)y * w + x) * bpp + byte] ^= 0x80; }

static void test_damage(void) {
    enum { W = 200, H = 130 };
    uint8_t dirty[64];
    struct vd_rect rects[VD_MAX_RECTS];
    for (uint32_t bpp = 2; bpp <= 4; bpp += 2) {
        const size_t size = (size_t)W * H * bpp;
        uint8_t *prev = calloc(1, size), *cur = calloc(1, size);
        CK(vd_detect(cur, prev, W, H, bpp, dirty) == 0);
        CK(vd_plan(cur, prev, W, H, bpp, dirty, rects, VD_MAX_RECTS) == 0);
        const uint32_t edge_x[] = {0, 63, 64, 127, 128, W - 1}, edge_y[] = {0, 63, 64, 127, 128, H - 1};
        for (int i = 0; i < 6; i++) {
            for (int j = 0; j < 6; j++) {
                memcpy(cur, prev, size);
                flip(cur, W, bpp, edge_x[i], edge_y[j], bpp - 1);
                CK(vd_detect(cur, prev, W, H, bpp, dirty) == 1);
                const uint32_t cx = edge_x[i] / VD_TILE, cy = edge_y[j] / VD_TILE;
                CK(dirty[cy * vd_cells(W) + cx] == 1);
                CK(vd_plan(cur, prev, W, H, bpp, dirty, rects, VD_MAX_RECTS) == 1);
                CK(rects[0].x == cx * 64 && rects[0].y == cy * 64 && rects[0].w == vd_min(64, W - cx * 64) && rects[0].h == vd_min(64, H - cy * 64));
            }
        }
        for (int i = 0; i < 300; i++) {
            const uint32_t x = rnd() % W, y = rnd() % H;
            memcpy(cur, prev, size);
            flip(cur, W, bpp, x, y, rnd() % bpp);
            CK(vd_detect(cur, prev, W, H, bpp, dirty) == 1 && dirty[(y / 64) * vd_cells(W) + x / 64] == 1);
        }
        memcpy(cur, prev, size);
        for (uint32_t c = 0; c < 9; c++) flip(cur, W, bpp, (c % 4) * 64, (c / 4) * 64, 0);
        const uint32_t n = vd_plan(cur, prev, W, H, bpp, dirty, rects, VD_MAX_RECTS);
        CK(n == 1 && rects[0].x == 0 && rects[0].y == 0 && rects[0].w == W && rects[0].h == H);
        memcpy(cur, prev, size);
        for (uint32_t c = 0; c < 8; c++) flip(cur, W, bpp, (c % 4) * 64, (c / 4) * 64, 0);
        CK(vd_plan(cur, prev, W, H, bpp, dirty, rects, VD_MAX_RECTS) == 1 && rects[0].w == W && rects[0].h == 128);
        CK(vd_plan(cur, prev, W, H, bpp, dirty, rects, 0) == 0);
        free(prev);
        free(cur);
    }
}

/* Rectangle merging */

static uint32_t merge_art(const char *const *art, uint32_t rows, uint32_t cols, uint32_t w, uint32_t h, struct vd_rect *out) {
    uint8_t dirty[512];
    for (uint32_t y = 0; y < rows; y++)
        for (uint32_t x = 0; x < cols; x++) dirty[y * cols + x] = art[y][x] == 'X';
    return vd_merge(dirty, w, h, out, VD_MAX_RECTS);
}

static int rect_is(const struct vd_rect *r, uint32_t x, uint32_t y, uint32_t w, uint32_t h) { return r->x == x && r->y == y && r->w == w && r->h == h; }

static void test_merge(void) {
    struct vd_rect r[VD_MAX_RECTS];
    const char *one[] = {".....", ".....", "..X..", ".....", "....."};
    CK(merge_art(one, 5, 5, 320, 320, r) == 1 && rect_is(&r[0], 128, 128, 64, 64));
    const char *run[] = {".XXX.", ".....", ".....", ".....", "....."};
    CK(merge_art(run, 5, 5, 320, 320, r) == 1 && rect_is(&r[0], 64, 0, 192, 64));
    const char *block[] = {".....", ".XX..", ".XX..", ".....", "....."};
    CK(merge_art(block, 5, 5, 320, 320, r) == 1 && rect_is(&r[0], 64, 64, 128, 128));
    const char *gap[] = {".XX..", ".....", ".XX..", ".....", "....."};
    CK(merge_art(gap, 5, 5, 320, 320, r) == 2 && rect_is(&r[0], 64, 0, 128, 64) && rect_is(&r[1], 64, 128, 128, 64));
    const char *stairs[] = {"X....", "XX...", ".XX..", ".....", "....."};
    CK(merge_art(stairs, 5, 5, 320, 320, r) == 3 && rect_is(&r[0], 0, 0, 64, 64) && rect_is(&r[1], 0, 64, 128, 64) && rect_is(&r[2], 64, 128, 128, 64));
    const char *two[] = {"X.X..", "X.X..", "X....", ".....", "....."};
    CK(merge_art(two, 5, 5, 320, 320, r) == 2 && rect_is(&r[0], 0, 0, 64, 192) && rect_is(&r[1], 128, 0, 64, 128));
    const char *edge[] = {"XX", "XX"};
    CK(merge_art(edge, 2, 2, 100, 70, r) == 1 && rect_is(&r[0], 0, 0, 100, 70));
    const char *tail[] = {".X", ".."};
    CK(merge_art(tail, 2, 2, 100, 70, r) == 1 && rect_is(&r[0], 64, 0, 36, 64));
    uint8_t wide[129] = {0};
    CK(vd_merge(wide, 64 * 129, 64, r, VD_MAX_RECTS) == 0);
    uint8_t checker[200] = {0};
    for (uint32_t x = 0; x < 100; x += 2) checker[x] = 1;
    CK(vd_merge(checker, 6400, 128, r, VD_MAX_RECTS) == 1 && r[0].x == 0 && r[0].y == 0 && r[0].w == 99 * 64 && r[0].h == 64);
    struct vd_rect many[100];
    CK(vd_merge(checker, 6400, 128, many, 100) == 50);
    for (int iter = 0; iter < 500; iter++) {
        uint8_t dirty[80], cover[80];
        const uint32_t density = rnd() % 100;
        for (int i = 0; i < 80; i++) dirty[i] = (rnd() % 100) < density;
        memset(cover, 0, sizeof cover);
        const uint32_t n = vd_merge(dirty, 640, 512, r, VD_MAX_RECTS);
        CK(n <= VD_MAX_RECTS);
        for (uint32_t i = 0; i < n; i++) {
            for (uint32_t y = r[i].y / 64; y < (r[i].y + r[i].h) / 64; y++)
                for (uint32_t x = r[i].x / 64; x < (r[i].x + r[i].w) / 64; x++) cover[y * 10 + x]++;
        }
        int ok = 1;
        for (int i = 0; i < 80; i++) ok &= dirty[i] ? cover[i] == 1 : cover[i] == 0;
        CK(ok);
    }
}

/* LZ4 through the real codec */

static void fill_pattern(uint8_t *p, size_t n, int kind) {
    for (size_t i = 0; i < n; i++) {
        switch (kind) {
            case 0: p[i] = 0; break;
            case 1: p[i] = (uint8_t)rnd(); break;
            case 2: p[i] = (uint8_t)"the quick brown fox jumps over the lazy dog "[i % 44]; break;
            case 3: p[i] = (uint8_t)(((i / 4) % 16) * 8 + (i % 4) * 50); break;
            default: p[i] = (rnd() % 97) == 0 ? (uint8_t)rnd() : 0x20; break;
        }
    }
}

static void test_lz4(void) {
    uint32_t *table = malloc(VL_LZ4_HASH_ENTRIES * sizeof *table);
    const size_t sizes[] = {1, 2, 3, 4, 5, 11, 12, 13, 14, 15, 16, 17, 31, 32, 33, 255, 256, 257, 300, 4096, 65535, 65536, 65537, 200003};
    for (size_t si = 0; si < sizeof sizes / sizeof sizes[0]; si++) {
        const size_t n = sizes[si];
        uint8_t *src = malloc(n), *dec = malloc(n + 8);
        const size_t cap = vl_lz4_bound(n);
        uint8_t *enc = malloc(cap);
        for (int kind = 0; kind < 5; kind++) {
            fill_pattern(src, n, kind);
            const size_t cn = vl_lz4_compress(src, n, enc, cap, table);
            CK(cn > 0 && cn <= cap);
            CK(vl_lz4_decompress(enc, cn, dec, n) == (int)n && memcmp(dec, src, n) == 0);
            CK(vl_lz4_decompress(enc, cn, dec, n - 1) < 0);
            if (kind == 0 && n >= 4096) CK(cn < n / 50);
            uint8_t tiny[4];
            if (n > 40 && cn > 8) CK(vl_lz4_compress(src, n, tiny, sizeof tiny, table) == 0);
            if (cn > 2) {
                for (size_t cut = 0; cut < cn; cut += 1 + cn / 64) {
                    const int r = vl_lz4_decompress(enc, cut, dec, n);
                    CK(r != (int)n);
                }
            }
            if (n <= 4096) {
                for (int i = 0; i < 40; i++) {
                    uint8_t *bad = malloc(cn);
                    memcpy(bad, enc, cn);
                    bad[rnd() % cn] ^= (uint8_t)(1u << (rnd() % 8));
                    const int r = vl_lz4_decompress(bad, cn, dec, n);
                    CK(r >= -1 && r <= (int)n);
                    free(bad);
                }
            }
        }
        free(src);
        free(dec);
        free(enc);
    }
    uint8_t junk[96], out[256];
    for (int i = 0; i < 3000; i++) {
        const size_t len = rnd() % sizeof junk;
        for (size_t k = 0; k < len; k++) junk[k] = (uint8_t)rnd();
        const int r = vl_lz4_decompress(junk, len, out, sizeof out);
        CK(r >= -1 && r <= (int)sizeof out);
    }
    const uint8_t zero_offset[] = {0x14, 'a', 0x00, 0x00, 0x00};
    CK(vl_lz4_decompress(zero_offset, sizeof zero_offset, out, sizeof out) < 0);
    free(table);
}

/* VineLink framing */

static void test_proto(void) {
    uint8_t b[64];
    struct vl_header h;
    vl_header_write(b, VL_ACK, 0, 4, 77);
    CK(vl_header_read(b, &h) == 0 && h.type == VL_ACK && h.length == 4 && h.seq == 77 && h.magic == VL_MAGIC);
    CK(b[0] == 0x56 && b[1] == 0x4c && b[2] == VL_ACK);
    b[0] ^= 1;
    CK(vl_header_read(b, &h) < 0);
    vl_header_write(b, VL_FRAME, 0, VL_MAX_PAYLOAD + 1, 0);
    CK(vl_header_read(b, &h) < 0);
    struct vl_hello hello = {VL_VERSION, 3, 8192, 4000}, hello2;
    vl_hello_write(b, &hello);
    CK(vl_hello_read(b, VL_HELLO_SIZE, &hello2) == 0 && hello2.features == 3 && hello2.max_height == 4000 && vl_hello_read(b, 8, &hello2) < 0);
    struct vl_display d = {1080, 2400, VL_FMT_BGRA_8888, 440, 60}, d2;
    vl_display_write(b, &d);
    CK(vl_display_read(b, VL_DISPLAY_SIZE, &d2) == 0 && d2.width == 1080 && d2.dpi == 440 && d2.fps_hint == 60 && d2.format == VL_FMT_BGRA_8888);
    struct vl_tile t = {10, 20, 30, 40, VL_CODEC_LZ4, 99}, t2;
    vl_tile_write(b, &t);
    CK(vl_tile_read(b, VL_TILE_HEADER_SIZE, &t2) == 0 && t2.x == 10 && t2.y == 20 && t2.w == 30 && t2.h == 40 && t2.data_len == 99);
    CK(vl_tile_valid(&t2, 100, 100, VL_FMT_RGBA_8888, 99) && !vl_tile_valid(&t2, 39, 100, VL_FMT_RGBA_8888, 99));
    CK(!vl_tile_valid(&t2, 100, 100, VL_FMT_RGBA_8888, 98));
}

static void rx_feed(struct rx *r, const uint8_t *p, size_t n) {
    memcpy(r->buf + r->have, p, n);
    r->have += n;
}

static void test_rx(void) {
    struct rx r;
    struct vl_header h;
    const uint8_t *pl;
    uint8_t ping[VL_HEADER_SIZE + 8], ack[VL_HEADER_SIZE + 4], big[VL_HEADER_SIZE];
    vl_header_write(ping, VL_PING, 0, 8, 1);
    vl_put64(ping + VL_HEADER_SIZE, 0x1122334455667788ull);
    vl_header_write(ack, VL_ACK, 0, 4, 2);
    vl_put32(ack + VL_HEADER_SIZE, 41);
    memset(&r, 0, sizeof r);
    int pings = 0, acks = 0;
    for (size_t i = 0; i < sizeof ping + sizeof ack; i++) {
        rx_feed(&r, i < sizeof ping ? ping + i : ack + (i - sizeof ping), 1);
        int rc;
        while ((rc = rx_next(&r, &h, &pl)) == 1) {
            if (h.type == VL_PING) pings += vl_get64(pl) == 0x1122334455667788ull;
            if (h.type == VL_ACK) acks += vl_get32(pl) == 41;
        }
        CK(rc == 0);
    }
    CK(pings == 1 && acks == 1);
    memset(&r, 0, sizeof r);
    vl_header_write(big, VL_LOG, 0, 100000, 3);
    rx_feed(&r, big, sizeof big);
    CK(rx_next(&r, &h, &pl) == 0 && r.skip == 100000);
    size_t left = 100000;
    uint8_t zeros[200] = {0};
    while (left) {
        const size_t n = left < sizeof zeros ? left : sizeof zeros;
        rx_feed(&r, zeros, n);
        CK(rx_next(&r, &h, &pl) == 0);
        left -= n;
    }
    CK(r.skip == 0 && r.have == 0);
    rx_feed(&r, ack, sizeof ack);
    CK(rx_next(&r, &h, &pl) == 1 && h.type == VL_ACK && vl_get32(pl) == 41);
    memset(&r, 0, sizeof r);
    memset(big, 0, sizeof big);
    rx_feed(&r, big, sizeof big);
    CK(rx_next(&r, &h, &pl) < 0);
}

static void gradient(uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; i++) p[i] = (uint8_t)(((i / 4) % 16) * 8 + (i % 4) * 50);
}

static void test_encoder(void) {
    enum { W = 300, H = 200, BPP = 4 };
    const size_t size = (size_t)W * H * BPP;
    uint8_t *screen = malloc(size), *client = calloc(1, size), *noise = malloc((size_t)1100 * 300 * 4);
    struct enc e;
    struct vl_header h;
    struct vl_frame f;
    struct vl_tile t;
    gradient(screen, size);
    for (size_t i = 0; i < (size_t)1100 * 300 * 4; i++) noise[i] = (uint8_t)rnd();
    CK(enc_init(&e) == 0);
    enc_begin(&e);
    CK(enc_add(&e, screen, W, BPP, 20, 30, 100, 50, 1) == 0 && enc_add(&e, screen, W, BPP, 0, 0, W, 10, 0) == 0);
    enc_finish(&e, 9, VL_FRAME_KEYFRAME, 5);
    CK(vl_header_read(e.buf, &h) == 0 && h.type == VL_FRAME && h.seq == 5 && h.length == e.len - VL_HEADER_SIZE);
    CK(vl_frame_read(e.buf + VL_HEADER_SIZE, h.length, &f) == 0 && f.frame_id == 9 && f.tile_count == 2 && f.flags == VL_FRAME_KEYFRAME);
    CK(vl_tile_read(e.buf + VL_HEADER_SIZE + VL_FRAME_SIZE, 16, &t) == 0 && t.codec == VL_CODEC_LZ4 && t.data_len < 100u * 50 * BPP);
    self_apply(client, W, H, BPP, e.buf, e.len);
    int same = 1;
    for (uint32_t y = 30; y < 80; y++) same &= memcmp(client + ((size_t)y * W + 20) * BPP, screen + ((size_t)y * W + 20) * BPP, 100 * BPP) == 0;
    for (uint32_t y = 0; y < 10; y++) same &= memcmp(client + (size_t)y * W * BPP, screen + (size_t)y * W * BPP, W * BPP) == 0;
    CK(same);
    for (size_t i = 0; i < size; i++) screen[i] = (uint8_t)rnd();
    enc_begin(&e);
    CK(enc_add(&e, screen, W, BPP, 0, 0, 64, 64, 1) == 0);
    CK(vl_tile_read(e.buf + VL_HEADER_SIZE + VL_FRAME_SIZE, 16, &t) == 0 && t.codec == VL_CODEC_RAW && t.data_len == 64 * 64 * 4);
    enc_begin(&e);
    CK(enc_add(&e, noise, 1100, BPP, 0, 0, 1024, 257, 1) == -1 && e.tiles == 0);
    int n = 0;
    while (n < 100 && enc_add(&e, noise, 1100, BPP, 0, 0, 400, 300, 0) == 0) n++;
    CK(n > 3 && n < 100 && e.tiles == (uint32_t)n);
    enc_finish(&e, 1, 0, 0);
    CK(vl_header_read(e.buf, &h) == 0 && vl_frame_read(e.buf + VL_HEADER_SIZE, h.length, &f) == 0 && f.tile_count == (uint32_t)n);
    CK(band_rows(1080, 4) == 242 && band_rows(8192, 2) == 64 && band_rows(300000, 4) == 1);
    enc_free(&e);
    free(screen);
    free(client);
    free(noise);
}

/* Pacing */

static void test_pacer(void) {
    struct pacer p;
    memset(&p, 0, sizeof p);
    unsigned issued = 0;
    for (int i = 0; i < 100; i++) issued += pacer_send(&p, i) != 0;
    CK(issued == MAX_INFLIGHT && p.n == MAX_INFLIGHT && !pacer_can_send(&p));
    CK(!pacer_ack(&p, 999) && pacer_ack(&p, 2) && pacer_can_send(&p) && p.ids[0] == 1);
    CK(pacer_send(&p, 5) == 3 && !pacer_can_send(&p) && pacer_ack(&p, 1) && pacer_ack(&p, 3) && p.n == 0 && !pacer_ack(&p, 3));
    p.next_id = 0xffffffffu;
    CK(pacer_send(&p, 0) == 1);
}

/* Session level with a socketpair standing in for the phone */

static int recv_msg(int fd, uint8_t *buf, size_t cap, struct vl_header *h) {
    size_t got = 0;
    while (got < VL_HEADER_SIZE) {
        const ssize_t r = recv(fd, buf + got, VL_HEADER_SIZE - got, MSG_DONTWAIT);
        if (r <= 0) return 0;
        got += (size_t)r;
    }
    if (vl_header_read(buf, h) < 0 || h->length > cap - VL_HEADER_SIZE) return 0;
    while (got < VL_HEADER_SIZE + h->length) {
        const ssize_t r = recv(fd, buf + got, VL_HEADER_SIZE + h->length - got, MSG_DONTWAIT);
        if (r <= 0) return 0;
        got += (size_t)r;
    }
    return 1;
}

static void fb_write(const char *path, uint32_t w, uint32_t h, uint32_t fmt, const uint8_t *px, uint32_t seq, uint32_t pad) {
    const uint32_t bpp = vl_bytes_per_pixel(fmt), row = w * bpp, stride = row + pad;
    const size_t cap = (size_t)stride * h;
    uint8_t *file = calloc(1, VINEFB_HEADER_SIZE + cap);
    const struct fbhdr hd = {VINEFB_MAGIC, VINEFB_VERSION, w, h, stride, fmt, VINEFB_HEADER_SIZE, (uint32_t)cap, seq, seq / 2, {0}};
    memcpy(file, &hd, sizeof hd);
    for (uint32_t y = 0; y < h; y++) {
        memset(file + VINEFB_HEADER_SIZE + (size_t)y * stride, 0xee, stride);
        memcpy(file + VINEFB_HEADER_SIZE + (size_t)y * stride, px + (size_t)y * row, row);
    }
    put_file(path, file, VINEFB_HEADER_SIZE + cap, 0644);
    free(file);
}

struct drain {
    int fd;
    uint8_t *screen;
    uint32_t w, h, bpp;
    unsigned frames, keyframes, tiles;
    size_t max_msg;
};

static void *drain_main(void *arg) {
    struct drain *d = arg;
    uint8_t *buf = malloc(VL_HEADER_SIZE + FRAME_CAP + 64);
    for (;;) {
        size_t got = 0;
        struct vl_header h;
        while (got < VL_HEADER_SIZE) {
            const ssize_t r = read(d->fd, buf + got, VL_HEADER_SIZE - got);
            if (r <= 0) goto out;
            got += (size_t)r;
        }
        if (vl_header_read(buf, &h) < 0) goto out;
        while (got < VL_HEADER_SIZE + h.length) {
            const ssize_t r = read(d->fd, buf + got, VL_HEADER_SIZE + h.length - got);
            if (r <= 0) goto out;
            got += (size_t)r;
        }
        if (h.type != VL_FRAME) continue;
        struct vl_frame f;
        vl_frame_read(buf + VL_HEADER_SIZE, h.length, &f);
        d->frames++;
        d->keyframes += (f.flags & VL_FRAME_KEYFRAME) != 0;
        d->tiles += f.tile_count;
        if (got > d->max_msg) d->max_msg = got;
        self_apply(d->screen, d->w, d->h, d->bpp, buf, got);
    }
out:
    free(buf);
    return NULL;
}

static struct session *new_session(int fd, uint32_t features) {
    struct session *s = calloc(1, sizeof *s);
    s->fd = fd;
    s->fps = 30;
    s->features = features;
    s->peer_w = s->peer_h = VL_MAX_DIMENSION;
    s->keyframe_req = 1;
    src_init(&s->src);
    CK(enc_init(&s->enc) == 0);
    return s;
}

static void free_session(struct session *s) {
    fb_close(&s->src);
    enc_free(&s->enc);
    free(s->cur.p);
    free(s->prev.p);
    free(s->dirty);
    free(s);
}

static void test_session(void) {
    enum { W = 130, H = 70, BPP = 4 };
    char fbp[512];
    int sv[2];
    uint8_t buf[VL_HEADER_SIZE + 65536];
    struct vl_header h;
    tmp_path(fbp, sizeof fbp, "unit.vinefb");
    g_cfg.source = "fb";
    g_cfg.fb_path = fbp;
    uint8_t *px = malloc((size_t)W * H * BPP), *client = calloc(1, (size_t)W * H * BPP);
    gradient(px, (size_t)W * H * BPP);
    fb_write(fbp, W, H, VL_FMT_RGBA_8888, px, 2, 16);
    CK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    struct session *s = new_session(sv[0], VL_FEATURE_LZ4 | VL_FEATURE_DAMAGE);
    uint32_t seq = 0;
    CK(s_capture(s, 1000) == 0);
    CK(recv_msg(sv[1], buf, sizeof buf, &h) && h.type == VL_LOG && h.seq == seq++);
    struct vl_display d;
    CK(recv_msg(sv[1], buf, sizeof buf, &h) && h.type == VL_DISPLAY && h.seq == seq++ && vl_display_read(buf + VL_HEADER_SIZE, h.length, &d) == 0);
    CK(d.width == W && d.height == H && d.format == VL_FMT_RGBA_8888 && d.dpi == g_dpi && d.fps_hint == 30);
    CK(s->nrects == 1 && s->work_keyframe && s_emit(s, 1000) == 0);
    struct vl_frame f;
    CK(recv_msg(sv[1], buf, sizeof buf, &h) && h.type == VL_FRAME && h.seq == seq++ && vl_frame_read(buf + VL_HEADER_SIZE, h.length, &f) == 0);
    CK((f.flags & VL_FRAME_KEYFRAME) && f.frame_id == 1);
    self_apply(client, W, H, BPP, buf, VL_HEADER_SIZE + h.length);
    CK(memcmp(client, px, (size_t)W * H * BPP) == 0 && s->pacer.n == 1);
    CK(s_capture(s, 2000) == 0 && s->nrects == 0);
    CK(pacer_ack(&s->pacer, 1));
    px[((size_t)66 * W + 70) * BPP] ^= 0xff;
    fb_write(fbp, W, H, VL_FMT_RGBA_8888, px, 4, 16);
    CK(s_capture(s, 3000) == 0 && s->nrects == 1 && !s->work_keyframe && s_emit(s, 3000) == 0);
    CK(recv_msg(sv[1], buf, sizeof buf, &h) && h.type == VL_FRAME && h.seq == seq++ && vl_frame_read(buf + VL_HEADER_SIZE, h.length, &f) == 0);
    struct vl_tile t;
    vl_tile_read(buf + VL_HEADER_SIZE + VL_FRAME_SIZE, 16, &t);
    CK(!(f.flags & VL_FRAME_KEYFRAME) && f.tile_count == 1 && t.x == 64 && t.y == 64 && t.w == 64 && t.h == 6 && f.frame_id == 2);
    self_apply(client, W, H, BPP, buf, VL_HEADER_SIZE + h.length);
    CK(memcmp(client, px, (size_t)W * H * BPP) == 0);
    CK(pacer_ack(&s->pacer, 2));
    s->features = VL_FEATURE_LZ4;
    px[10] ^= 0xff;
    fb_write(fbp, W, H, VL_FMT_RGBA_8888, px, 6, 0);
    CK(s_capture(s, 4000) == 0 && s->nrects == 1 && s->work_keyframe && s_emit(s, 4000) == 0);
    CK(recv_msg(sv[1], buf, sizeof buf, &h) && h.type == VL_FRAME && vl_frame_read(buf + VL_HEADER_SIZE, h.length, &f) == 0 && (f.flags & VL_FRAME_KEYFRAME));
    s->features = VL_FEATURE_DAMAGE;
    s->pacer.n = 0;
    px[20] ^= 0xff;
    fb_write(fbp, W, H, VL_FMT_RGBA_8888, px, 8, 0);
    CK(s_capture(s, 5000) == 0 && s_emit(s, 5000) == 0);
    CK(recv_msg(sv[1], buf, sizeof buf, &h) && h.type == VL_FRAME);
    vl_tile_read(buf + VL_HEADER_SIZE + VL_FRAME_SIZE, 16, &t);
    CK(t.codec == VL_CODEC_RAW);
    s->features = VL_FEATURE_LZ4 | VL_FEATURE_DAMAGE;
    s->pacer.n = 0;
    uint8_t *px2 = malloc((size_t)100 * 50 * 2);
    for (size_t i = 0; i < (size_t)100 * 50 * 2; i++) px2[i] = (uint8_t)(i * 7);
    fb_write(fbp, 100, 50, VL_FMT_RGB_565, px2, 10, 0);
    CK(s_capture(s, 6000) == 0);
    CK(recv_msg(sv[1], buf, sizeof buf, &h) && h.type == VL_DISPLAY && vl_display_read(buf + VL_HEADER_SIZE, h.length, &d) == 0);
    CK(d.width == 100 && d.height == 50 && d.format == VL_FMT_RGB_565 && s->work_keyframe && s_emit(s, 6000) == 0);
    CK(recv_msg(sv[1], buf, sizeof buf, &h) && h.type == VL_FRAME);
    uint8_t *client2 = calloc(1, (size_t)100 * 50 * 2);
    self_apply(client2, 100, 50, 2, buf, VL_HEADER_SIZE + h.length);
    CK(memcmp(client2, px2, (size_t)100 * 50 * 2) == 0);
    s->peer_w = 90;
    fb_write(fbp, 130, 70, VL_FMT_RGBA_8888, px, 12, 0);
    CK(s_capture(s, 7000) == -1);
    free_session(s);
    close(sv[0]);
    close(sv[1]);
    free(px);
    free(px2);
    free(client);
    free(client2);
}

static void test_big_frame(void) {
    enum { W = 1500, H = 1000, BPP = 4 };
    char fbp[512];
    int sv[2];
    tmp_path(fbp, sizeof fbp, "unit_big.vinefb");
    g_cfg.source = "fb";
    g_cfg.fb_path = fbp;
    const size_t size = (size_t)W * H * BPP;
    uint8_t *px = malloc(size);
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 0) memset(px, 0x40, size);
        else for (size_t i = 0; i < size; i++) px[i] = (uint8_t)rnd();
        fb_write(fbp, W, H, VL_FMT_RGBA_8888, px, 2, 0);
        CK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
        struct drain dr = {sv[1], calloc(1, size), W, H, BPP, 0, 0, 0, 0};
        pthread_t th;
        CK(pthread_create(&th, NULL, drain_main, &dr) == 0);
        struct session *s = new_session(sv[0], VL_FEATURE_LZ4 | VL_FEATURE_DAMAGE);
        CK(s_capture(s, 1000) == 0 && s->nrects == 1);
        unsigned msgs = 0;
        while (s->rect_i < s->nrects && msgs < 50) {
            s->pacer.n = 0;
            CK(s_emit(s, 1000) == 0);
            msgs++;
        }
        shutdown(sv[0], SHUT_WR);
        pthread_join(th, NULL);
        CK(dr.frames == msgs && dr.keyframes == msgs && dr.max_msg <= VL_HEADER_SIZE + FRAME_CAP);
        CK(pass == 0 ? (msgs == 1 && dr.tiles == 6) : (msgs >= 2 && dr.tiles == 6));
        CK(memcmp(dr.screen, px, size) == 0);
        free(dr.screen);
        free_session(s);
        close(sv[0]);
        close(sv[1]);
    }
    free(px);
}

/* Screen sources */

static void test_sources(void) {
    char fbp[512], capp[512], rawp[512], shp[512];
    tmp_path(fbp, sizeof fbp, "unit_src.vinefb");
    tmp_path(capp, sizeof capp, "unit_cap.raw");
    tmp_path(shp, sizeof shp, "unit_cap.sh");
    tmp_path(rawp, sizeof rawp, "unit_none");
    uint8_t px[40 * 30 * 4];
    gradient(px, sizeof px);
    struct fbhdr hd = {VINEFB_MAGIC, VINEFB_VERSION, 40, 30, 160, 0, VINEFB_HEADER_SIZE, 4800, 2, 1, {0}};
    const size_t map_len = VINEFB_HEADER_SIZE + 4800;
    CK(fb_header_ok(&hd, map_len));
    struct fbhdr bad;
    bad = hd; bad.magic ^= 1; CK(!fb_header_ok(&bad, map_len));
    bad = hd; bad.version = 2; CK(!fb_header_ok(&bad, map_len));
    bad = hd; bad.data_offset = 0; CK(!fb_header_ok(&bad, map_len));
    bad = hd; bad.width = 0; CK(!fb_header_ok(&bad, map_len));
    bad = hd; bad.width = 9000; CK(!fb_header_ok(&bad, map_len));
    bad = hd; bad.format = 4; CK(!fb_header_ok(&bad, map_len));
    bad = hd; bad.stride = 100; CK(!fb_header_ok(&bad, map_len));
    bad = hd; bad.capacity = 4799; CK(!fb_header_ok(&bad, map_len));
    bad = hd; bad.capacity = 0xffffffffu; CK(!fb_header_ok(&bad, map_len));
    struct source s;
    struct vbuf out = {0, 0};
    struct geom g = {0, 0, 0};
    g_cfg.fb_path = fbp;
    g_cfg.source = "auto";
    g_cfg.screencap = rawp;
    unlink(fbp);
    src_init(&s);
    src_select(&s);
    CK(s.kind == SRC_NONE);
    fb_write(fbp, 40, 30, VL_FMT_RGBA_8888, px, 2, 24);
    src_select(&s);
    CK(s.kind == SRC_FB && fb_grab(&s, &out, &g, 0) == 1 && g.width == 40 && g.height == 30 && memcmp(out.p, px, sizeof px) == 0);
    CK(fb_grab(&s, &out, &g, 0) == 0 && fb_grab(&s, &out, &g, 1) == 1);
    fb_write(fbp, 40, 30, VL_FMT_RGBA_8888, px, 3, 24);
    CK(fb_grab(&s, &out, &g, 0) == 0);
    char newp[520];
    snprintf(newp, sizeof newp, "%s.new", fbp);
    uint8_t px2[sizeof px];
    memcpy(px2, px, sizeof px);
    px2[0] ^= 0x55;
    fb_write(newp, 40, 30, VL_FMT_RGBA_8888, px2, 4, 24);
    CK(rename(newp, fbp) == 0);
    CK(fb_grab(&s, &out, &g, 0) == 1 && out.p[0] == px2[0]);
    fb_close(&s);
    src_select(&s);
    CK(s.kind == SRC_FB);
    fb_close(&s);
    g_cfg.source = "screencap";
    src_select(&s);
    CK(s.kind == SRC_NONE);
    uint8_t raw[16 + 40 * 30 * 4];
    for (int variant = 0; variant < 4; variant++) {
        const int colour_word = variant & 1;
        const int truncated = variant == 2, bad_format = variant == 3;
        size_t n = 0;
        vl_put32(raw, 40);
        vl_put32(raw + 4, 30);
        vl_put32(raw + 8, bad_format ? 77 : 1);
        n = 12;
        if (colour_word) {
            vl_put32(raw + n, 0);
            n += 4;
        }
        memcpy(raw + n, px, sizeof px);
        n += sizeof px;
        if (truncated) n -= 100;
        put_file(capp, raw, n, 0644);
        char script[1100];
        snprintf(script, sizeof script, "#!/bin/sh\ncat '%s'\n", capp);
        put_file(shp, script, strlen(script), 0755);
        g_cfg.screencap = shp;
        struct geom cg = {0, 0, 0};
        const int r = cap_grab(&out, &cg);
        if (truncated || bad_format) {
            CK(r == -1);
        } else {
            CK(r == 1 && cg.width == 40 && cg.height == 30 && cg.format == VL_FMT_RGBA_8888 && memcmp(out.p, px, sizeof px) == 0);
        }
    }
    g_cfg.source = "auto";
    src_init(&s);
    unlink(fbp);
    src_select(&s);
    CK(s.kind == SRC_CAP);
    g_cfg.source = "fb";
    src_select(&s);
    CK(s.kind == SRC_NONE);
    free(out.p);
}

static void test_config(void) {
    const struct config saved = g_cfg;
    char *ok[] = {"vinelinkd", "--fps", "500", "--source", "fb", "--no-agent", "--cap-interval", "90", "--fb", "/x/fb"};
    int st = 0;
    CK(parse_args(10, ok, &st) == 0 && g_cfg.fps == MAX_FPS && g_cfg.no_agent && g_cfg.cap_interval_ms == 90 && !strcmp(g_cfg.fb_path, "/x/fb") && !st);
    char *bad_source[] = {"vinelinkd", "--source", "bogus"};
    CK(parse_args(3, bad_source, &st) == -1);
    g_cfg.source = "auto";
    char *missing[] = {"vinelinkd", "--fps"};
    CK(parse_args(2, missing, &st) == -1);
    char *unknown[] = {"vinelinkd", "--nope"};
    CK(parse_args(2, unknown, &st) == -1);
    char *self[] = {"vinelinkd", "--selftest"};
    CK(parse_args(2, self, &st) == 0 && st == 1);
    CK(parse_dpi("a androidboot.vine.display=720x1600@280 b") == 280 && parse_dpi("androidboot.vine.display=720x1600@5") == DEFAULT_DPI);
    CK(parse_dpi("androidboot.vine.display=bad") == DEFAULT_DPI && parse_dpi("") == DEFAULT_DPI);
    g_cfg = saved;
}

int main(void) {
    CK(selftest() == 0);
    test_damage();
    test_merge();
    test_lz4();
    test_proto();
    test_rx();
    test_encoder();
    test_pacer();
    test_session();
    test_big_frame();
    test_sources();
    test_config();
    printf("test_vinelink: %d checks, %d failed\n", self_checks, self_failures);
    return self_failures ? 1 : 0;
}
