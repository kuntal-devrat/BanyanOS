#include "rt.h"

static volatile s32 w;
static volatile s16 h;
static volatile s8 c;
static volatile s64 q;

int main(void) {
    s32 acc = 0;
    for (int i = 0; i < 100; ++i) {
        acc += __atomic_fetch_add(&w, i, __ATOMIC_SEQ_CST);
        acc ^= __atomic_exchange_n(&w, i * 3, __ATOMIC_ACQ_REL);
        s32 e = i * 3;
        acc += __atomic_compare_exchange_n(&w, &e, i, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
        e = -1;
        acc += __atomic_compare_exchange_n(&w, &e, 99, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST) * 100 + e;
        acc += __atomic_fetch_or(&w, 1 << (i & 15), __ATOMIC_RELAXED);
        acc += __atomic_fetch_and(&w, ~(1 << ((i * 5) & 15)), __ATOMIC_RELAXED);
        acc += __atomic_fetch_xor(&w, i, __ATOMIC_RELEASE);
        acc += __atomic_fetch_sub(&w, 3, __ATOMIC_ACQUIRE);
        s16 old = __atomic_fetch_add(&h, (s16)(i * 11), __ATOMIC_SEQ_CST);
        acc += old + h;
        acc += __atomic_fetch_add(&c, (s8)(i * 7), __ATOMIC_SEQ_CST);
        acc ^= __atomic_exchange_n(&c, (s8)i, __ATOMIC_SEQ_CST);
        q = __atomic_fetch_add(&q, (s64)i << 33, __ATOMIC_SEQ_CST) + q;
        s64 qe = q;
        acc += __atomic_compare_exchange_n(&q, &qe, qe * 3, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
        acc += (s32)__atomic_load_n(&q, __ATOMIC_SEQ_CST);
        __atomic_store_n(&w, w + 1, __ATOMIC_SEQ_CST);
        acc += __sync_fetch_and_add(&w, 2) + __sync_val_compare_and_swap(&w, 5, 6) + __sync_bool_compare_and_swap(&w, 7, 8);
        __sync_synchronize();
    }
    rt_printf("atomic %d %d %d %d %lld\n", acc, w, h, c, q);
    return 0;
}
