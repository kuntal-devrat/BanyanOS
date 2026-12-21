typedef unsigned u32;
typedef long long s64;

int fx_add3(int a, int b, int c) { return a + b + c; }

s64 fx_mix(int a, s64 b, short c, char d, s64 e) { return a + b * 3 + c * 5 + d * 7 + e * 11; }

int fx_many(int a, int b, int c, int d, int e, int f, int g, int h, int i, int j) {
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 9 * i + 10 * j;
}

s64 fx_ret64(u32 a, u32 b) { return ((s64)a << 32) | b; }

int fx_call_cb(int (*cb)(int, int), int x) { return cb(x, x + 1) * 2; }

s64 fx_call_cb64(s64 (*cb)(s64, int, s64), s64 a, int b, s64 c) { return cb(a, b, c) + 1; }

u32 fx_tls(void) {
    u32 v;
    __asm__ volatile("mrc p15, 0, %0, c13, c0, 3" : "=r"(v));
    return v;
}

int fx_kuser_cas(volatile int* p, int oldv, int newv) {
    int (*cas)(int, int, volatile int*) = (int (*)(int, int, volatile int*))0xffff0fc0;
    return cas(oldv, newv, p);
}

u32 fx_kuser_tls(void) {
    u32 (*get)(void) = (u32(*)(void))0xffff0fe0;
    return get();
}

int fx_load(volatile int* p) { return *p; }

void fx_undef(void) { __asm__ volatile(".inst 0xe7f000f0"); }

void fx_spin(void) {
    for (;;) {
    }
}

long fx_svc(long nr, long a, long b, long c) {
    register long r7 __asm__("r7") = nr;
    register long r0 __asm__("r0") = a;
    register long r1 __asm__("r1") = b;
    register long r2 __asm__("r2") = c;
    __asm__ volatile("svc 0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2) : "memory");
    return r0;
}

long fx_svc_imm(void) {
    register long r0 __asm__("r0") = 0;
    __asm__ volatile("svc 5" : "+r"(r0) : : "memory");
    return r0;
}

static volatile u32 smcBuf[4];

int fx_smc(int v, int flush) {
    smcBuf[0] = 0xe3a00000u | (u32)v;
    smcBuf[1] = 0xe12fff1eu;
    if (flush) fx_svc(0xF0002, (long)smcBuf, (long)smcBuf + 16, 0);
    return ((int (*)(void))smcBuf)();
}

u32 fx_regs(u32 a) {
    register u32 r4 __asm__("r4") = 0x44444444;
    register u32 r5 __asm__("r5") = 0x55555555;
    __asm__ volatile("" : "+r"(r4), "+r"(r5));
    return a + r4 + r5;
}

