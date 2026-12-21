#include "a32_cpu.h"

#include <cstdio>
#include <cstring>
#include <memory>

#include "../core/fault.h"
#include "a32_ops.h"

namespace vx {

using namespace a32;

namespace {

constexpr uint64_t kAtHwcap = 16;
constexpr uint64_t kAtHwcap2 = 26;
constexpr uint32_t kHwSwp = 1u << 0, kHwHalf = 1u << 1, kHwFastMult = 1u << 4, kHwEdsp = 1u << 7, kHwTls = 1u << 15, kHwIdiva = 1u << 17;

constexpr uint32_t kKuserBase = 0xffff0000u;
constexpr uint32_t kKuserCmpxchg64 = 0xffff0f60u;
constexpr uint32_t kKuserBarrier = 0xffff0fa0u;
constexpr uint32_t kKuserCmpxchg = 0xffff0fc0u;
constexpr uint32_t kKuserGetTls = 0xffff0fe0u;

class A32Cpu : public Cpu {
public:
    Isa isa() const override { return Isa::Arm; }

    const char* regName(int i) const override {
        static const char* const names[16] = {"r0", "r1", "r2", "r3", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "fp", "ip", "sp", "lr", "pc"};
        return names[i & 15];
    }

    std::unique_ptr<CpuContext> createContext(Process& proc) override {
        auto c = std::make_unique<A32Context>();
        c->proc = &proc;
        return c;
    }

    std::unique_ptr<CpuContext> cloneContext(const CpuContext& src) override {
        const A32Context& s = static_cast<const A32Context&>(src);
        auto c = std::make_unique<A32Context>();
        c->proc = s.proc;
        c->st = s.st;
        c->st.exSize = 0;
        c->tlsReg = s.tlsReg;
        return c;
    }

    StopInfo run(CpuContext& c, uint64_t stopAtPc, uint64_t maxInsns) override {
        A32Context& x = static_cast<A32Context&>(c);
        uint64_t budget = maxInsns ? maxInsns : ~0ull;
        const uint64_t startBudget = budget;
        StopInfo si = guarded(&x, stopAtPc, &budget);
        x.insnCount += startBudget - budget;
        return si;
    }

    bool callFunction(CpuContext& c, uint64_t fn, const char* sig, const uint64_t* args, uint64_t* ret) override {
        A32Context& x = static_cast<A32Context&>(c);
        Process& proc = *x.proc;
        ThunkSig ts = ThunkSig::parse(sig ? sig : "v:");
        if (!ts.valid || !proc.thunks.ready()) return false;
        A32Regs saved = x.st;
        A32Regs& s = x.st;
        // The caller's stack below sp is free to use, keep the red zone of the interrupted code out of the way
        uint32_t sp = (s.r[13] - 64) & ~7u;
        uint32_t ncrn = 0;
        uint32_t stackWords[2 * kMaxThunkArgs];
        uint32_t nstack = 0;
        for (int i = 0; i < ts.nargs; ++i) {
            uint64_t v = args ? args[i] : 0;
            bool wide = ts.args[i] == 'l' || ts.args[i] == 'd';
            if (wide) {
                if (ncrn & 1) ++ncrn;
                if (ncrn < 4) {
                    s.r[ncrn] = static_cast<uint32_t>(v);
                    s.r[ncrn + 1] = static_cast<uint32_t>(v >> 32);
                    ncrn += 2;
                } else {
                    ncrn = 4;
                    if (nstack & 1) ++nstack;
                    stackWords[nstack++] = static_cast<uint32_t>(v);
                    stackWords[nstack++] = static_cast<uint32_t>(v >> 32);
                }
            } else if (ncrn < 4) {
                s.r[ncrn++] = static_cast<uint32_t>(v);
            } else {
                stackWords[nstack++] = static_cast<uint32_t>(v);
            }
        }
        sp -= nstack * 4;
        sp &= ~7u;
        bool ok = nstack == 0 || proc.mem.write(sp, stackWords, nstack * 4ull);
        StopInfo si;
        if (ok) {
            s.r[13] = sp;
            s.r[14] = static_cast<uint32_t>(proc.thunks.returnTrap());
            a32Interwork(s, static_cast<uint32_t>(fn));
            s.itState = 0;
            si = run(x, proc.thunks.returnTrap(), 0);
            ok = si.reason == StopReason::StopPc;
        }
        if (ok && ret) {
            uint64_t lo = s.r[0], hi = s.r[1];
            *ret = (ts.ret == 'l' || ts.ret == 'd') ? (lo | (hi << 32)) : lo;
        }
        x.st = saved;
        return ok;
    }

    void setEntry(CpuContext& c, uint64_t entry, uint64_t sp) override {
        A32Context& x = static_cast<A32Context&>(c);
        a32Interwork(x.st, static_cast<uint32_t>(entry));
        x.st.r[13] = static_cast<uint32_t>(sp);
    }

    void setThreadResult(CpuContext& c, uint64_t v) override { static_cast<A32Context&>(c).st.r[0] = static_cast<uint32_t>(v); }
    void setTls(CpuContext& c, uint64_t v) override { static_cast<A32Context&>(c).tlsReg = static_cast<uint32_t>(v); }
    uint64_t tls(const CpuContext& c) const override { return static_cast<const A32Context&>(c).tlsReg; }

    void thunkArgs(CpuContext& c, const ThunkSig& sig, uint64_t* out) override {
        A32Context& x = static_cast<A32Context&>(c);
        const A32Regs& s = x.st;
        uint32_t ncrn = 0, nsaa = 0;
        for (int i = 0; i < sig.nargs; ++i) {
            bool wide = sig.args[i] == 'l' || sig.args[i] == 'd';
            if (wide) {
                if (ncrn & 1) ++ncrn;
                if (ncrn < 4) {
                    out[i] = static_cast<uint64_t>(s.r[ncrn]) | (static_cast<uint64_t>(s.r[ncrn + 1]) << 32);
                    ncrn += 2;
                } else {
                    ncrn = 4;
                    if (nsaa & 1) ++nsaa;
                    out[i] = stackWord(s, nsaa) | (static_cast<uint64_t>(stackWord(s, nsaa + 1)) << 32);
                    nsaa += 2;
                }
            } else if (ncrn < 4) {
                out[i] = s.r[ncrn++];
            } else {
                out[i] = stackWord(s, nsaa++);
            }
        }
    }

    void thunkReturn(CpuContext& c, const ThunkSig& sig, uint64_t ret) override {
        A32Context& x = static_cast<A32Context&>(c);
        A32Regs& s = x.st;
        if (sig.ret == 'l' || sig.ret == 'd') {
            s.r[0] = static_cast<uint32_t>(ret);
            s.r[1] = static_cast<uint32_t>(ret >> 32);
        } else if (sig.ret != 'v') {
            s.r[0] = static_cast<uint32_t>(ret);
        }
        a32Interwork(s, s.r[14]);
    }

    void auxv(std::vector<std::pair<uint64_t, uint64_t>>& out) const override {
        out.emplace_back(kAtHwcap, kHwSwp | kHwHalf | kHwFastMult | kHwEdsp | kHwTls | kHwIdiva);
        out.emplace_back(kAtHwcap2, 0);
    }

    const char* platformString() const override { return "v7l"; }
    uint64_t unknownEncodings() const override { return unknown_.load(); }

    std::string coverageReport() const override {
        std::lock_guard<std::mutex> lk(mu_);
        if (seen_.empty()) return std::string();
        std::string out = "vinex: unsupported ARM encodings:";
        char buf[64];
        for (const auto& e : seen_) {
            snprintf(buf, sizeof buf, "\n  %08x x%llu", e.first, static_cast<unsigned long long>(e.second));
            out += buf;
        }
        return out;
    }

private:
    // The only function that holds a setjmp, its locals live behind pointers so nothing is lost on the jump
    __attribute__((noinline)) StopInfo guarded(A32Context* volatile xp, uint64_t stopAtPc, uint64_t* volatile budget) {
        installFaultHandler();
        FaultCatcher fc;
        fc.prev = faultCatcherSlot();
        faultCatcherSlot() = &fc;
        StopInfo si;
        if (sigsetjmp(fc.jb, 1) == 0) {
            si = loop(*xp, stopAtPc, *budget);
        } else {
            A32Context* x = xp;
            x->st.r[15] = x->st.curPc;
            si.reason = StopReason::Fault;
            si.pc = x->st.curPc;
            si.addr = fc.addr;
        }
        faultCatcherSlot() = fc.prev;
        return si;
    }

    static uint32_t stackWord(const A32Regs& s, uint32_t idx) { return rd32(s.r[13] + idx * 4); }

    void noteUnknown(uint32_t insn) {
        unknown_.fetch_add(1);
        std::lock_guard<std::mutex> lk(mu_);
        for (auto& e : seen_) {
            if (e.first == insn) {
                e.second++;
                return;
            }
        }
        if (seen_.size() < 64) seen_.emplace_back(insn, 1);
    }

    // The kernel helper page at 0xffff0000 is emulated by address
    bool kuser(A32Context& x, uint32_t pc) {
        A32Regs& s = x.st;
        switch (pc) {
            case kKuserBarrier: atomicBarrier(); break;
            case kKuserGetTls: s.r[0] = x.tlsReg; break;
            case kKuserCmpxchg: {
                if (s.r[2] & 3) return false;
                uint32_t expected = s.r[0];
                bool ok = __atomic_compare_exchange_n(static_cast<uint32_t*>(hpw(s.r[2])), &expected, s.r[1], false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
                s.r[0] = ok ? 0 : 1;
                s.c = ok;
                break;
            }
            case kKuserCmpxchg64: {
                if (s.r[2] & 7) return false;
                uint64_t expected = ld64(hp(s.r[0])), val = ld64(hp(s.r[1]));
                bool ok = __atomic_compare_exchange_n(static_cast<uint64_t*>(hpw(s.r[2])), &expected, val, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
                s.r[0] = ok ? 0 : 1;
                s.c = ok;
                break;
            }
            default: return false;
        }
        a32Interwork(s, s.r[14]);
        return true;
    }

    static void atomicBarrier() { __atomic_thread_fence(__ATOMIC_SEQ_CST); }

    // Returns true when the thread must stop, with the reason in si
    bool checkAttn(A32Context& x, StopInfo& si) {
        uint32_t at = x.attn.load(std::memory_order_acquire);
        if (!at) return false;
        Process& proc = *x.proc;
        if (at & kAttnStop) {
            si.reason = x.stopReq != StopReason::None ? x.stopReq : StopReason::ThreadExit;
            si.code = x.stopCode;
            si.pc = x.st.r[15];
            return true;
        }
        if (at & kAttnExit) {
            si.reason = StopReason::ProcessExit;
            si.code = proc.exitCode();
            si.pc = x.st.r[15];
            return true;
        }
        if (at & kAttnFlush) x.attn.fetch_and(~kAttnFlush);
        if (at & kAttnSignal) proc.deliverPending(*x.thread);
        return false;
    }

    StopInfo loop(A32Context& x, uint64_t stopAtPc, uint64_t& budget) {
        Process& proc = *x.proc;
        A32Regs& s = x.st;
        const uint32_t stopPc = stopAtPc ? static_cast<uint32_t>(stopAtPc) : 0xffffffffu;
        const bool haveThunks = proc.thunks.ready();
        bool redirected = true;
        StopInfo si;
        for (;;) {
            uint32_t pc = s.r[15];
            if (pc == stopPc) {
                si.reason = StopReason::StopPc;
                si.pc = pc;
                return si;
            }
            if (redirected) {
                redirected = false;
                if (checkAttn(x, si)) return si;
                pc = s.r[15];
                if (pc == stopPc) {
                    si.reason = StopReason::StopPc;
                    si.pc = pc;
                    return si;
                }
                if (haveThunks && proc.thunks.contains(pc)) {
                    const ThunkEntry* e = proc.thunks.at(pc);
                    if (!e) return illegal(x, pc, 0);
                    s.curPc = pc;
                    proc.invokeThunk(*x.thread, *e);
                    redirected = true;
                    continue;
                }
                if (pc >= kKuserBase) {
                    s.curPc = pc;
                    if (!kuser(x, pc)) return illegal(x, pc, 0);
                    redirected = true;
                    continue;
                }
            }
            if (s.thumb) return illegal(x, pc, 0);
            s.curPc = pc;
            uint32_t insn = rd32(pc);
            s.r[15] = pc + 4;
            Exec r = a32ExecArm(x, insn);
            if (r != Exec::Ok) {
                switch (r) {
                    case Exec::Svc: {
                        if (!x.thread) return illegal(x, pc, insn);
                        uint32_t imm = insn & 0xffffff;
                        if (imm != 0) {
                            s.r[0] = static_cast<uint32_t>(-38);
                        } else {
                            uint64_t a[6] = {s.r[0], s.r[1], s.r[2], s.r[3], s.r[4], s.r[5]};
                            int64_t ret = proc.syscall(*x.thread, s.r[7], a);
                            s.r[0] = static_cast<uint32_t>(ret);
                        }
                        redirected = true;
                        break;
                    }
                    case Exec::Align:
                        s.r[15] = pc;
                        si.reason = StopReason::Fault;
                        si.pc = pc;
                        si.addr = s.faultAddr;
                        return si;
                    case Exec::Bkpt:
                    default:
                        s.r[15] = pc;
                        return illegal(x, pc, insn);
                }
            } else if (s.r[15] != pc + 4) {
                redirected = true;
            }
            if (--budget == 0) {
                si.reason = StopReason::StepLimit;
                si.pc = s.r[15];
                return si;
            }
        }
    }

    StopInfo illegal(A32Context& x, uint32_t pc, uint32_t insn) {
        x.st.lastInsn = insn;
        x.st.r[15] = pc;
        if (insn) noteUnknown(insn);
        StopInfo si;
        si.reason = StopReason::Illegal;
        si.pc = pc;
        si.code = static_cast<int>(insn);
        return si;
    }

    std::atomic<uint64_t> unknown_{0};
    mutable std::mutex mu_;
    std::vector<std::pair<uint32_t, uint64_t>> seen_;
};

}  // namespace

void A32Context::setPc(uint64_t v) { a32Interwork(st, static_cast<uint32_t>(v)); }

std::unique_ptr<Cpu> makeA32Cpu() { return std::make_unique<A32Cpu>(); }

void registerA32Backend() {
    CpuBackend b;
    b.elfMachine = kEmArm;
    b.isa = Isa::Arm;
    b.name = "a32";
    b.makeCpu = [] { return makeA32Cpu(); };
    b.makeAbi = [] { return makeA32SyscallAbi(); };
    registerCpuBackend(std::move(b));
}

}  // namespace vx
