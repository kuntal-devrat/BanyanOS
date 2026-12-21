#include "rt.h"

struct flags {
    unsigned a : 3;
    unsigned b : 5;
    signed c : 7;
    unsigned d : 17;
};

static u32 pop(u32 x) {
    int n = 0;
    while (x) {
        x &= x - 1;
        ++n;
    }
    return (u32)n;
}

static u32 rev(u32 x) {
    u32 r = 0;
    for (int i = 0; i < 32; ++i) r |= ((x >> i) & 1) << (31 - i);
    return r;
}

static s32 clamp16(s32 v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : v; }
static s32 clampU8(s32 v) { return v > 255 ? 255 : v < 0 ? 0 : v; }

int main(void) {
    u32 x = 0x2545f491;
    u32 acc = 0;
    for (int i = 0; i < 400; ++i) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        u32 y = x ? x : 1;
        acc += __builtin_popcount(y) * 3 + __builtin_clz(y) * 5 + __builtin_ctz(y) * 7;
        acc ^= __builtin_bswap32(y) + rev(y);
        acc += pop(y) ^ (u32)__builtin_parity(y);
        acc += (y >> (i & 31)) | (y << (32 - (i & 31)));
        acc ^= (u32)clamp16((s32)y >> 14) + (u32)clampU8((s32)y >> 20);
        acc += (u32)(s32)(s8)y + (u32)(s32)(s16)(y >> 8) + (u32)(u8)(y >> 3) + (u16)(y >> 5);
        struct flags f;
        f.a = y;
        f.b = y >> 3;
        f.c = (signed)(y >> 8);
        f.d = y >> 15;
        acc = acc * 33 + f.a + f.b * 5 + (u32)f.c * 7 + f.d * 11;
        u16 h = (u16)y;
        acc += (u16)((h >> 8) | (h << 8));
        acc += (u32)((s64)(s32)y * (s32)x >> 32);
        acc += (u32)(((u64)y * x) >> 32);
        acc += (u32)(__builtin_bswap64(((u64)y << 32) | x) >> 7);
    }
    rt_printf("bits %08x\n", acc);
    for (u32 v = 1; v; v <<= 5) rt_printf("%08x pop %u clz %d ctz %d rev %08x bswap %08x\n", v, pop(v), __builtin_clz(v), __builtin_ctz(v), rev(v), __builtin_bswap32(v));
    return 0;
}
