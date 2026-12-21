#ifndef VINE_VINELINK_PROTO_H
#define VINE_VINELINK_PROTO_H

/* VineLink v1, guest screen to phone over vsock. Header only C99, little endian, spec in VineOS-Documentation/reference/VINELINK.md. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VL_VERSION 1u
#define VL_MAGIC 0x4c56u
#define VL_HEADER_SIZE 12u
#define VL_MAX_PAYLOAD (16u * 1024u * 1024u)
#define VL_MAX_DIMENSION 8192u
#define VL_MAX_TILES 16384u

#define VL_PORT_FRAMES 5800u
#define VL_PORT_AGENT 5801u
#define VL_PORT_LOGCAT 5802u

enum vl_type {
    VL_HELLO = 1,         /* both ways, first message: vl_hello */
    VL_DISPLAY = 2,       /* guest to phone, geometry changed: vl_display */
    VL_FRAME = 3,         /* guest to phone, vl_frame then its tiles */
    VL_ACK = 4,           /* phone to guest, u32 frame_id applied */
    VL_KEYFRAME_REQ = 5,  /* phone to guest, send the whole screen */
    VL_SET_FPS = 6,       /* phone to guest, u32 fps cap, 0 pauses */
    VL_PING = 7,          /* u64 token */
    VL_PONG = 8,          /* echoes the token */
    VL_BYE = 9,           /* orderly close */
    VL_LOG = 10           /* guest to phone, u8 level (0 error to 3 debug) then text */
};

enum vl_feature {
    VL_FEATURE_LZ4 = 1u << 0,
    VL_FEATURE_DAMAGE = 1u << 1   /* changed tiles only, otherwise every frame is a keyframe */
};

enum vl_codec { VL_CODEC_RAW = 0, VL_CODEC_LZ4 = 1 };

/* Same numbers as VineFbFormat in display/vinefb.h */
enum vl_format { VL_FMT_RGBA_8888 = 0, VL_FMT_BGRA_8888 = 1, VL_FMT_RGB_565 = 2, VL_FMT_RGBX_8888 = 3 };

#define VL_HELLO_SIZE 16u
#define VL_DISPLAY_SIZE 20u
#define VL_FRAME_SIZE 12u
#define VL_TILE_HEADER_SIZE 16u

#define VL_FRAME_KEYFRAME 1u

struct vl_header {
    uint16_t magic;
    uint8_t type;
    uint8_t flags;
    uint32_t length;
    uint32_t seq;
};

struct vl_hello {
    uint32_t version;
    uint32_t features;
    uint32_t max_width;
    uint32_t max_height;
};

struct vl_display {
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t dpi;
    uint32_t fps_hint;
};

struct vl_frame {
    uint32_t frame_id;
    uint32_t tile_count;
    uint32_t flags;
};

/* One rectangle, data_len bytes follow. Both codecs yield w*h*bytes_per_pixel bytes. */
struct vl_tile {
    uint16_t x, y, w, h;
    uint8_t codec;
    uint32_t data_len;
};

static inline void vl_put16(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
static inline void vl_put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}
static inline void vl_put64(uint8_t *p, uint64_t v) {
    vl_put32(p, (uint32_t)v);
    vl_put32(p + 4, (uint32_t)(v >> 32));
}
static inline uint32_t vl_get16(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }
static inline uint32_t vl_get32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline uint64_t vl_get64(const uint8_t *p) { return (uint64_t)vl_get32(p) | ((uint64_t)vl_get32(p + 4) << 32); }

static inline void vl_header_write(uint8_t *out, uint8_t type, uint8_t flags, uint32_t length, uint32_t seq) {
    vl_put16(out, VL_MAGIC);
    out[2] = type;
    out[3] = flags;
    vl_put32(out + 4, length);
    vl_put32(out + 8, seq);
}

/* 0 when the header is sane, -1 otherwise. A bad header means the stream must be closed. */
static inline int vl_header_read(const uint8_t *in, struct vl_header *h) {
    h->magic = (uint16_t)vl_get16(in);
    h->type = in[2];
    h->flags = in[3];
    h->length = vl_get32(in + 4);
    h->seq = vl_get32(in + 8);
    if (h->magic != VL_MAGIC) return -1;
    if (h->length > VL_MAX_PAYLOAD) return -1;
    return 0;
}

static inline void vl_hello_write(uint8_t *out, const struct vl_hello *m) {
    vl_put32(out, m->version);
    vl_put32(out + 4, m->features);
    vl_put32(out + 8, m->max_width);
    vl_put32(out + 12, m->max_height);
}
static inline int vl_hello_read(const uint8_t *in, size_t len, struct vl_hello *m) {
    if (len < VL_HELLO_SIZE) return -1;
    m->version = vl_get32(in);
    m->features = vl_get32(in + 4);
    m->max_width = vl_get32(in + 8);
    m->max_height = vl_get32(in + 12);
    return 0;
}

static inline uint32_t vl_bytes_per_pixel(uint32_t format) { return format == VL_FMT_RGB_565 ? 2u : 4u; }

static inline void vl_display_write(uint8_t *out, const struct vl_display *m) {
    vl_put32(out, m->width);
    vl_put32(out + 4, m->height);
    vl_put32(out + 8, m->format);
    vl_put32(out + 12, m->dpi);
    vl_put32(out + 16, m->fps_hint);
}
/* Rejects sizes and formats the phone cannot show. */
static inline int vl_display_read(const uint8_t *in, size_t len, struct vl_display *m) {
    if (len < VL_DISPLAY_SIZE) return -1;
    m->width = vl_get32(in);
    m->height = vl_get32(in + 4);
    m->format = vl_get32(in + 8);
    m->dpi = vl_get32(in + 12);
    m->fps_hint = vl_get32(in + 16);
    if (m->width == 0 || m->height == 0 || m->width > VL_MAX_DIMENSION || m->height > VL_MAX_DIMENSION) return -1;
    if (m->format > VL_FMT_RGBX_8888) return -1;
    return 0;
}

static inline void vl_frame_write(uint8_t *out, const struct vl_frame *m) {
    vl_put32(out, m->frame_id);
    vl_put32(out + 4, m->tile_count);
    vl_put32(out + 8, m->flags);
}
static inline int vl_frame_read(const uint8_t *in, size_t len, struct vl_frame *m) {
    if (len < VL_FRAME_SIZE) return -1;
    m->frame_id = vl_get32(in);
    m->tile_count = vl_get32(in + 4);
    m->flags = vl_get32(in + 8);
    if (m->tile_count > VL_MAX_TILES) return -1;
    return 0;
}

static inline void vl_tile_write(uint8_t *out, const struct vl_tile *t) {
    vl_put16(out, t->x);
    vl_put16(out + 2, t->y);
    vl_put16(out + 4, t->w);
    vl_put16(out + 6, t->h);
    out[8] = t->codec;
    out[9] = 0;
    vl_put16(out + 10, 0);
    vl_put32(out + 12, t->data_len);
}
static inline int vl_tile_read(const uint8_t *in, size_t len, struct vl_tile *t) {
    if (len < VL_TILE_HEADER_SIZE) return -1;
    t->x = (uint16_t)vl_get16(in);
    t->y = (uint16_t)vl_get16(in + 2);
    t->w = (uint16_t)vl_get16(in + 4);
    t->h = (uint16_t)vl_get16(in + 6);
    t->codec = in[8];
    t->data_len = vl_get32(in + 12);
    return 0;
}

/* True when the tile is inside the screen and its payload size fits its codec. */
static inline int vl_tile_valid(const struct vl_tile *t, uint32_t width, uint32_t height, uint32_t format, size_t bytes_left) {
    if (t->w == 0 || t->h == 0) return 0;
    if ((uint32_t)t->x + t->w > width || (uint32_t)t->y + t->h > height) return 0;
    if (t->data_len > bytes_left) return 0;
    const uint32_t raw = (uint32_t)t->w * t->h * vl_bytes_per_pixel(format);
    if (t->codec == VL_CODEC_RAW) return t->data_len == raw;
    if (t->codec == VL_CODEC_LZ4) return t->data_len > 0 && t->data_len <= raw + raw / 255 + 16;
    return 0;
}

#ifdef __cplusplus
}
#endif

#endif
