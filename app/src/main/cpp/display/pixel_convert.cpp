#include "pixel_convert.h"

#include <cstring>

#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#define VINE_HAVE_NEON 1
#endif

namespace vine::display {

namespace {

inline uint32_t load32(const uint8_t* p) {
    uint32_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

inline void store32(uint8_t* p, uint32_t v) { memcpy(p, &v, sizeof(v)); }

// ── per-row converters ────────────────────────────────────────────────────────

static void row_rgba(const uint8_t* src, uint8_t* dst, uint32_t width) {
    memcpy(dst, src, static_cast<size_t>(width) * 4);
}

static void row_rgbx(const uint8_t* src, uint8_t* dst, uint32_t width) {
#if VINE_HAVE_NEON
    uint32_t x = 0;
    // vld4q_u8/vst4q_u8 process 16 pixels per iteration.
    for (; x + 16 <= width; x += 16) {
        uint8x16x4_t px = vld4q_u8(src + x * 4);
        px.val[3] = vdupq_n_u8(0xFFu);
        vst4q_u8(dst + x * 4, px);
    }
    for (; x < width; ++x)
        store32(dst + x * 4, load32(src + x * 4) | 0xFF000000u);
#else
    for (uint32_t x = 0; x < width; ++x)
        store32(dst + x * 4, load32(src + x * 4) | 0xFF000000u);
#endif
}

static void row_bgra(const uint8_t* src, uint8_t* dst, uint32_t width) {
#if VINE_HAVE_NEON
    uint32_t x = 0;
    for (; x + 8 <= width; x += 8) {
        uint8x8x4_t px = vld4_u8(src + x * 4);
        // swap R (val[0]) and B (val[2]), keep G and A
        uint8x8_t tmp = px.val[0];
        px.val[0] = px.val[2];
        px.val[2] = tmp;
        vst4_u8(dst + x * 4, px);
    }
    for (; x < width; ++x) {
        const uint32_t p = load32(src + x * 4);
        store32(dst + x * 4, (p & 0xFF00FF00u) | ((p & 0x000000FFu) << 16) | ((p >> 16) & 0xFFu));
    }
#else
    for (uint32_t x = 0; x < width; ++x) {
        const uint32_t p = load32(src + x * 4);
        store32(dst + x * 4, (p & 0xFF00FF00u) | ((p & 0x000000FFu) << 16) | ((p >> 16) & 0xFFu));
    }
#endif
}

static void row_rgb565(const uint8_t* src, uint8_t* dst, uint32_t width) {
#if VINE_HAVE_NEON
    uint32_t x = 0;
    for (; x + 8 <= width; x += 8) {
        uint16x8_t px16 = vld1q_u16(reinterpret_cast<const uint16_t*>(src + x * 2));
        // R5: bits 15..11 → replicate lower 3 bits for 8-bit expansion
        uint8x8_t r5 = vmovn_u16(vshrq_n_u16(px16, 11));
        uint8x8_t g6 = vmovn_u16(vandq_u16(vshrq_n_u16(px16, 5), vdupq_n_u16(0x3F)));
        uint8x8_t b5 = vmovn_u16(vandq_u16(px16, vdupq_n_u16(0x1F)));
        uint8x8_t r8 = vorr_u8(vshl_n_u8(r5, 3), vshr_n_u8(r5, 2));
        uint8x8_t g8 = vorr_u8(vshl_n_u8(g6, 2), vshr_n_u8(g6, 4));
        uint8x8_t b8 = vorr_u8(vshl_n_u8(b5, 3), vshr_n_u8(b5, 2));
        uint8x8x4_t out;
        out.val[0] = r8;
        out.val[1] = g8;
        out.val[2] = b8;
        out.val[3] = vdup_n_u8(0xFFu);
        vst4_u8(dst + x * 4, out);
    }
    for (; x < width; ++x) {
        uint16_t px;
        memcpy(&px, src + x * 2, sizeof(px));
        const uint32_t r5 = (px >> 11) & 0x1F, g6 = (px >> 5) & 0x3F, b5 = px & 0x1F;
        const uint32_t r = (r5 << 3) | (r5 >> 2), g = (g6 << 2) | (g6 >> 4), b = (b5 << 3) | (b5 >> 2);
        store32(dst + x * 4, r | (g << 8) | (b << 16) | 0xFF000000u);
    }
#else
    for (uint32_t x = 0; x < width; ++x) {
        uint16_t px;
        memcpy(&px, src + x * 2, sizeof(px));
        const uint32_t r5 = (px >> 11) & 0x1F, g6 = (px >> 5) & 0x3F, b5 = px & 0x1F;
        const uint32_t r = (r5 << 3) | (r5 >> 2), g = (g6 << 2) | (g6 >> 4), b = (b5 << 3) | (b5 >> 2);
        store32(dst + x * 4, r | (g << 8) | (b << 16) | 0xFF000000u);
    }
#endif
}

}  // namespace

// ── public: full rows ─────────────────────────────────────────────────────────

void convert_rows(VineFbFormat format, const uint8_t* src, size_t src_stride, uint8_t* dst, size_t dst_stride,
                  uint32_t width, uint32_t rows) {
    for (uint32_t y = 0; y < rows; ++y) {
        const uint8_t* s = src + y * src_stride;
        uint8_t*       d = dst + y * dst_stride;
        switch (format) {
            case VineFbFormat::RGBA_8888: row_rgba(s, d, width); break;
            case VineFbFormat::RGBX_8888: row_rgbx(s, d, width); break;
            case VineFbFormat::BGRA_8888: row_bgra(s, d, width); break;
            case VineFbFormat::RGB_565:   row_rgb565(s, d, width); break;
        }
    }
}

// ── public: sub-rectangle (damage-aware path) ─────────────────────────────────

void convert_rect(VineFbFormat format, const uint8_t* src, size_t src_stride, uint8_t* dst, size_t dst_stride,
                  uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) {
    const uint32_t bpp_src = (format == VineFbFormat::RGB_565) ? 2u : 4u;
    const uint32_t w = x1 - x0;
    for (uint32_t y = y0; y < y1; ++y) {
        const uint8_t* s = src + y * src_stride + x0 * bpp_src;
        // dst holds a tightly packed rectangle starting at its first row.
        uint8_t*       d = dst + (y - y0) * dst_stride;
        switch (format) {
            case VineFbFormat::RGBA_8888: row_rgba(s, d, w); break;
            case VineFbFormat::RGBX_8888: row_rgbx(s, d, w); break;
            case VineFbFormat::BGRA_8888: row_bgra(s, d, w); break;
            case VineFbFormat::RGB_565:   row_rgb565(s, d, w); break;
        }
    }
}

}  // namespace vine::display
