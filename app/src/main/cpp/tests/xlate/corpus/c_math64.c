#include "rt.h"

static u64 s = 0x9e3779b97f4a7c15ull;
static u64 next(void) {
    s ^= s << 13;
    s ^= s >> 7;
    s ^= s << 17;
    return s;
}

int main(void) {
    u64 acc = 0;
    for (int i = 0; i < 300; ++i) {
        u64 a = next(), b = next();
        s64 sa = (s64)a, sb = (s64)b;
        int sh = (int)(next() & 63);
        u64 d = (b >> (next() & 31)) | 1;
        s64 sd = (s64)d;
        if (i % 3 == 0) sd = -sd;
        acc = acc * 31 + a + b;
        acc ^= a * b;
        acc += a / d + a % d;
        acc ^= (u64)(sa / sd) + (u64)(sa % sd);
        acc += (a << sh) ^ (a >> sh) ^ (u64)(sa >> sh);
        acc += (u64)((u32)a * (u32)b) + (u64)((s64)(s32)a * (s32)b) + (u64)((u64)(u32)a * (u32)b);
        acc ^= (u64)(sa < sb) | ((u64)(a < b) << 1) | ((u64)(sa == sb) << 2);
        if (i < 8) rt_printf("%llx %llx -> %llx %lld %lld\n", a, b, a / d, sa / sd, sa % sd);
    }
    rt_printf("acc %016llx\n", acc);
    u32 x = 123456789;
    u32 t = 0;
    for (int i = 1; i < 2000; ++i) {
        x = x * 1103515245u + 12345u;
        s32 n = (s32)x, d = (s32)(i * 37 - 20000);
        if (d == 0) d = 1;
        t += (u32)(n / d) + (u32)(n % d) + x / (u32)(i + 3) + x % (u32)(i + 3);
    }
    rt_printf("div32 %08x\n", t);
    s64 big = 0x7fffffffffffffffll;
    rt_printf("%lld %lld %llu\n", big / 3, -big / 7, (u64)big * 2 + 1);
    s32 mn = (s32)0x80000000;
    rt_printf("%d\n", mn / 2);
    return 0;
}
