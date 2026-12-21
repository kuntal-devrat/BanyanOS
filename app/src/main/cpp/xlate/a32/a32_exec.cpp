#include <sched.h>

#include <cstdint>

#include "a32_cpu.h"
#include "a32_ops.h"

namespace vx {

using namespace a32;

void a32Interwork(A32Regs& s, uint32_t target) {
    if (target & 1) {
        s.thumb = 1;
        s.r[15] = target & ~1u;
    } else {
        s.thumb = 0;
        s.r[15] = target & ~3u;
    }
}

namespace {

inline uint32_t R(const A32Regs& s, uint32_t n) { return n == 15 ? s.curPc + 8 : s.r[n]; }

inline void setNZ(A32Regs& s, uint32_t r) {
    s.n = r >> 31;
    s.z = r == 0;
}

// Result written to a register that may be the program counter, with interworking
inline void writeAluPc(A32Regs& s, uint32_t rd, uint32_t v) {
    if (rd == 15) a32Interwork(s, v);
    else s.r[rd] = v;
}

Exec execDataProc(A32Regs& s, uint32_t insn) {
    uint32_t opcode = (insn >> 21) & 15;
    bool setFlags = (insn >> 20) & 1;
    uint32_t rn = (insn >> 16) & 15, rd = (insn >> 12) & 15;
    uint32_t op2, sc = s.c;
    if (insn & (1u << 25)) {
        uint32_t rot = ((insn >> 8) & 15) * 2;
        op2 = ror32(insn & 0xff, rot);
        if (rot) sc = op2 >> 31;
    } else {
        uint32_t rm = R(s, insn & 15), type = (insn >> 5) & 3;
        if (insn & 0x10) op2 = shiftReg(type, rm, R(s, (insn >> 8) & 15) & 0xff, s.c, &sc);
        else op2 = shiftImm(type, rm, (insn >> 7) & 31, s.c, &sc);
    }
    uint32_t a = R(s, rn), res = 0, c = 0, v = 0;
    bool arith = false, write = true;
    switch (opcode) {
        case 0: res = a & op2; break;
        case 1: res = a ^ op2; break;
        case 2: res = addCarry(a, ~op2, 1, &c, &v); arith = true; break;
        case 3: res = addCarry(~a, op2, 1, &c, &v); arith = true; break;
        case 4: res = addCarry(a, op2, 0, &c, &v); arith = true; break;
        case 5: res = addCarry(a, op2, s.c, &c, &v); arith = true; break;
        case 6: res = addCarry(a, ~op2, s.c, &c, &v); arith = true; break;
        case 7: res = addCarry(~a, op2, s.c, &c, &v); arith = true; break;
        case 8: res = a & op2; write = false; break;
        case 9: res = a ^ op2; write = false; break;
        case 10: res = addCarry(a, ~op2, 1, &c, &v); arith = true; write = false; break;
        case 11: res = addCarry(a, op2, 0, &c, &v); arith = true; write = false; break;
        case 12: res = a | op2; break;
        case 13: res = op2; break;
        case 14: res = a & ~op2; break;
        default: res = ~op2; break;
    }
    if (write && rd == 15 && setFlags) return Exec::Undef;
    if (setFlags) {
        setNZ(s, res);
        if (arith) {
            s.c = c;
            s.v = v;
        } else {
            s.c = sc;
        }
    }
    if (write) writeAluPc(s, rd, res);
    return Exec::Ok;
}

inline void atomicFence() { __atomic_thread_fence(__ATOMIC_SEQ_CST); }

template <typename T>
inline T loadAcq(uint32_t a) {
    return __atomic_load_n(static_cast<T*>(hpw(a)), __ATOMIC_SEQ_CST);
}

// Exclusive monitor emulated with a compare and swap against the value seen by the load
template <typename T>
inline bool storeExcl(A32Regs& s, uint32_t a, T val) {
    bool ok = false;
    if (s.exSize == sizeof(T) && s.exAddr == a) {
        T expected = static_cast<T>(s.exVal);
        ok = __atomic_compare_exchange_n(static_cast<T*>(hpw(a)), &expected, val, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    }
    s.exSize = 0;
    return ok;
}

inline uint64_t pairVal(const A32Regs& s, uint32_t t) { return static_cast<uint64_t>(s.r[t]) | (static_cast<uint64_t>(s.r[t + 1]) << 32); }

inline uint64_t splitVal(const A32Regs& s, uint32_t lo, uint32_t hi) { return static_cast<uint64_t>(s.r[lo]) | (static_cast<uint64_t>(s.r[hi]) << 32); }

Exec execSync(A32Context& x, uint32_t insn) {
    A32Regs& s = x.st;
    uint32_t op = (insn >> 20) & 15, rn = (insn >> 16) & 15, rt = (insn >> 12) & 15, rm = insn & 15;
    if (rn == 15) return Exec::Undef;
    uint32_t a = s.r[rn];
    switch (op) {
        case 0:
        case 4: {
            if (rt == 15 || rm == 15) return Exec::Undef;
            if (op == 0) {
                if (a & 3) {
                    s.faultAddr = a;
                    return Exec::Align;
                }
                s.r[rt] = __atomic_exchange_n(static_cast<uint32_t*>(hpw(a)), s.r[rm], __ATOMIC_SEQ_CST);
            } else {
                s.r[rt] = __atomic_exchange_n(static_cast<uint8_t*>(hpw(a)), static_cast<uint8_t>(s.r[rm]), __ATOMIC_SEQ_CST);
            }
            return Exec::Ok;
        }
        case 8:
        case 10:
        case 12:
        case 14: {
            uint32_t rd = rt, t = rm;
            bool dbl = op == 10;
            if (rd == 15 || t == 15 || rd == rn || rd == t || (dbl && ((t & 1) || t == 14 || rd == t + 1))) return Exec::Undef;
            uint32_t size = op == 8 ? 4 : op == 10 ? 8 : op == 12 ? 1 : 2;
            if (a & (size - 1)) {
                s.faultAddr = a;
                return Exec::Align;
            }
            bool ok;
            if (size == 4) ok = storeExcl<uint32_t>(s, a, s.r[t]);
            else if (size == 8) ok = storeExcl<uint64_t>(s, a, pairVal(s, t));
            else if (size == 1) ok = storeExcl<uint8_t>(s, a, static_cast<uint8_t>(s.r[t]));
            else ok = storeExcl<uint16_t>(s, a, static_cast<uint16_t>(s.r[t]));
            s.r[rd] = ok ? 0 : 1;
            return Exec::Ok;
        }
        case 9:
        case 11:
        case 13:
        case 15: {
            bool dbl = op == 11;
            if (rt == 15 || (dbl && ((rt & 1) || rt == 14))) return Exec::Undef;
            uint32_t size = op == 9 ? 4 : op == 11 ? 8 : op == 13 ? 1 : 2;
            if (a & (size - 1)) {
                s.faultAddr = a;
                return Exec::Align;
            }
            uint64_t v;
            if (size == 4) v = loadAcq<uint32_t>(a);
            else if (size == 8) v = loadAcq<uint64_t>(a);
            else if (size == 1) v = loadAcq<uint8_t>(a);
            else v = loadAcq<uint16_t>(a);
            s.exAddr = a;
            s.exSize = size;
            s.exVal = v;
            s.r[rt] = static_cast<uint32_t>(v);
            if (dbl) s.r[rt + 1] = static_cast<uint32_t>(v >> 32);
            return Exec::Ok;
        }
        default: return Exec::Undef;
    }
}

Exec execMultiply(A32Regs& s, uint32_t insn) {
    uint32_t op = (insn >> 20) & 15;
    uint32_t hi = (insn >> 16) & 15, lo = (insn >> 12) & 15, rs = R(s, (insn >> 8) & 15), rm = R(s, insn & 15);
    if (hi == 15 || lo == 15 || ((insn >> 8) & 15) == 15 || (insn & 15) == 15) return Exec::Undef;
    bool setFlags = op & 1;
    switch (op) {
        case 0:
        case 1:
        case 2:
        case 3: {
            uint32_t r = rm * rs;
            if (op >= 2) r += s.r[lo];
            if (setFlags) setNZ(s, r);
            s.r[hi] = r;
            return Exec::Ok;
        }
        case 4: {
            if (hi == lo) return Exec::Undef;
            uint64_t r = static_cast<uint64_t>(rm) * rs + s.r[lo] + s.r[hi];
            s.r[lo] = static_cast<uint32_t>(r);
            s.r[hi] = static_cast<uint32_t>(r >> 32);
            return Exec::Ok;
        }
        case 6: {
            s.r[hi] = s.r[lo] - rm * rs;
            return Exec::Ok;
        }
        case 8: case 9: case 10: case 11: case 12: case 13: case 14: case 15: {
            if (hi == lo) return Exec::Undef;
            bool isSigned = op >= 12, acc = (op & 2) != 0;
            uint64_t r = isSigned ? static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(rm)) * static_cast<int32_t>(rs))
                                  : static_cast<uint64_t>(rm) * rs;
            if (acc) r += splitVal(s, lo, hi);
            s.r[lo] = static_cast<uint32_t>(r);
            s.r[hi] = static_cast<uint32_t>(r >> 32);
            if (setFlags) {
                s.n = static_cast<uint32_t>(r >> 63);
                s.z = r == 0;
            }
            return Exec::Ok;
        }
        default: return Exec::Undef;
    }
}

// Load and store of halfwords, signed bytes and doublewords
Exec execExtraLs(A32Regs& s, uint32_t insn) {
    uint32_t p = (insn >> 24) & 1, u = (insn >> 23) & 1, immForm = (insn >> 22) & 1, w = (insn >> 21) & 1, l = (insn >> 20) & 1;
    uint32_t sh = (insn >> 5) & 3, rn = (insn >> 16) & 15, rt = (insn >> 12) & 15, rm = insn & 15;
    uint32_t off = immForm ? (((insn >> 4) & 0xf0) | (insn & 15)) : R(s, rm);
    if (!immForm && rm == 15) return Exec::Undef;
    uint32_t base = R(s, rn);
    uint32_t offAddr = u ? base + off : base - off;
    uint32_t addr = p ? offAddr : base;
    bool wback = !p || w;
    if (wback && (rn == 15 || (rn == rt && (l || sh >= 2)) || (!l && sh >= 2 && rn == rt + 1))) return Exec::Undef;
    if (sh == 1) {
        if (l) {
            uint32_t v = rd16(addr);
            if (wback) s.r[rn] = offAddr;
            if (rt == 15) return Exec::Undef;
            s.r[rt] = v;
        } else {
            if (rt == 15) return Exec::Undef;
            wr16(addr, s.r[rt]);
            if (wback) s.r[rn] = offAddr;
        }
        return Exec::Ok;
    }
    if (l) {
        if (sh == 2 || sh == 3) {
            uint32_t v = sh == 2 ? static_cast<uint32_t>(sext(rd8(addr), 8)) : static_cast<uint32_t>(sext(rd16(addr), 16));
            if (wback) s.r[rn] = offAddr;
            if (rt == 15) return Exec::Undef;
            s.r[rt] = v;
            return Exec::Ok;
        }
        return Exec::Undef;
    }
    // LDRD (sh 2, store bit clear) and STRD (sh 3)
    if ((rt & 1) || rt == 14) return Exec::Undef;
    if (sh == 2) {
        uint32_t v0 = rd32(addr), v1 = rd32(addr + 4);
        if (wback) s.r[rn] = offAddr;
        s.r[rt] = v0;
        s.r[rt + 1] = v1;
    } else {
        uint32_t v0 = R(s, rt), v1 = R(s, rt + 1);
        wr32(addr, v0);
        wr32(addr + 4, v1);
        if (wback) s.r[rn] = offAddr;
    }
    return Exec::Ok;
}

Exec execLoadStore(A32Regs& s, uint32_t insn) {
    uint32_t reg = (insn >> 25) & 1, p = (insn >> 24) & 1, u = (insn >> 23) & 1, b = (insn >> 22) & 1, w = (insn >> 21) & 1,
             l = (insn >> 20) & 1;
    uint32_t rn = (insn >> 16) & 15, rt = (insn >> 12) & 15;
    uint32_t off;
    if (reg) {
        if (insn & 0x10) return Exec::Undef;
        uint32_t rm = insn & 15, c;
        if (rm == 15) return Exec::Undef;
        off = shiftImm((insn >> 5) & 3, s.r[rm], (insn >> 7) & 31, s.c, &c);
    } else {
        off = insn & 0xfff;
    }
    uint32_t base = R(s, rn);
    uint32_t offAddr = u ? base + off : base - off;
    uint32_t addr = p ? offAddr : base;
    bool wback = !p || w;
    if (wback && (rn == 15 || (rn == rt && l))) return Exec::Undef;
    if (l) {
        uint32_t v = b ? rd8(addr) : rd32(addr);
        if (wback) s.r[rn] = offAddr;
        if (rt == 15) {
            if (b) return Exec::Undef;
            a32Interwork(s, v);
        } else {
            s.r[rt] = v;
        }
    } else {
        uint32_t v = R(s, rt);
        if (b) wr8(addr, v);
        else wr32(addr, v);
        if (wback) s.r[rn] = offAddr;
    }
    return Exec::Ok;
}

Exec execBlock(A32Regs& s, uint32_t insn) {
    uint32_t p = (insn >> 24) & 1, u = (insn >> 23) & 1, sBit = (insn >> 22) & 1, w = (insn >> 21) & 1, l = (insn >> 20) & 1;
    uint32_t rn = (insn >> 16) & 15, list = insn & 0xffff;
    if (list == 0 || rn == 15 || sBit) return Exec::Undef;
    uint32_t n = static_cast<uint32_t>(__builtin_popcount(list));
    uint32_t base = s.r[rn];
    uint32_t addr = u ? (p ? base + 4 : base) : (p ? base - 4 * n : base - 4 * n + 4);
    uint32_t wb = u ? base + 4 * n : base - 4 * n;
    if (l) {
        uint32_t vals[16];
        uint32_t a = addr;
        for (uint32_t i = 0; i < 16; ++i) {
            if (!(list & (1u << i))) continue;
            vals[i] = rd32(a);
            a += 4;
        }
        if (w && !(list & (1u << rn))) s.r[rn] = wb;
        for (uint32_t i = 0; i < 15; ++i) {
            if (list & (1u << i)) s.r[i] = vals[i];
        }
        if (list & 0x8000) a32Interwork(s, vals[15]);
    } else {
        uint32_t a = addr;
        for (uint32_t i = 0; i < 16; ++i) {
            if (!(list & (1u << i))) continue;
            wr32(a, i == 15 ? s.curPc + 8 : s.r[i]);
            a += 4;
        }
        if (w) s.r[rn] = wb;
    }
    return Exec::Ok;
}

inline int16_t half(uint32_t v, uint32_t top) { return static_cast<int16_t>(top ? v >> 16 : v); }

Exec execHalfMul(A32Regs& s, uint32_t insn) {
    uint32_t op = (insn >> 21) & 3, x = (insn >> 5) & 1, y = (insn >> 6) & 1;
    uint32_t rd = (insn >> 16) & 15, ra = (insn >> 12) & 15, rm = R(s, (insn >> 8) & 15), rn = R(s, insn & 15);
    if (rd == 15 || ((insn >> 8) & 15) == 15 || (insn & 15) == 15) return Exec::Undef;
    switch (op) {
        case 0: {
            int64_t r = static_cast<int64_t>(half(rn, x)) * half(rm, y) + static_cast<int32_t>(R(s, ra));
            if (r != static_cast<int32_t>(r)) s.q = 1;
            s.r[rd] = static_cast<uint32_t>(r);
            return Exec::Ok;
        }
        case 1: {
            int64_t prod = (static_cast<int64_t>(static_cast<int32_t>(rn)) * half(rm, y)) >> 16;
            if (x) {
                s.r[rd] = static_cast<uint32_t>(prod);
            } else {
                int64_t r = prod + static_cast<int32_t>(R(s, ra));
                if (r != static_cast<int32_t>(r)) s.q = 1;
                s.r[rd] = static_cast<uint32_t>(r);
            }
            return Exec::Ok;
        }
        case 2: {
            uint32_t hiR = rd, loR = ra;
            if (hiR == loR || loR == 15) return Exec::Undef;
            uint64_t r = static_cast<uint64_t>(static_cast<int64_t>(half(rn, x)) * half(rm, y)) + splitVal(s, loR, hiR);
            s.r[loR] = static_cast<uint32_t>(r);
            s.r[hiR] = static_cast<uint32_t>(r >> 32);
            return Exec::Ok;
        }
        default: {
            s.r[rd] = static_cast<uint32_t>(static_cast<int32_t>(half(rn, x)) * half(rm, y));
            return Exec::Ok;
        }
    }
}

Exec execMisc(A32Regs& s, uint32_t insn) {
    uint32_t op1 = (insn >> 21) & 3;
    if (insn & 0x80) return execHalfMul(s, insn);
    uint32_t op = (insn >> 4) & 7, rd = (insn >> 12) & 15, rm = insn & 15;
    switch (op) {
        case 0:
            if (op1 & 1) {
                if (insn & (1u << 22)) return Exec::Undef;
                uint32_t mask = (insn >> 16) & 15, v = R(s, rm);
                if (mask & 8) {
                    s.n = v >> 31;
                    s.z = (v >> 30) & 1;
                    s.c = (v >> 29) & 1;
                    s.v = (v >> 28) & 1;
                    s.q = (v >> 27) & 1;
                }
                if (mask & 4) s.ge = (v >> 16) & 15;
                return Exec::Ok;
            }
            if (insn & (1u << 22)) return Exec::Undef;
            if (rd == 15) return Exec::Undef;
            s.r[rd] = packCpsr(s);
            return Exec::Ok;
        case 1:
            if (op1 == 1) {
                a32Interwork(s, R(s, rm));
                return Exec::Ok;
            }
            if (op1 == 3) {
                if (rd == 15) return Exec::Undef;
                uint32_t v = R(s, rm);
                s.r[rd] = v ? static_cast<uint32_t>(__builtin_clz(v)) : 32;
                return Exec::Ok;
            }
            return Exec::Undef;
        case 2:
            if (op1 == 1) {
                a32Interwork(s, R(s, rm));
                return Exec::Ok;
            }
            return Exec::Undef;
        case 3:
            if (op1 == 1) {
                uint32_t target = R(s, rm);
                s.r[14] = s.curPc + 4;
                a32Interwork(s, target);
                return Exec::Ok;
            }
            return Exec::Undef;
        case 5: {
            uint32_t rn = (insn >> 16) & 15;
            if (rd == 15 || rn == 15 || rm == 15) return Exec::Undef;
            int64_t a = static_cast<int32_t>(s.r[rm]), b = static_cast<int32_t>(s.r[rn]);
            if (op1 & 2) b = sat32(b * 2, &s.q);
            int64_t r = (op1 & 1) ? a - b : a + b;
            s.r[rd] = static_cast<uint32_t>(sat32(r, &s.q));
            return Exec::Ok;
        }
        case 7:
            if (op1 == 1) return Exec::Bkpt;
            return Exec::Undef;
        default: return Exec::Undef;
    }
}

// Parallel add and subtract on halfwords or bytes, kind 1 S, 2 Q, 3 SH, 5 U, 6 UQ, 7 UH
bool parallelOp(uint32_t kind, uint32_t op, uint32_t a, uint32_t b, uint32_t* out, uint32_t* ge) {
    bool isSigned = kind <= 3;
    bool wide = op <= 3;
    int lanes = wide ? 2 : 4, bits = wide ? 16 : 8;
    uint32_t mask = wide ? 0xffff : 0xff;
    uint32_t res = 0, g = 0;
    for (int i = 0; i < lanes; ++i) {
        int sh = i * bits;
        int32_t x, y;
        // Lane pairing for the exchange forms
        int j = i;
        bool sub;
        if (wide) {
            if (op == 1) {
                j = 1 - i;
                sub = i == 0;
            } else if (op == 2) {
                j = 1 - i;
                sub = i == 1;
            } else {
                sub = op == 3;
            }
        } else {
            sub = op == 7;
        }
        uint32_t ra = (a >> sh) & mask, rb = (b >> (j * bits)) & mask;
        if (isSigned) {
            x = sext(ra, bits);
            y = sext(rb, bits);
        } else {
            x = static_cast<int32_t>(ra);
            y = static_cast<int32_t>(rb);
        }
        int32_t sum = sub ? x - y : x + y;
        uint32_t lane;
        uint32_t qd = 0;
        switch (kind) {
            case 1:
            case 5:
                lane = static_cast<uint32_t>(sum) & mask;
                {
                    bool bit = isSigned ? sum >= 0 : (sub ? sum >= 0 : sum > static_cast<int32_t>(mask));
                    if (bit) g |= wide ? (3u << (i * 2)) : (1u << i);
                }
                break;
            case 2: lane = static_cast<uint32_t>(signedSat(sum, bits, &qd)) & mask; break;
            case 6: lane = unsignedSat(sum, bits, &qd) & mask; break;
            default: lane = static_cast<uint32_t>(sum >> 1) & mask; break;
        }
        res |= lane << sh;
    }
    *out = res;
    *ge = g;
    return true;
}

inline uint32_t rev32(uint32_t v) { return __builtin_bswap32(v); }

inline uint32_t rbit32(uint32_t v) {
    v = ((v >> 1) & 0x55555555u) | ((v & 0x55555555u) << 1);
    v = ((v >> 2) & 0x33333333u) | ((v & 0x33333333u) << 2);
    v = ((v >> 4) & 0x0f0f0f0fu) | ((v & 0x0f0f0f0fu) << 4);
    return __builtin_bswap32(v);
}

Exec execMedia(A32Regs& s, uint32_t insn) {
    uint32_t op1 = (insn >> 20) & 31, op2 = (insn >> 5) & 7;
    uint32_t rd = (insn >> 12) & 15, rm = (insn >> 8) & 15, rnHi = (insn >> 16) & 15;
    if (op1 >= 1 && op1 <= 7 && op1 != 4) {
        if (op2 == 5 || op2 == 6) return Exec::Undef;
        uint32_t dst = rd, a = s.r[rnHi], b = s.r[insn & 15];
        if (dst == 15 || rnHi == 15 || (insn & 15) == 15) return Exec::Undef;
        uint32_t res, ge;
        parallelOp(op1 & 7, op2 == 7 ? 7 : op2, a, b, &res, &ge);
        s.r[dst] = res;
        if (op1 == 1 || op1 == 5) s.ge = ge;
        return Exec::Ok;
    }
    switch (op1) {
        case 8:
            if (!(op2 & 1)) {
                uint32_t d = rd, n = s.r[rnHi], m = s.r[insn & 15], imm = (insn >> 7) & 31;
                if (d == 15 || rnHi == 15 || (insn & 15) == 15) return Exec::Undef;
                uint32_t c;
                if (op2 & 2) {
                    uint32_t sh = shiftImm(kAsr, m, imm, 0, &c);
                    s.r[d] = (n & 0xffff0000u) | (sh & 0xffff);
                } else {
                    uint32_t sh = shiftImm(kLsl, m, imm, 0, &c);
                    s.r[d] = (n & 0xffff) | (sh & 0xffff0000u);
                }
                return Exec::Ok;
            }
            if (op2 == 3) {
                uint32_t m = ror32(s.r[insn & 15], ((insn >> 10) & 3) * 8), a = rnHi == 15 ? 0 : s.r[rnHi];
                if (rd == 15 || (insn & 15) == 15) return Exec::Undef;
                uint32_t lo = static_cast<uint32_t>(sext(m & 0xff, 8)) + (a & 0xffff);
                uint32_t hi = static_cast<uint32_t>(sext((m >> 16) & 0xff, 8)) + (a >> 16);
                s.r[rd] = (lo & 0xffff) | (hi << 16);
                return Exec::Ok;
            }
            if (op2 == 5) {
                if (rd == 15 || rnHi == 15 || (insn & 15) == 15) return Exec::Undef;
                uint32_t a = s.r[rnHi], b = s.r[insn & 15], r = 0;
                for (int i = 0; i < 4; ++i) r |= (((s.ge >> i) & 1) ? a : b) & (0xffu << (i * 8));
                s.r[rd] = r;
                return Exec::Ok;
            }
            return Exec::Undef;
        case 10:
        case 11:
        case 14:
        case 15: {
            bool uns = op1 >= 14;
            if (!(op2 & 1)) {
                // SSAT and USAT
                uint32_t d = rd, imm = (insn >> 7) & 31, satImm = (insn >> 16) & 31, c;
                if (d == 15 || (insn & 15) == 15) return Exec::Undef;
                uint32_t v = s.r[insn & 15];
                uint32_t sh = (insn & 0x40) ? shiftImm(kAsr, v, imm, 0, &c) : shiftImm(kLsl, v, imm, 0, &c);
                s.r[d] = uns ? unsignedSat(static_cast<int32_t>(sh), static_cast<int>(satImm), &s.q)
                             : static_cast<uint32_t>(signedSat(static_cast<int32_t>(sh), static_cast<int>(satImm) + 1, &s.q));
                return Exec::Ok;
            }
            if (op2 == 1 && (op1 == 10 || op1 == 14)) {
                // SSAT16 and USAT16
                if (rd == 15 || (insn & 15) == 15) return Exec::Undef;
                uint32_t satImm = (insn >> 16) & 15, v = s.r[insn & 15];
                uint32_t lo, hi;
                if (uns) {
                    lo = unsignedSat(sext(v & 0xffff, 16), static_cast<int>(satImm), &s.q);
                    hi = unsignedSat(sext(v >> 16, 16), static_cast<int>(satImm), &s.q);
                } else {
                    lo = static_cast<uint32_t>(signedSat(sext(v & 0xffff, 16), static_cast<int>(satImm) + 1, &s.q));
                    hi = static_cast<uint32_t>(signedSat(sext(v >> 16, 16), static_cast<int>(satImm) + 1, &s.q));
                }
                s.r[rd] = (lo & 0xffff) | (hi << 16);
                return Exec::Ok;
            }
            if (op2 == 3) {
                if (rd == 15 || (insn & 15) == 15) return Exec::Undef;
                uint32_t m = ror32(s.r[insn & 15], ((insn >> 10) & 3) * 8), a = rnHi == 15 ? 0 : s.r[rnHi];
                uint32_t v;
                if (op1 == 10) v = static_cast<uint32_t>(sext(m & 0xff, 8));
                else if (op1 == 11) v = static_cast<uint32_t>(sext(m & 0xffff, 16));
                else if (op1 == 14) v = m & 0xff;
                else v = m & 0xffff;
                s.r[rd] = v + a;
                return Exec::Ok;
            }
            if (op1 == 11 && op2 == 1) {
                if (rd == 15 || (insn & 15) == 15) return Exec::Undef;
                s.r[rd] = rev32(s.r[insn & 15]);
                return Exec::Ok;
            }
            if (op1 == 11 && op2 == 5) {
                if (rd == 15 || (insn & 15) == 15) return Exec::Undef;
                uint32_t v = s.r[insn & 15];
                s.r[rd] = ((v & 0x00ff00ffu) << 8) | ((v >> 8) & 0x00ff00ffu);
                return Exec::Ok;
            }
            if (op1 == 15 && op2 == 1) {
                if (rd == 15 || (insn & 15) == 15) return Exec::Undef;
                s.r[rd] = rbit32(s.r[insn & 15]);
                return Exec::Ok;
            }
            if (op1 == 15 && op2 == 5) {
                if (rd == 15 || (insn & 15) == 15) return Exec::Undef;
                uint32_t v = s.r[insn & 15];
                s.r[rd] = static_cast<uint32_t>(sext(((v & 0xff) << 8) | ((v >> 8) & 0xff), 16));
                return Exec::Ok;
            }
            return Exec::Undef;
        }
        case 12:
            if (op2 == 3) {
                if (rd == 15 || (insn & 15) == 15) return Exec::Undef;
                uint32_t m = ror32(s.r[insn & 15], ((insn >> 10) & 3) * 8), a = rnHi == 15 ? 0 : s.r[rnHi];
                uint32_t lo = (m & 0xff) + (a & 0xffff), hi = ((m >> 16) & 0xff) + (a >> 16);
                s.r[rd] = (lo & 0xffff) | (hi << 16);
                return Exec::Ok;
            }
            return Exec::Undef;
        case 16:
        case 20:
        case 21: {
            uint32_t d = rnHi, ra = rd, m = s.r[rm], n = s.r[insn & 15];
            if (rm == 15 || (insn & 15) == 15 || d == 15) return Exec::Undef;
            uint32_t sel = op2;
            if (op1 == 16 && sel <= 3) {
                uint32_t mm = (sel & 1) ? ror32(m, 16) : m;
                int64_t p1 = static_cast<int64_t>(half(n, 0)) * half(mm, 0), p2 = static_cast<int64_t>(half(n, 1)) * half(mm, 1);
                int64_t r = (sel & 2) ? p1 - p2 : p1 + p2;
                if (ra != 15) r += static_cast<int32_t>(s.r[ra]);
                if (r != static_cast<int32_t>(r)) s.q = 1;
                s.r[d] = static_cast<uint32_t>(r);
                return Exec::Ok;
            }
            if (op1 == 20 && sel <= 3) {
                if (ra == 15 || ra == d) return Exec::Undef;
                uint32_t mm = (sel & 1) ? ror32(m, 16) : m;
                int64_t p1 = static_cast<int64_t>(half(n, 0)) * half(mm, 0), p2 = static_cast<int64_t>(half(n, 1)) * half(mm, 1);
                uint64_t r = static_cast<uint64_t>((sel & 2) ? p1 - p2 : p1 + p2) + splitVal(s, ra, d);
                s.r[ra] = static_cast<uint32_t>(r);
                s.r[d] = static_cast<uint32_t>(static_cast<uint64_t>(r) >> 32);
                return Exec::Ok;
            }
            if (op1 == 21 && (sel <= 1 || sel >= 6)) {
                if (sel >= 6 && ra == 15) return Exec::Undef;
                uint64_t prod = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(n)) * static_cast<int32_t>(m));
                uint64_t acc = ra == 15 ? 0 : static_cast<uint64_t>(s.r[ra]) << 32;
                uint64_t r = sel >= 6 ? acc - prod : acc + prod;
                if (sel & 1) r += 0x80000000ull;
                s.r[d] = static_cast<uint32_t>(static_cast<uint64_t>(r) >> 32);
                return Exec::Ok;
            }
            return Exec::Undef;
        }
        case 17:
        case 19: {
            if (op2 != 0 || ((insn >> 12) & 15) != 15) return Exec::Undef;
            uint32_t d = rnHi, n = s.r[insn & 15], m = s.r[rm];
            if (d == 15 || (insn & 15) == 15 || rm == 15) return Exec::Undef;
            if (op1 == 17) {
                int32_t a = static_cast<int32_t>(n), b = static_cast<int32_t>(m);
                s.r[d] = b == 0 ? 0 : (a == INT32_MIN && b == -1) ? static_cast<uint32_t>(INT32_MIN) : static_cast<uint32_t>(a / b);
            } else {
                s.r[d] = m == 0 ? 0 : n / m;
            }
            return Exec::Ok;
        }
        case 24: {
            if (op2 != 0) return Exec::Undef;
            uint32_t d = rnHi, ra = rd, n = s.r[insn & 15], m = s.r[rm];
            if (d == 15 || (insn & 15) == 15 || rm == 15) return Exec::Undef;
            uint32_t sum = 0;
            for (int i = 0; i < 4; ++i) {
                int a = (n >> (i * 8)) & 0xff, b = (m >> (i * 8)) & 0xff;
                sum += static_cast<uint32_t>(a > b ? a - b : b - a);
            }
            if (ra != 15) sum += s.r[ra];
            s.r[d] = sum;
            return Exec::Ok;
        }
        case 26:
        case 27:
        case 30:
        case 31: {
            if ((op2 & 3) == 2) {
                uint32_t widthM1 = (insn >> 16) & 31, lsb = (insn >> 7) & 31, v = s.r[insn & 15];
                if (rd == 15 || (insn & 15) == 15 || lsb + widthM1 > 31) return Exec::Undef;
                uint32_t field = (v >> lsb) & (widthM1 == 31 ? ~0u : ((1u << (widthM1 + 1)) - 1));
                if (op1 >= 30) s.r[rd] = field;
                else s.r[rd] = static_cast<uint32_t>(sext(field, static_cast<int>(widthM1) + 1));
                return Exec::Ok;
            }
            return Exec::Undef;
        }
        case 28:
        case 29: {
            if ((op2 & 3) != 0) return Exec::Undef;
            uint32_t msb = (insn >> 16) & 31, lsb = (insn >> 7) & 31, nr = insn & 15;
            if (rd == 15 || msb < lsb) return Exec::Undef;
            uint32_t width = msb - lsb + 1;
            uint32_t m = (width == 32 ? ~0u : ((1u << width) - 1)) << lsb;
            uint32_t src = nr == 15 ? 0 : s.r[nr];
            s.r[rd] = (s.r[rd] & ~m) | ((src << lsb) & m);
            return Exec::Ok;
        }
        default: return Exec::Undef;
    }
}

Exec execCoproc(A32Context& x, uint32_t insn) {
    A32Regs& s = x.st;
    // Only the system control register moves that user mode may use are supported here
    if ((insn & 0x0F000010) != 0x0E000010 || ((insn >> 8) & 15) != 15) return Exec::Undef;
    uint32_t opc1 = (insn >> 21) & 7, crn = (insn >> 16) & 15, rt = (insn >> 12) & 15, opc2 = (insn >> 5) & 7, crm = insn & 15;
    bool read = (insn >> 20) & 1;
    if (opc1 == 0 && crn == 13 && crm == 0 && (opc2 == 2 || opc2 == 3)) {
        if (read) {
            if (rt == 15) return Exec::Undef;
            s.r[rt] = opc2 == 3 ? x.tlsReg : s.tpidrurw;
        } else if (opc2 == 2) {
            s.tpidrurw = R(s, rt);
        } else {
            return Exec::Undef;
        }
        return Exec::Ok;
    }
    // Legacy barrier operations, allowed in user mode when CP15BEN is set (it is on Linux)
    if (!read && opc1 == 0 && crn == 7 && ((crm == 10 && (opc2 == 4 || opc2 == 5)) || (crm == 5 && opc2 == 4))) {
        atomicFence();
        return Exec::Ok;
    }
    return Exec::Undef;
}

Exec execHint(uint32_t insn) {
    uint32_t hint = insn & 0xff;
    if (hint == 1 || hint == 2) sched_yield();
    return Exec::Ok;
}

Exec execUncond(A32Context& x, uint32_t insn) {
    A32Regs& s = x.st;
    if ((insn & 0xFFFFFF00u) == 0xF57FF000u) {
        uint32_t op = (insn >> 4) & 15;
        if (op == 1) {
            s.exSize = 0;
            return Exec::Ok;
        }
        if (op == 4 || op == 5) {
            atomicFence();
            return Exec::Ok;
        }
        return op == 6 ? Exec::Ok : Exec::Undef;
    }
    if ((insn & 0xFE000000u) == 0xFA000000u) {
        uint32_t target = s.curPc + 8 + (static_cast<uint32_t>(sext(insn & 0xffffff, 24)) << 2) + (((insn >> 24) & 1) << 1);
        s.r[14] = s.curPc + 4;
        s.thumb = 1;
        s.r[15] = target;
        return Exec::Ok;
    }
    // PLD, PLDW and PLI are hints
    if ((insn & 0xFF30F000u) == 0xF510F000u || (insn & 0xFF30F010u) == 0xF710F000u) return Exec::Ok;
    if ((insn & 0xFF50F000u) == 0xF450F000u || (insn & 0xFF50F010u) == 0xF650F000u) return Exec::Ok;
    return Exec::Undef;
}

}  // namespace

Exec a32ExecArm(A32Context& x, uint32_t insn) {
    A32Regs& s = x.st;
    uint32_t cond = insn >> 28;
    if (cond == 15) return execUncond(x, insn);
    if (!condPass(s, cond)) return Exec::Ok;
    switch ((insn >> 25) & 7) {
        case 0:
            if ((insn & 0x90) == 0x90) {
                if (((insn >> 5) & 3) == 0) {
                    if (insn & (1u << 24)) return execSync(x, insn);
                    return execMultiply(s, insn);
                }
                return execExtraLs(s, insn);
            }
            if ((insn & 0x01900000) == 0x01000000) return execMisc(s, insn);
            return execDataProc(s, insn);
        case 1: {
            if ((insn & 0x01900000) == 0x01000000) {
                uint32_t op = (insn >> 20) & 0x1f;
                if (op == 0x10 || op == 0x14) {
                    uint32_t rd = (insn >> 12) & 15, imm16 = ((insn >> 4) & 0xf000) | (insn & 0xfff);
                    if (rd == 15) return Exec::Undef;
                    s.r[rd] = op == 0x10 ? imm16 : (s.r[rd] & 0xffff) | (imm16 << 16);
                    return Exec::Ok;
                }
                if ((insn & 0x0FB00000) == 0x03200000 && !(insn & (1u << 22))) {
                    uint32_t mask = (insn >> 16) & 15;
                    if (mask == 0) return execHint(insn);
                    uint32_t v = ror32(insn & 0xff, ((insn >> 8) & 15) * 2);
                    if (mask & 8) {
                        s.n = v >> 31;
                        s.z = (v >> 30) & 1;
                        s.c = (v >> 29) & 1;
                        s.v = (v >> 28) & 1;
                        s.q = (v >> 27) & 1;
                    }
                    if (mask & 4) s.ge = (v >> 16) & 15;
                    return Exec::Ok;
                }
                return Exec::Undef;
            }
            return execDataProc(s, insn);
        }
        case 2: return execLoadStore(s, insn);
        case 3:
            if (insn & 0x10) return execMedia(s, insn);
            return execLoadStore(s, insn);
        case 4: return execBlock(s, insn);
        case 5:
            if (insn & (1u << 24)) s.r[14] = s.curPc + 4;
            s.r[15] = s.curPc + 8 + (static_cast<uint32_t>(sext(insn & 0xffffff, 24)) << 2);
            return Exec::Ok;
        case 7:
            if (insn & (1u << 24)) return Exec::Svc;
            return execCoproc(x, insn);
        default: return Exec::Undef;
    }
}

}  // namespace vx
