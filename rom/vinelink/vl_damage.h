#ifndef VINE_VL_DAMAGE_H
#define VINE_VL_DAMAGE_H

/* Damage detection on 64x64 cells and merging of dirty cells into rectangles. Frames are tightly packed. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define VD_TILE 64u
#define VD_MAX_COLS 128u
#define VD_MAX_RECTS 48u
#define VD_FULL_PERCENT 75u

struct vd_rect {
    uint32_t x, y, w, h;
};

static inline uint32_t vd_cells(uint32_t pixels) { return (pixels + VD_TILE - 1) / VD_TILE; }
static inline uint32_t vd_min(uint32_t a, uint32_t b) { return a < b ? a : b; }

/* Fills dirty with one byte per cell (1 when the cell differs) and returns how many cells differ. */
static inline uint32_t vd_detect(const uint8_t *cur, const uint8_t *prev, uint32_t width, uint32_t height, uint32_t bpp, uint8_t *dirty) {
    const uint32_t cols = vd_cells(width), rows = vd_cells(height);
    const size_t stride = (size_t)width * bpp;
    uint32_t count = 0;
    for (uint32_t cy = 0; cy < rows; cy++) {
        const uint32_t y0 = cy * VD_TILE, h = vd_min(VD_TILE, height - y0);
        for (uint32_t cx = 0; cx < cols; cx++) {
            const uint32_t x0 = cx * VD_TILE, w = vd_min(VD_TILE, width - x0);
            uint8_t d = 0;
            for (uint32_t r = 0; r < h && !d; r++) {
                const size_t off = (size_t)(y0 + r) * stride + (size_t)x0 * bpp;
                d = memcmp(cur + off, prev + off, (size_t)w * bpp) != 0;
            }
            dirty[cy * cols + cx] = d;
            count += d;
        }
    }
    return count;
}

struct vd_run {
    uint32_t c0, c1;
    int32_t idx;
};

/* Merges dirty cells into rectangles, runs first and then equal runs of neighbour rows. More than max rectangles collapse to one bounding box. */
static inline uint32_t vd_merge(const uint8_t *dirty, uint32_t width, uint32_t height, struct vd_rect *out, uint32_t max) {
    const uint32_t cols = vd_cells(width), rows = vd_cells(height);
    struct vd_run prev_runs[VD_MAX_COLS], cur_runs[VD_MAX_COLS];
    uint32_t np = 0, n = 0;
    int overflow = 0;
    if (cols > VD_MAX_COLS) return 0;
    for (uint32_t cy = 0; cy < rows; cy++) {
        uint32_t nc = 0, cx = 0;
        const uint32_t y0 = cy * VD_TILE, y1 = vd_min(y0 + VD_TILE, height);
        while (cx < cols) {
            if (!dirty[cy * cols + cx]) {
                cx++;
                continue;
            }
            struct vd_run r = {cx, cx, -1};
            while (cx < cols && dirty[cy * cols + cx]) cx++;
            r.c1 = cx;
            for (uint32_t i = 0; i < np; i++) {
                if (prev_runs[i].c0 == r.c0 && prev_runs[i].c1 == r.c1) {
                    r.idx = prev_runs[i].idx;
                    break;
                }
            }
            if (r.idx >= 0) {
                out[r.idx].h = y1 - out[r.idx].y;
            } else if (n < max) {
                r.idx = (int32_t)n;
                out[n].x = r.c0 * VD_TILE;
                out[n].y = y0;
                out[n].w = vd_min(r.c1 * VD_TILE, width) - out[n].x;
                out[n].h = y1 - y0;
                n++;
            } else {
                overflow = 1;
            }
            cur_runs[nc++] = r;
        }
        memcpy(prev_runs, cur_runs, nc * sizeof cur_runs[0]);
        np = nc;
    }
    if (!overflow) return n;
    uint32_t x0 = width, y0 = height, x1 = 0, y1 = 0;
    for (uint32_t cy = 0; cy < rows; cy++) {
        for (uint32_t cx = 0; cx < cols; cx++) {
            if (!dirty[cy * cols + cx]) continue;
            if (cx * VD_TILE < x0) x0 = cx * VD_TILE;
            if (cy * VD_TILE < y0) y0 = cy * VD_TILE;
            if (vd_min((cx + 1) * VD_TILE, width) > x1) x1 = vd_min((cx + 1) * VD_TILE, width);
            if (vd_min((cy + 1) * VD_TILE, height) > y1) y1 = vd_min((cy + 1) * VD_TILE, height);
        }
    }
    out[0].x = x0;
    out[0].y = y0;
    out[0].w = x1 - x0;
    out[0].h = y1 - y0;
    return 1;
}

/* Rectangles to send for cur against prev, 0 when nothing changed. Mostly dirty screens become one full rectangle. */
static inline uint32_t vd_plan(const uint8_t *cur, const uint8_t *prev, uint32_t width, uint32_t height, uint32_t bpp, uint8_t *dirty,
                               struct vd_rect *out, uint32_t max) {
    const uint32_t total = vd_cells(width) * vd_cells(height);
    const uint32_t count = vd_detect(cur, prev, width, height, bpp, dirty);
    if (count == 0 || max == 0) return 0;
    if ((uint64_t)count * 100 >= (uint64_t)total * VD_FULL_PERCENT) {
        out[0].x = 0;
        out[0].y = 0;
        out[0].w = width;
        out[0].h = height;
        return 1;
    }
    return vd_merge(dirty, width, height, out, max);
}

#endif
