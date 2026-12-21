#include "rt.h"

static u32 crcTable[256];

static u32 crc32(const u8* p, u32 n) {
    u32 c = 0xffffffffu;
    for (u32 i = 0; i < n; ++i) c = crcTable[(c ^ p[i]) & 0xff] ^ (c >> 8);
    return ~c;
}

static u32 adler32(const u8* p, u32 n) {
    u32 a = 1, b = 0;
    for (u32 i = 0; i < n; ++i) {
        a = (a + p[i]) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

static u32 fnv1a(const u8* p, u32 n) {
    u32 h = 2166136261u;
    for (u32 i = 0; i < n; ++i) h = (h ^ p[i]) * 16777619u;
    return h;
}

static u64 fnv64(const u8* p, u32 n) {
    u64 h = 14695981039346656037ull;
    for (u32 i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

static u32 rotl(u32 x, int r) { return (x << r) | (x >> (32 - r)); }

static u32 murmur3(const u8* p, u32 n, u32 seed) {
    u32 h = seed;
    u32 i = 0;
    for (; i + 4 <= n; i += 4) {
        u32 k = p[i] | (p[i + 1] << 8) | (p[i + 2] << 16) | ((u32)p[i + 3] << 24);
        k *= 0xcc9e2d51;
        k = rotl(k, 15);
        k *= 0x1b873593;
        h ^= k;
        h = rotl(h, 13);
        h = h * 5 + 0xe6546b64;
    }
    u32 k = 0;
    switch (n & 3) {
        case 3: k ^= (u32)p[i + 2] << 16; /* fallthrough */
        case 2: k ^= (u32)p[i + 1] << 8; /* fallthrough */
        case 1:
            k ^= p[i];
            k *= 0xcc9e2d51;
            k = rotl(k, 15);
            k *= 0x1b873593;
            h ^= k;
    }
    h ^= n;
    h ^= h >> 16;
    h *= 0x85ebca6b;
    h ^= h >> 13;
    h *= 0xc2b2ae35;
    h ^= h >> 16;
    return h;
}

static const u32 md5K[64] = {
    0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af, 0xffff5bb1,
    0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453,
    0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a, 0xfffa3942,
    0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05,
    0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d,
    0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
static const u8 md5S[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
                            4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};

static void md5(const u8* msg, u32 len, u32* out) {
    u32 a0 = 0x67452301, b0 = 0xefcdab89, c0 = 0x98badcfe, d0 = 0x10325476;
    u8 buf[64];
    u32 total = ((len + 8) / 64 + 1) * 64;
    for (u32 off = 0; off < total; off += 64) {
        for (u32 k = 0; k < 64; ++k) {
            u32 pos = off + k;
            u8 v = 0;
            if (pos < len) v = msg[pos];
            else if (pos == len) v = 0x80;
            else if (pos >= total - 8) v = (u8)(((u64)len * 8) >> (8 * (pos - (total - 8))));
            buf[k] = v;
        }
        u32 M[16];
        for (int i = 0; i < 16; ++i) M[i] = buf[4 * i] | (buf[4 * i + 1] << 8) | (buf[4 * i + 2] << 16) | ((u32)buf[4 * i + 3] << 24);
        u32 A = a0, B = b0, C = c0, D = d0;
        for (u32 i = 0; i < 64; ++i) {
            u32 F, g;
            if (i < 16) F = (B & C) | (~B & D), g = i;
            else if (i < 32) F = (D & B) | (~D & C), g = (5 * i + 1) & 15;
            else if (i < 48) F = B ^ C ^ D, g = (3 * i + 5) & 15;
            else F = C ^ (B | ~D), g = (7 * i) & 15;
            F = F + A + md5K[i] + M[g];
            A = D, D = C, C = B;
            B = B + rotl(F, md5S[i]);
        }
        a0 += A, b0 += B, c0 += C, d0 += D;
    }
    out[0] = a0, out[1] = b0, out[2] = c0, out[3] = d0;
}

static u8 data[5000];

int main(void) {
    for (u32 n = 0; n < 256; ++n) {
        u32 c = n;
        for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
        crcTable[n] = c;
    }
    const char* t = "The quick brown fox jumps over the lazy dog";
    u32 tl = rt_strlen(t);
    rt_printf("crc32 %08x adler %08x fnv %08x fnv64 %016llx murmur %08x\n", crc32((const u8*)t, tl), adler32((const u8*)t, tl),
              fnv1a((const u8*)t, tl), fnv64((const u8*)t, tl), murmur3((const u8*)t, tl, 42));
    u32 m[4];
    md5((const u8*)t, tl, m);
    rt_printf("md5 %08x %08x %08x %08x\n", __builtin_bswap32(m[0]), __builtin_bswap32(m[1]), __builtin_bswap32(m[2]), __builtin_bswap32(m[3]));
    u32 x = 12345;
    for (u32 i = 0; i < sizeof data; ++i) {
        x = x * 1103515245u + 12345u;
        data[i] = (u8)(x >> 16);
    }
    for (u32 n = 0; n <= 70; n += 7) {
        md5(data, n, m);
        rt_printf("n=%2u crc %08x adler %08x murmur %08x md5 %08x%08x\n", n, crc32(data, n), adler32(data, n), murmur3(data, n, n), m[0], m[3]);
    }
    rt_printf("all %08x %08x %08x\n", crc32(data, sizeof data), adler32(data, sizeof data), murmur3(data, sizeof data, 7));
    return 0;
}
