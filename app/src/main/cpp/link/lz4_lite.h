#ifndef VINE_LZ4_LITE_H
#define VINE_LZ4_LITE_H

/* LZ4 block codec, header only C99, shared by the phone and the guest. The decoder treats its input as untrusted. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VL_LZ4_HASH_BITS 12
#define VL_LZ4_HASH_ENTRIES (1u << VL_LZ4_HASH_BITS)
#define VL_LZ4_MIN_MATCH 4u
#define VL_LZ4_LAST_LITERALS 5u
#define VL_LZ4_MATCH_START_LIMIT 12u
#define VL_LZ4_MAX_OFFSET 65535u

static inline size_t vl_lz4_bound(size_t n) { return n + n / 255 + 16; }

static inline uint32_t vl_lz4_read32(const uint8_t *p) {
    uint32_t v;
    memcpy(&v, p, sizeof v);
    return v;
}

/* Bytes written to dst, or -1 when the block is malformed or does not fit. */
static inline int vl_lz4_decompress(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_cap) {
    const uint8_t *ip = src;
    const uint8_t *const iend = src + src_len;
    uint8_t *op = dst;
    uint8_t *const oend = dst + dst_cap;
    if (src_len == 0) return -1;
    for (;;) {
        if (ip >= iend) return -1;
        const unsigned token = *ip++;
        size_t lit = token >> 4;
        if (lit == 15) {
            unsigned b;
            do {
                if (ip >= iend) return -1;
                b = *ip++;
                lit += b;
            } while (b == 255);
        }
        if (lit > (size_t)(iend - ip) || lit > (size_t)(oend - op)) return -1;
        memcpy(op, ip, lit);
        op += lit;
        ip += lit;
        if (ip == iend) break;
        if (iend - ip < 2) return -1;
        const size_t offset = (size_t)ip[0] | ((size_t)ip[1] << 8);
        ip += 2;
        if (offset == 0 || offset > (size_t)(op - dst)) return -1;
        size_t len = token & 15u;
        if (len == 15) {
            unsigned b;
            do {
                if (ip >= iend) return -1;
                b = *ip++;
                len += b;
            } while (b == 255);
        }
        len += VL_LZ4_MIN_MATCH;
        if (len > (size_t)(oend - op)) return -1;
        const uint8_t *match = op - offset;
        for (size_t i = 0; i < len; i++) op[i] = match[i];
        op += len;
    }
    return (int)(op - dst);
}

static inline uint8_t *vl_lz4_put_length(uint8_t *op, const uint8_t *oend, size_t extra) {
    while (extra >= 255) {
        if (op >= oend) return NULL;
        *op++ = 255;
        extra -= 255;
    }
    if (op >= oend) return NULL;
    *op++ = (uint8_t)extra;
    return op;
}

/* Compressed size, or 0 when dst is too small. table is scratch space of VL_LZ4_HASH_ENTRIES entries. */
static inline size_t vl_lz4_compress(const uint8_t *src, size_t n, uint8_t *dst, size_t cap, uint32_t *table) {
    uint8_t *op = dst;
    uint8_t *const oend = dst + cap;
    size_t anchor = 0;
    size_t ip = 0;
    memset(table, 0xff, VL_LZ4_HASH_ENTRIES * sizeof *table);

    if (n >= VL_LZ4_MATCH_START_LIMIT + 1) {
        const size_t last_start = n - VL_LZ4_MATCH_START_LIMIT;
        const size_t match_limit = n - VL_LZ4_LAST_LITERALS;
        while (ip <= last_start) {
            const uint32_t seq = vl_lz4_read32(src + ip);
            const uint32_t h = (seq * 2654435761u) >> (32 - VL_LZ4_HASH_BITS);
            const uint32_t ref = table[h];
            table[h] = (uint32_t)ip;
            if (ref != 0xffffffffu && ip - ref <= VL_LZ4_MAX_OFFSET && vl_lz4_read32(src + ref) == seq) {
                size_t mlen = VL_LZ4_MIN_MATCH;
                while (ip + mlen < match_limit && src[ref + mlen] == src[ip + mlen]) mlen++;
                const size_t lit = ip - anchor;
                const size_t ml = mlen - VL_LZ4_MIN_MATCH;
                if (op >= oend) return 0;
                uint8_t *token = op++;
                *token = (uint8_t)((lit >= 15 ? 15 : lit) << 4);
                if (lit >= 15 && !(op = vl_lz4_put_length(op, oend, lit - 15))) return 0;
                if ((size_t)(oend - op) < lit + 2) return 0;
                memcpy(op, src + anchor, lit);
                op += lit;
                const size_t offset = ip - ref;
                *op++ = (uint8_t)(offset & 0xff);
                *op++ = (uint8_t)(offset >> 8);
                if (ml >= 15) {
                    *token |= 15;
                    if (!(op = vl_lz4_put_length(op, oend, ml - 15))) return 0;
                } else {
                    *token |= (uint8_t)ml;
                }
                ip += mlen;
                anchor = ip;
                if (ip >= 2 && ip - 2 + 4 <= n) {
                    const uint32_t s2 = vl_lz4_read32(src + ip - 2);
                    table[(s2 * 2654435761u) >> (32 - VL_LZ4_HASH_BITS)] = (uint32_t)(ip - 2);
                }
            } else {
                ip += 1 + ((ip - anchor) >> 6);
            }
        }
    }

    const size_t lit = n - anchor;
    if (op >= oend) return 0;
    uint8_t *token = op++;
    *token = (uint8_t)((lit >= 15 ? 15 : lit) << 4);
    if (lit >= 15 && !(op = vl_lz4_put_length(op, oend, lit - 15))) return 0;
    if ((size_t)(oend - op) < lit) return 0;
    memcpy(op, src + anchor, lit);
    op += lit;
    return (size_t)(op - dst);
}

#ifdef __cplusplus
}
#endif

#endif
