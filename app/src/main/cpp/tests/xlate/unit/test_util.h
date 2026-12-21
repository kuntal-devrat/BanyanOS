#pragma once
#include <sys/mman.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "cpu.h"
#include "elf_loader.h"
#include "process.h"
#include "syscall.h"

extern std::atomic<int> g_checks;
extern std::atomic<int> g_failures;

#define RUN_TEST(call)                                  \
    do {                                                \
        fprintf(stderr, "  %s\n", #call);                \
        call;                                           \
    } while (0)

#define CHECK(cond)                                                                   \
    do {                                                                              \
        ++g_checks;                                                                   \
        if (!(cond)) {                                                                \
            ++g_failures;                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
        }                                                                             \
    } while (0)

#define CHECK_EQ(a, b)                                                                                    \
    do {                                                                                                  \
        long long va_ = static_cast<long long>(a), vb_ = static_cast<long long>(b);                       \
        ++g_checks;                                                                                       \
        if (va_ != vb_) {                                                                                 \
            ++g_failures;                                                                                 \
            fprintf(stderr, "FAIL %s:%d: %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, va_, vb_); \
        }                                                                                                 \
    } while (0)

namespace vxtest {

struct FakeCtx : vx::CpuContext {
    uint64_t r[16] = {};
    uint64_t pcv = 0, spv = 0, tlsv = 0;
    int runs = 0;
    int regCount() const override { return 16; }
    uint64_t reg(int i) const override { return r[i]; }
    void setReg(int i, uint64_t v) override { r[i] = v; }
    uint64_t pc() const override { return pcv; }
    void setPc(uint64_t v) override { pcv = v; }
    uint64_t sp() const override { return spv; }
    void setSp(uint64_t v) override { spv = v; }
};

using Script = std::function<vx::StopInfo(vx::Process&, vx::GuestThread&, FakeCtx&)>;

struct Delivered {
    vx::SignalInfo info;
    uint64_t handler = 0;
    uint64_t flags = 0;
};

class FakeCpu : public vx::Cpu {
public:
    Script script;
    std::mutex mu;
    std::vector<Delivered> delivered;

    vx::Isa isa() const override { return vx::Isa::Arm; }
    const char* regName(int) const override { return "r"; }
    std::unique_ptr<vx::CpuContext> createContext(vx::Process& p) override {
        auto c = std::make_unique<FakeCtx>();
        c->proc = &p;
        return c;
    }
    std::unique_ptr<vx::CpuContext> cloneContext(const vx::CpuContext& src) override {
        const FakeCtx& s = static_cast<const FakeCtx&>(src);
        auto c = std::make_unique<FakeCtx>();
        memcpy(c->r, s.r, sizeof c->r);
        c->pcv = s.pcv;
        c->spv = s.spv;
        c->tlsv = s.tlsv;
        c->proc = s.proc;
        return c;
    }
    vx::StopInfo run(vx::CpuContext& c, uint64_t, uint64_t) override {
        FakeCtx& f = static_cast<FakeCtx&>(c);
        f.runs++;
        vx::StopInfo si;
        if (script) si = script(*f.proc, *f.thread, f);
        if (si.reason == vx::StopReason::None) {
            si.reason = f.stopReq != vx::StopReason::None ? f.stopReq : vx::StopReason::ThreadExit;
            si.code = f.stopCode;
        }
        return si;
    }
    bool callFunction(vx::CpuContext&, uint64_t, const char*, const uint64_t*, uint64_t*) override { return false; }
    void setEntry(vx::CpuContext& c, uint64_t entry, uint64_t sp) override {
        c.setPc(entry);
        c.setSp(sp);
    }
    void setThreadResult(vx::CpuContext& c, uint64_t v) override { c.setReg(0, v); }
    void setTls(vx::CpuContext& c, uint64_t v) override { static_cast<FakeCtx&>(c).tlsv = v; }
    uint64_t tls(const vx::CpuContext& c) const override { return static_cast<const FakeCtx&>(c).tlsv; }
    void thunkArgs(vx::CpuContext& c, const vx::ThunkSig& sig, uint64_t* out) override {
        for (int i = 0; i < sig.nargs; ++i) out[i] = c.reg(i);
    }
    void thunkReturn(vx::CpuContext& c, const vx::ThunkSig&, uint64_t ret) override { c.setReg(0, ret); }
    bool deliverSignal(vx::CpuContext&, const vx::SignalInfo& info, uint64_t handler, uint64_t flags, uint64_t) override {
        std::lock_guard<std::mutex> lk(mu);
        Delivered d;
        d.info = info;
        d.handler = handler;
        d.flags = flags;
        delivered.push_back(d);
        return true;
    }
};

inline int64_t sysOn(vx::Process& p, vx::GuestThread& t, vx::Sys id, uint64_t a0 = 0, uint64_t a1 = 0, uint64_t a2 = 0,
                     uint64_t a3 = 0, uint64_t a4 = 0, uint64_t a5 = 0) {
    uint64_t a[6] = {a0, a1, a2, a3, a4, a5};
    return p.syscall(t, p.abi().numberOf(id), a);
}

inline uint64_t u32(int32_t v) { return static_cast<uint32_t>(v); }

struct Rig {
    vx::Process proc;
    FakeCpu* cpu = nullptr;
    vx::GuestThread* t = nullptr;

    explicit Rig(Script s = nullptr) {
        auto c = std::make_unique<FakeCpu>();
        cpu = c.get();
        cpu->script = std::move(s);
        proc.setBackend(std::move(c), vx::makeA32SyscallAbi());
        t = proc.newMainThread();
    }

    int64_t sys(vx::Sys id, uint64_t a0 = 0, uint64_t a1 = 0, uint64_t a2 = 0, uint64_t a3 = 0, uint64_t a4 = 0, uint64_t a5 = 0) {
        return sysOn(proc, *t, id, a0, a1, a2, a3, a4, a5);
    }

    uint64_t alloc(uint64_t len = 4096) {
        int64_t r = proc.mem.map(0, len, PROT_READ | PROT_WRITE, false, "test");
        return r < 0 ? 0 : static_cast<uint64_t>(r);
    }

    uint32_t rd32(uint64_t addr) {
        uint32_t v = 0;
        proc.mem.read(addr, &v, 4);
        return v;
    }

    void wr32(uint64_t addr, uint32_t v) { proc.mem.write(addr, &v, 4); }

    int start(const std::vector<std::string>& argv = {"prog"}, const std::vector<std::string>& envp = {}) {
        vx::ElfModule exe;
        exe.name = "prog";
        exe.entry = 0x10000;
        exe.phentsize = 32;
        std::string err;
        bool ok = proc.prepareStart(*t, exe, argv, envp, &err);
        CHECK(ok);
        if (!ok) fprintf(stderr, "prepareStart: %s\n", err.c_str());
        return proc.runMain(*t);
    }
};

void runCoreTests();
void runStartFrameTest(const std::string& fixtureDir);
void runElfTests(const std::string& fixtureDir);
void runA32Tests(const std::string& fixtureDir);

}  // namespace vxtest
