#include "lz4_lite.h"
#include <stdio.h>
#include <stdlib.h>
static uint32_t rs = 12345;
static uint32_t rnd(void) { rs = rs * 1664525u + 1013904223u; return rs >> 8; }
static int roundtrip(const uint8_t *d, size_t n, const char *name) {
    uint32_t *table = malloc(VL_LZ4_HASH_ENTRIES * 4);
    size_t cap = vl_lz4_bound(n);
    uint8_t *c = malloc(cap), *o = malloc(n + 1);
    size_t cs = vl_lz4_compress(d, n, c, cap, table);
    if (cs == 0) { printf("FAIL compress %s n=%zu\n", name, n); return 1; }
    int r = vl_lz4_decompress(c, cs, o, n);
    int bad = (r != (int)n) || memcmp(o, d, n) != 0;
    if (bad) printf("FAIL roundtrip %s n=%zu r=%d\n", name, n, r);
    FILE *f = fopen(name, "wb"); if (f) { fwrite(c, 1, cs, f); fclose(f); }
    free(table); free(c); free(o); return bad;
}
int main(void) {
    int fails = 0;
    for (size_t n = 0; n < 300; n++) { uint8_t *d = malloc(n + 1); for (size_t i = 0; i < n; i++) d[i] = (uint8_t)(rnd() & 3); fails += roundtrip(d, n, "/dev/null"); free(d); }
    size_t sizes[] = { 1000, 65536, 262144, 1048576, 4000000 };
    for (int s = 0; s < 5; s++) {
        size_t n = sizes[s]; uint8_t *d = malloc(n);
        for (size_t i = 0; i < n; i++) d[i] = (uint8_t)(i / 997);
        fails += roundtrip(d, n, "/dev/null");
        for (size_t i = 0; i < n; i++) d[i] = (uint8_t)rnd();
        fails += roundtrip(d, n, "/dev/null");
        for (size_t i = 0; i < n; i++) d[i] = (i % 64 < 40) ? 0xff : (uint8_t)(i & 0xff);
        fails += roundtrip(d, n, "/dev/null");
        for (size_t i = 0; i + 3 < n; i += 4) { d[i] = 0x20; d[i+1] = 0x30 + (uint8_t)((i >> 10) & 7); d[i+2] = 0x40; d[i+3] = 0xff; }
        fails += roundtrip(d, n, "/dev/null");
        free(d);
    }
    { size_t n = 200000; uint8_t *d = malloc(n); for (size_t i = 0; i < n; i++) d[i] = (uint8_t)((i / 5) * 7 % 23); fails += roundtrip(d, n, "/tmp/vl_sample.lz4"); FILE *f = fopen("/tmp/vl_sample.raw", "wb"); fwrite(d, 1, n, f); fclose(f); free(d); }
    uint8_t out[4096];
    uint8_t seedbuf[600]; 
    for (int iter = 0; iter < 200000; iter++) {
        size_t n = rnd() % 64; for (size_t i = 0; i < n; i++) seedbuf[i] = (uint8_t)rnd();
        size_t cap = rnd() % 200;
        int r = vl_lz4_decompress(seedbuf, n, out, cap);
        if (r > (int)cap) { printf("FAIL overflow\n"); fails++; }
    }
    uint32_t *table = malloc(VL_LZ4_HASH_ENTRIES * 4);
    uint8_t d[50000]; for (size_t i = 0; i < sizeof d; i++) d[i] = (uint8_t)(rnd() & 15);
    uint8_t c[60000]; size_t cs = vl_lz4_compress(d, sizeof d, c, sizeof c, table);
    for (int iter = 0; iter < 20000; iter++) {
        uint8_t m[60000]; memcpy(m, c, cs); for (int k = 0; k < 4; k++) m[rnd() % cs] = (uint8_t)rnd();
        uint8_t o[50000]; int r = vl_lz4_decompress(m, cs - (rnd() % 3), o, sizeof o); (void)r;
    }
    size_t tiny = vl_lz4_compress(d, sizeof d, c, 10, table);
    if (tiny != 0) { printf("FAIL expected 0 for tiny cap\n"); fails++; }
    printf("lz4 tests: %d failures\n", fails);
    return fails != 0;
}
