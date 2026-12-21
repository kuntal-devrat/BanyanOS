#include "rt.h"

static u32 seed = 1;
static u32 rnd(void) {
    seed = seed * 1664525u + 1013904223u;
    return seed >> 8;
}

#define N 4000
static s32 a[N], b[N], tmp[N];

static void heapify(s32* v, int n, int i) {
    for (;;) {
        int l = 2 * i + 1, r = l + 1, m = i;
        if (l < n && v[l] > v[m]) m = l;
        if (r < n && v[r] > v[m]) m = r;
        if (m == i) return;
        s32 t = v[i];
        v[i] = v[m];
        v[m] = t;
        i = m;
    }
}

static void heapsort(s32* v, int n) {
    for (int i = n / 2 - 1; i >= 0; --i) heapify(v, n, i);
    for (int i = n - 1; i > 0; --i) {
        s32 t = v[0];
        v[0] = v[i];
        v[i] = t;
        heapify(v, i, 0);
    }
}

static void quicksort(s32* v, int lo, int hi) {
    while (lo < hi) {
        s32 p = v[(lo + hi) / 2];
        int i = lo, j = hi;
        while (i <= j) {
            while (v[i] < p) ++i;
            while (v[j] > p) --j;
            if (i <= j) {
                s32 t = v[i];
                v[i++] = v[j];
                v[j--] = t;
            }
        }
        if (j - lo < hi - i) {
            quicksort(v, lo, j);
            lo = i;
        } else {
            quicksort(v, i, hi);
            hi = j;
        }
    }
}

static void mergesort(s32* v, int n) {
    for (int w = 1; w < n; w *= 2) {
        for (int i = 0; i < n; i += 2 * w) {
            int m = i + w < n ? i + w : n, e = i + 2 * w < n ? i + 2 * w : n, x = i, y = m, k = i;
            while (x < m && y < e) tmp[k++] = v[x] <= v[y] ? v[x++] : v[y++];
            while (x < m) tmp[k++] = v[x++];
            while (y < e) tmp[k++] = v[y++];
        }
        for (int i = 0; i < n; ++i) v[i] = tmp[i];
    }
}

typedef int (*cmpfn)(const void*, const void*);

static void isort(void* base, int n, int sz, cmpfn cmp) {
    u8* p = base;
    u8 t[16];
    for (int i = 1; i < n; ++i) {
        for (int k = 0; k < sz; ++k) t[k] = p[i * sz + k];
        int j = i - 1;
        while (j >= 0 && cmp(p + j * sz, t) > 0) {
            for (int k = 0; k < sz; ++k) p[(j + 1) * sz + k] = p[j * sz + k];
            --j;
        }
        for (int k = 0; k < sz; ++k) p[(j + 1) * sz + k] = t[k];
    }
}

static int cmpDesc(const void* x, const void* y) { return *(const s32*)y - *(const s32*)x; }

struct rec {
    u32 key;
    s16 tag;
    u8 flag;
};

static int cmpRec(const void* x, const void* y) {
    const struct rec* p = x;
    const struct rec* q = y;
    if (p->key != q->key) return p->key < q->key ? -1 : 1;
    return p->tag - q->tag;
}

static u32 checksum(const s32* v, int n) {
    u32 h = 0;
    for (int i = 0; i < n; ++i) h = h * 31 + (u32)v[i];
    return h;
}

static int sorted(const s32* v, int n) {
    for (int i = 1; i < n; ++i) {
        if (v[i - 1] > v[i]) return 0;
    }
    return 1;
}

int main(void) {
    for (int i = 0; i < N; ++i) a[i] = (s32)rnd() - 4000000;
    for (int i = 0; i < N; ++i) b[i] = a[i];
    rt_printf("input %08x\n", checksum(a, N));
    heapsort(a, N);
    rt_printf("heap %08x %d\n", checksum(a, N), sorted(a, N));
    for (int i = 0; i < N; ++i) a[i] = b[i];
    quicksort(a, 0, N - 1);
    rt_printf("quick %08x %d\n", checksum(a, N), sorted(a, N));
    for (int i = 0; i < N; ++i) a[i] = b[i];
    mergesort(a, N);
    rt_printf("merge %08x %d\n", checksum(a, N), sorted(a, N));
    isort(b, 300, 4, cmpDesc);
    rt_printf("insertion desc %d %d %d\n", b[0], b[1], b[299]);
    static struct rec recs[200];
    for (int i = 0; i < 200; ++i) recs[i].key = rnd() % 20, recs[i].tag = (s16)(rnd() - 3000), recs[i].flag = (u8)i;
    isort(recs, 200, sizeof(struct rec), cmpRec);
    u32 h = 0;
    for (int i = 0; i < 200; ++i) h = h * 131 + recs[i].key * 7 + (u32)recs[i].tag + recs[i].flag;
    rt_printf("records %08x first %u/%d last %u/%d\n", h, recs[0].key, recs[0].tag, recs[199].key, recs[199].tag);
    return 0;
}
