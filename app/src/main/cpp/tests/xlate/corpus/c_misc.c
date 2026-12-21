#include "rt.h"

static int fib(int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }

static int ack(int m, int n) {
    if (m == 0) return n + 1;
    if (n == 0) return ack(m - 1, 1);
    return ack(m - 1, ack(m, n - 1));
}

static int op(int k, int a, int b) {
    switch (k) {
        case 0: return a + b;
        case 1: return a - b;
        case 2: return a * b;
        case 3: return a ^ b;
        case 4: return a & b;
        case 5: return a | b;
        case 6: return a << (b & 7);
        case 7: return a >> (b & 7);
        case 8: return a < b ? a : b;
        case 9: return a > b ? a : b;
        case 10: return -a;
        case 11: return ~b;
        default: return 0;
    }
}

typedef int (*binop)(int, int);
static int addf(int a, int b) { return a + b; }
static int mulf(int a, int b) { return a * b; }
static int subf(int a, int b) { return a - b; }
static binop table[3] = {addf, mulf, subf};

static int queens(int n, int row, u32 cols, u32 d1, u32 d2) {
    if (row == n) return 1;
    int total = 0;
    for (int c = 0; c < n; ++c) {
        u32 m1 = 1u << c, m2 = 1u << (row + c), m3 = 1u << (row - c + n);
        if ((cols & m1) || (d1 & m2) || (d2 & m3)) continue;
        total += queens(n, row + 1, cols | m1, d1 | m2, d2 | m3);
    }
    return total;
}

static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static int base64(const u8* in, int n, char* out) {
    int o = 0;
    for (int i = 0; i < n; i += 3) {
        u32 v = (u32)in[i] << 16;
        if (i + 1 < n) v |= (u32)in[i + 1] << 8;
        if (i + 2 < n) v |= in[i + 2];
        out[o++] = b64[(v >> 18) & 63];
        out[o++] = b64[(v >> 12) & 63];
        out[o++] = i + 1 < n ? b64[(v >> 6) & 63] : '=';
        out[o++] = i + 2 < n ? b64[v & 63] : '=';
    }
    out[o] = 0;
    return o;
}

static int sieve(int n) {
    static u8 comp[20000];
    int c = 0;
    for (int i = 2; i < n; ++i) {
        if (!comp[i]) {
            ++c;
            for (int j = i * 2; j < n; j += i) comp[j] = 1;
        }
    }
    return c;
}

static void matmul(int n, const s32* a, const s32* b, s32* c) {
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) {
            s32 t = 0;
            for (int k = 0; k < n; ++k) t += a[i * n + k] * b[k * n + j];
            c[i * n + j] = t;
        }
    }
}

struct node {
    struct node* next;
    int v;
};

static int sumlist(const struct node* n) {
    int t = 0;
    for (; n; n = n->next) t += n->v;
    return t;
}

static void vlog(const char* tag, int n, ...) {
    __builtin_va_list ap;
    __builtin_va_start(ap, n);
    s64 t = 0;
    for (int i = 0; i < n; ++i) {
        if (i & 1) t += __builtin_va_arg(ap, s64);
        else t += __builtin_va_arg(ap, int);
    }
    __builtin_va_end(ap);
    rt_printf("%s %lld\n", tag, t);
}

int main(void) {
    rt_printf("fib %d ack %d\n", fib(20), ack(2, 3));
    int acc = 1;
    for (int k = 0; k < 12; ++k) {
        for (int i = -3; i < 4; ++i) acc = acc * 7 + op(k, acc, i * 5 + 1);
    }
    rt_printf("ops %d\n", acc);
    int t = 3;
    for (int i = 0; i < 30; ++i) t = table[i % 3](t, i + 2);
    rt_printf("table %d\n", t);
    rt_printf("queens %d %d\n", queens(6, 0, 0, 0, 0), queens(8, 0, 0, 0, 0));
    char enc[64];
    int n = base64((const u8*)"Many hands make light work.", 27, enc);
    rt_printf("%d %s\n", n, enc);
    n = base64((const u8*)"ab", 2, enc);
    rt_printf("%d %s\n", n, enc);
    rt_printf("primes %d\n", sieve(20000));
    s32 a[36], b[36], c[36];
    for (int i = 0; i < 36; ++i) a[i] = i * 3 - 20, b[i] = 17 - i * 2;
    matmul(6, a, b, c);
    s32 trace = 0;
    for (int i = 0; i < 6; ++i) trace += c[i * 7];
    rt_printf("matmul %d %d %d\n", c[0], c[35], trace);
    struct node nodes[10];
    for (int i = 0; i < 10; ++i) nodes[i].v = i * i, nodes[i].next = i < 9 ? &nodes[i + 1] : 0;
    rt_printf("list %d\n", sumlist(nodes));
    vlog("va", 4, 1, 2ll << 33, 3, -5ll);
    return 0;
}
