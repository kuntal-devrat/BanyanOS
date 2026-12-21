#pragma once
#include <cstdint>
#include <cstring>

#include "a32_cpu.h"

static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "the translator needs a little endian host");

namespace vx {
namespace a32 {

// Guest addresses are host addresses, a bad one raises SIGSEGV which the fault catcher turns into a guest fault
#define VX_RAWMEM __attribute__((no_sanitize_address)) __attribute__((no_sanitize("undefined")))

inline const void* hp(uint32_t a) { return reinterpret_cast<const void*>(static_cast<uintptr_t>(a)); }
inline void* hpw(uint32_t a) { return reinterpret_cast<void*>(static_cast<uintptr_t>(a)); }

VX_RAWMEM inline uint32_t rd32(uint32_t a) { uint32_t v; __builtin_memcpy(&v, hp(a), 4); return v; }
VX_RAWMEM inline uint32_t rd16(uint32_t a) { uint16_t v; __builtin_memcpy(&v, hp(a), 2); return v; }
VX_RAWMEM inline uint32_t rd8(uint32_t a) { return *static_cast<const volatile uint8_t*>(hp(a)); }
VX_RAWMEM inline void wr32(uint32_t a, uint32_t v) { __builtin_memcpy(hpw(a), &v, 4); }
VX_RAWMEM inline void wr16(uint32_t a, uint32_t v) { uint16_t h = static_cast<uint16_t>(v); __builtin_memcpy(hpw(a), &h, 2); }
VX_RAWMEM inline void wr8(uint32_t a, uint32_t v) { *static_cast<volatile uint8_t*>(hpw(a)) = static_cast<uint8_t>(v); }

inline uint32_t ror32(uint32_t v, uint32_t n) {
    n &= 31;
    return n ? (v >> n) | (v << (32 - n)) : v;
}

inline int32_t sext(uint32_t v, int bits) {
    uint32_t m = 1u << (bits - 1);
    return static_cast<int32_t>((v ^ m) - m);
}

inline bool condPass(const A32Regs& s, uint32_t cond) {
    switch (cond) {
        case 0: return s.z;
        case 1: return !s.z;
        case 2: return s.c;
        case 3: return !s.c;
        case 4: return s.n;
        case 5: return !s.n;
        case 6: return s.v;
        case 7: return !s.v;
        case 8: return s.c && !s.z;
        case 9: return !s.c || s.z;
        case 10: return s.n == s.v;
        case 11: return s.n != s.v;
        case 12: return !s.z && s.n == s.v;
        case 13: return s.z || s.n != s.v;
        default: return true;
    }
}

enum ShiftType : uint32_t { kLsl = 0, kLsr = 1, kAsr = 2, kRor = 3 };

// Shift by an immediate field, a zero amount means 32 for LSR and ASR and RRX for ROR
inline uint32_t shiftImm(uint32_t type, uint32_t v, uint32_t n, uint32_t cin, uint32_t* cout) {
    *cout = cin;
    switch (type) {
        case kLsl:
            if (n == 0) return v;
            *cout = (v >> (32 - n)) & 1;
            return v << n;
        case kLsr:
            if (n == 0) n = 32;
            *cout = (v >> (n - 1)) & 1;
            return n == 32 ? 0 : v >> n;
        case kAsr:
            if (n == 0) n = 32;
            *cout = (v >> (n - 1)) & 1;
            return n == 32 ? static_cast<uint32_t>(static_cast<int32_t>(v) >> 31) : static_cast<uint32_t>(static_cast<int32_t>(v) >> n);
        default:
            if (n == 0) {
                *cout = v & 1;
                return (cin << 31) | (v >> 1);
            }
            *cout = (v >> (n - 1)) & 1;
            return ror32(v, n);
    }
}

// Shift by the low byte of a register, zero leaves the value and the carry alone
inline uint32_t shiftReg(uint32_t type, uint32_t v, uint32_t n, uint32_t cin, uint32_t* cout) {
    *cout = cin;
    if (n == 0) return v;
    switch (type) {
        case kLsl:
            if (n < 32) {
                *cout = (v >> (32 - n)) & 1;
                return v << n;
            }
            *cout = n == 32 ? (v & 1) : 0;
            return 0;
        case kLsr:
            if (n < 32) {
                *cout = (v >> (n - 1)) & 1;
                return v >> n;
            }
            *cout = n == 32 ? (v >> 31) : 0;
            return 0;
        case kAsr:
            if (n < 32) {
                *cout = (v >> (n - 1)) & 1;
                return static_cast<uint32_t>(static_cast<int32_t>(v) >> n);
            }
            *cout = v >> 31;
            return static_cast<uint32_t>(static_cast<int32_t>(v) >> 31);
        default: {
            uint32_t m = n & 31;
            if (m == 0) {
                *cout = v >> 31;
                return v;
            }
            *cout = (v >> (m - 1)) & 1;
            return ror32(v, m);
        }
    }
}

inline uint32_t addCarry(uint32_t a, uint32_t b, uint32_t cin, uint32_t* c, uint32_t* v) {
    uint64_t u = static_cast<uint64_t>(a) + b + cin;
    uint32_t r = static_cast<uint32_t>(u);
    *c = static_cast<uint32_t>(u >> 32);
    *v = ((a ^ r) & (b ^ r)) >> 31;
    return r;
}

inline int32_t sat32(int64_t v, uint32_t* q) {
    if (v > INT32_MAX) {
        *q = 1;
        return INT32_MAX;
    }
    if (v < INT32_MIN) {
        *q = 1;
        return INT32_MIN;
    }
    return static_cast<int32_t>(v);
}

// Signed saturation to the given width (1 to 32 bits)
inline int32_t signedSat(int64_t v, int bits, uint32_t* q) {
    int64_t hi = (1ll << (bits - 1)) - 1, lo = -(1ll << (bits - 1));
    if (v > hi) {
        *q = 1;
        return static_cast<int32_t>(hi);
    }
    if (v < lo) {
        *q = 1;
        return static_cast<int32_t>(lo);
    }
    return static_cast<int32_t>(v);
}

// Unsigned saturation to the given width (0 to 31 bits)
inline uint32_t unsignedSat(int64_t v, int bits, uint32_t* q) {
    int64_t hi = (1ll << bits) - 1;
    if (v > hi) {
        *q = 1;
        return static_cast<uint32_t>(hi);
    }
    if (v < 0) {
        *q = 1;
        return 0;
    }
    return static_cast<uint32_t>(v);
}

inline uint32_t packCpsr(const A32Regs& s) {
    return (s.n << 31) | (s.z << 30) | (s.c << 29) | (s.v << 28) | (s.q << 27) | ((s.ge & 15) << 16) | (s.thumb << 5) | 0x10u;
}

}  // namespace a32
}  // namespace vx
