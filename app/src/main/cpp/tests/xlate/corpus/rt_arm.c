// Division helpers the ARM EABI expects from the runtime library
#include "rt.h"

__attribute__((optnone)) void* memcpy(void* d, const void* s, u32 n) {
    u8* dp = d;
    const u8* sp = s;
    while (n--) *dp++ = *sp++;
    return d;
}

__attribute__((optnone)) void* memmove(void* d, const void* s, u32 n) {
    u8* dp = d;
    const u8* sp = s;
    if (dp < sp) {
        while (n--) *dp++ = *sp++;
    } else {
        dp += n;
        sp += n;
        while (n--) *--dp = *--sp;
    }
    return d;
}

__attribute__((optnone)) void* memset(void* d, int c, u32 n) {
    u8* dp = d;
    while (n--) *dp++ = (u8)c;
    return d;
}

__attribute__((optnone)) int memcmp(const void* a, const void* b, u32 n) {
    const u8* x = a;
    const u8* y = b;
    for (; n; --n, ++x, ++y) {
        if (*x != *y) return *x - *y;
    }
    return 0;
}

__attribute__((optnone)) u64 rt_udivmod64(u64 n, u64 d, u64* rem) {
    u64 q = 0, r = 0;
    if (d != 0) {
        for (int i = 63; i >= 0; --i) {
            r = (r << 1) | ((n >> i) & 1);
            if (r >= d) {
                r -= d;
                q |= 1ull << i;
            }
        }
    }
    *rem = r;
    return q;
}

u64 rt_ldivmod(s64 n, s64 d, s64* rem) {
    int neg = (n < 0) != (d < 0), nneg = n < 0;
    u64 r;
    u64 q = rt_udivmod64(n < 0 ? (u64)0 - (u64)n : (u64)n, d < 0 ? (u64)0 - (u64)d : (u64)d, &r);
    if (neg) q = (u64)0 - q;
    if (nneg) r = (u64)0 - r;
    *rem = (s64)r;
    return q;
}

__attribute__((optnone)) u32 rt_udivmod32(u32 n, u32 d, u32* rem) {
    u32 q = 0, r = 0;
    if (d != 0) {
        for (int i = 31; i >= 0; --i) {
            r = (r << 1) | ((n >> i) & 1);
            if (r >= d) {
                r -= d;
                q |= 1u << i;
            }
        }
    }
    *rem = r;
    return q;
}

s32 rt_idivmod(s32 n, s32 d, s32* rem) {
    int neg = (n < 0) != (d < 0), nneg = n < 0;
    u32 r;
    u32 q = rt_udivmod32(n < 0 ? 0u - (u32)n : (u32)n, d < 0 ? 0u - (u32)d : (u32)d, &r);
    if (neg) q = 0u - q;
    if (nneg) r = 0u - r;
    *rem = (s32)r;
    return (s32)q;
}

u32 __aeabi_uidiv(u32 n, u32 d) {
    u32 r;
    return rt_udivmod32(n, d, &r);
}

s32 __aeabi_idiv(s32 n, s32 d) {
    s32 r;
    return rt_idivmod(n, d, &r);
}

// The remainder comes back in r2:r3 or r1, which a C return value cannot express
__asm__(
    ".text\n.arm\n"
    ".global __aeabi_uldivmod\n__aeabi_uldivmod:\n"
    "  push {r4, lr}\n  sub sp, sp, #16\n  add r4, sp, #8\n  str r4, [sp]\n"
    "  bl rt_udivmod64\n  ldrd r2, r3, [sp, #8]\n  add sp, sp, #16\n  pop {r4, pc}\n"
    ".global __aeabi_ldivmod\n__aeabi_ldivmod:\n"
    "  push {r4, lr}\n  sub sp, sp, #16\n  add r4, sp, #8\n  str r4, [sp]\n"
    "  bl rt_ldivmod\n  ldrd r2, r3, [sp, #8]\n  add sp, sp, #16\n  pop {r4, pc}\n"
    ".global __aeabi_uidivmod\n__aeabi_uidivmod:\n"
    "  push {lr}\n  sub sp, sp, #8\n  mov r2, sp\n  bl rt_udivmod32\n  ldr r1, [sp]\n  add sp, sp, #8\n  pop {pc}\n"
    ".global __aeabi_idivmod\n__aeabi_idivmod:\n"
    "  push {lr}\n  sub sp, sp, #8\n  mov r2, sp\n  bl rt_idivmod\n  ldr r1, [sp]\n  add sp, sp, #8\n  pop {pc}\n");
