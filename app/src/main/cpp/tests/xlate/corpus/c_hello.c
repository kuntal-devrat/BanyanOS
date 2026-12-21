#include "rt.h"

struct big {
    int a[9];
    long long b;
};

static struct big make(int seed) {
    struct big r;
    for (int i = 0; i < 9; ++i) r.a[i] = seed * (i + 1);
    r.b = (long long)seed << 33;
    return r;
}

static long long sum(struct big v, int x, long long y, short z, char c) {
    long long t = v.b + x + y + z + c;
    for (int i = 0; i < 9; ++i) t += v.a[i];
    return t;
}

int main(void) {
    rt_printf("hello from the corpus\n");
    rt_printf("%d %u %x %X %c %s %%\n", -42, 42u, 0xbeefu, 0xbeefu, 'z', "str");
    rt_printf("%lld %llu %llx\n", -1234567890123ll, 18446744073709551615ull, 0x123456789abcdefull);
    rt_printf("[%5d] [%05d] [%-3d]\n", 42, 42, 7);
    struct big b = make(3);
    rt_printf("%lld\n", sum(b, 1, 2ll << 40, -5, 'a'));
    return 3;
}
