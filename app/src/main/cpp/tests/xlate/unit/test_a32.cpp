#include <unistd.h>

#include <chrono>
#include <thread>

#include "a32_cpu.h"
#include "test_util.h"

using namespace vx;

namespace vxtest {

namespace {

struct A32Rig {
    Process proc;
    ElfLoader loader;
    ElfModule* mod = nullptr;
    GuestThread* t = nullptr;
    uint64_t stackTop = 0;

    explicit A32Rig(const std::string& dir) : loader(proc.mem) {
        proc.setBackend(makeA32Cpu(), makeA32SyscallAbi());
        std::string err;
        mod = loader.loadFile(dir + "/liba32.so", &err);
        CHECK(mod != nullptr);
        if (!mod) fprintf(stderr, "liba32.so: %s\n", err.c_str());
        t = proc.newMainThread();
        int64_t base = proc.mem.map(0, 1 << 20, PROT_READ | PROT_WRITE, false, "stack");
        stackTop = static_cast<uint64_t>(base) + (1 << 20);
        t->ctx->setSp(stackTop);
    }

    uint64_t sym(const char* name) const { return mod ? mod->lookup(name) : 0; }

    bool call(const char* name, const char* sig, std::vector<uint64_t> args, uint64_t* ret) {
        args.resize(kMaxThunkArgs);
        return proc.cpu().callFunction(*t->ctx, sym(name), sig, args.data(), ret);
    }

    uint64_t callOk(const char* name, const char* sig, std::vector<uint64_t> args) {
        uint64_t r = 0;
        bool ok = call(name, sig, std::move(args), &r);
        CHECK(ok);
        return r;
    }

    StopInfo runAt(const char* name, uint64_t maxInsns = 0) {
        t->ctx->attn.store(0);
        proc.cpu().setEntry(*t->ctx, sym(name), stackTop);
        return proc.cpu().run(*t->ctx, 0, maxInsns);
    }
};

uint32_t rd32(A32Rig& r, uint64_t addr) {
    uint32_t v = 0;
    r.proc.mem.read(addr, &v, 4);
    return v;
}

void testCalls(const std::string& dir) {
    A32Rig r(dir);
    CHECK_EQ(static_cast<int32_t>(r.callOk("fx_add3", "i:iii", {1, 2, 3})), 6);
    CHECK_EQ(static_cast<int32_t>(r.callOk("fx_add3", "i:iii", {static_cast<uint64_t>(-5), 2, 3})), 0);
    int64_t b = 0x123456789ll, e = -0x7000000000ll;
    int64_t want = 7 + b * 3 + (-9) * 5 + 'x' * 7 + e * 11;
    CHECK_EQ(static_cast<int64_t>(r.callOk("fx_mix", "l:iliil", {7, static_cast<uint64_t>(b), static_cast<uint64_t>(-9), 'x', static_cast<uint64_t>(e)})), want);
    uint64_t many[10];
    int expect = 0;
    for (int i = 0; i < 10; ++i) {
        many[i] = static_cast<uint64_t>(i + 1);
        expect += (i + 1) * (i + 1);
    }
    CHECK_EQ(static_cast<int32_t>(r.callOk("fx_many", "i:iiiiiiiiii", std::vector<uint64_t>(many, many + 10))), expect);
    CHECK(r.callOk("fx_ret64", "l:ii", {0xdeadbeef, 0x01020304}) == 0xdeadbeef01020304ull);
    // Registers and the stack pointer survive a host to guest call
    A32Context& x = static_cast<A32Context&>(*r.t->ctx);
    x.st.r[4] = 0x1111;
    x.st.r[5] = 0x2222;
    uint32_t sp = x.st.r[13];
    CHECK_EQ(static_cast<uint32_t>(r.callOk("fx_regs", "i:i", {1})), 0x44444444u + 0x55555555u + 1);
    CHECK_EQ(x.st.r[4], 0x1111u);
    CHECK_EQ(x.st.r[5], 0x2222u);
    CHECK_EQ(x.st.r[13], sp);
}

void testThunks(const std::string& dir) {
    A32Rig r(dir);
    int seenA = 0, seenB = 0;
    uint64_t cb = r.proc.thunks.add("cb", "i:ii", [&](ThunkCall& c) {
        seenA = c.i32(0);
        seenB = c.i32(1);
        c.setI32(seenA * seenB);
    });
    CHECK_EQ(static_cast<int32_t>(r.callOk("fx_call_cb", "i:pi", {cb, 10})), 220);
    CHECK_EQ(seenA, 10);
    CHECK_EQ(seenB, 11);
    int64_t a64 = -0x123456789abll, c64 = 0x7fffffffffffll;
    int64_t got1 = 0, got3 = 0;
    int got2 = 0;
    uint64_t cb64 = r.proc.thunks.add("cb64", "l:lil", [&](ThunkCall& c) {
        got1 = c.i64(0);
        got2 = c.i32(1);
        got3 = c.i64(2);
        c.setI64(got1 + got2 + got3);
    });
    int64_t ret = static_cast<int64_t>(r.callOk("fx_call_cb64", "l:plil", {cb64, static_cast<uint64_t>(a64), 77, static_cast<uint64_t>(c64)}));
    CHECK_EQ(got1, a64);
    CHECK_EQ(got2, 77);
    CHECK_EQ(got3, c64);
    CHECK_EQ(ret, a64 + 77 + c64 + 1);
}

void testTlsAndKuser(const std::string& dir) {
    A32Rig r(dir);
    r.proc.cpu().setTls(*r.t->ctx, 0x12345670);
    CHECK_EQ(static_cast<uint32_t>(r.callOk("fx_tls", "i:", {})), 0x12345670u);
    CHECK_EQ(static_cast<uint32_t>(r.callOk("fx_kuser_tls", "i:", {})), 0x12345670u);
    uint64_t cell = static_cast<uint64_t>(r.proc.mem.map(0, 4096, PROT_READ | PROT_WRITE, false, "cell"));
    uint32_t five = 5;
    r.proc.mem.write(cell, &five, 4);
    CHECK_EQ(static_cast<int32_t>(r.callOk("fx_kuser_cas", "i:pii", {cell, 5, 9})), 0);
    CHECK_EQ(rd32(r, cell), 9u);
    CHECK(static_cast<int32_t>(r.callOk("fx_kuser_cas", "i:pii", {cell, 5, 11})) != 0);
    CHECK_EQ(rd32(r, cell), 9u);
}

void testStops(const std::string& dir) {
    A32Rig r(dir);
    StopInfo si = r.runAt("fx_spin", 100);
    CHECK(si.reason == StopReason::StepLimit);
    si = r.runAt("fx_undef");
    CHECK(si.reason == StopReason::Illegal);
    CHECK_EQ(si.pc, r.sym("fx_undef"));
    CHECK_EQ(static_cast<uint32_t>(si.code), 0xe7f000f0u);
    CHECK_EQ(r.t->ctx->pc(), r.sym("fx_undef"));
    // A load from an unmapped page reports the address and keeps the program counter on the instruction
    r.t->ctx->attn.store(0);
    r.proc.cpu().setEntry(*r.t->ctx, r.sym("fx_load"), r.stackTop);
    r.t->ctx->setReg(0, 0x10);
    si = r.proc.cpu().run(*r.t->ctx, 0, 0);
    CHECK(si.reason == StopReason::Fault);
    CHECK_EQ(si.addr, 0x10);
    CHECK_EQ(si.pc, r.sym("fx_load"));
    uint64_t ret = 0;
    r.t->ctx->setReg(0, 0);
    CHECK(!r.call("fx_load", "i:p", {0x20}, &ret));
    // Stopping at an address
    r.t->ctx->attn.store(0);
    r.proc.cpu().setEntry(*r.t->ctx, r.sym("fx_add3"), r.stackTop);
    r.t->ctx->setReg(14, static_cast<uint32_t>(r.sym("fx_spin")));
    si = r.proc.cpu().run(*r.t->ctx, r.sym("fx_spin"), 0);
    CHECK(si.reason == StopReason::StopPc);
    // Branching to Thumb code is not supported yet
    r.t->ctx->setPc(r.sym("fx_spin") | 1);
    si = r.proc.cpu().run(*r.t->ctx, 0, 0);
    CHECK(si.reason == StopReason::Illegal);
}

void testSyscalls(const std::string& dir) {
    A32Rig r(dir);
    CHECK_EQ(static_cast<int32_t>(r.callOk("fx_svc", "i:iiii", {224, 0, 0, 0})), r.t->tid);
    CHECK_EQ(static_cast<int32_t>(r.callOk("fx_svc", "i:iiii", {4000, 0, 0, 0})), -38);
    CHECK_EQ(static_cast<int32_t>(r.callOk("fx_svc_imm", "i:", {})), -38);
    r.callOk("fx_svc", "i:iiii", {0xF0005, 0xabc0, 0, 0});
    CHECK_EQ(r.proc.cpu().tls(*r.t->ctx), 0xabc0u);
    int fds[2];
    CHECK(pipe(fds) == 0);
    uint64_t buf = static_cast<uint64_t>(r.proc.mem.map(0, 4096, PROT_READ | PROT_WRITE, false, "buf"));
    r.proc.mem.write(buf, "vine", 4);
    CHECK_EQ(static_cast<int32_t>(r.callOk("fx_svc", "i:iipi", {4, static_cast<uint64_t>(fds[1]), buf, 4})), 4);
    char got[8] = {0};
    CHECK_EQ(read(fds[0], got, 4), 4);
    CHECK(memcmp(got, "vine", 4) == 0);
    close(fds[0]);
    close(fds[1]);
}

void testSelfModifying(const std::string& dir) {
    A32Rig r(dir);
    CHECK_EQ(static_cast<int32_t>(r.callOk("fx_smc", "i:ii", {7, 1})), 7);
    CHECK_EQ(static_cast<int32_t>(r.callOk("fx_smc", "i:ii", {9, 0})), 9);
    CHECK_EQ(static_cast<int32_t>(r.callOk("fx_smc", "i:ii", {200, 1})), 200);
}

void testExit(const std::string& dir) {
    {
        A32Rig r(dir);
        r.proc.cpu().setEntry(*r.t->ctx, r.sym("fx_svc"), r.stackTop);
        r.t->ctx->setReg(0, 248);
        r.t->ctx->setReg(1, 42);
        r.t->ctx->setReg(14, static_cast<uint32_t>(r.sym("fx_spin")));
        CHECK_EQ(r.proc.runMain(*r.t), 42);
    }
    {
        A32Rig r(dir);
        r.proc.cpu().setEntry(*r.t->ctx, r.sym("fx_spin"), r.stackTop);
        std::thread stopper([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            r.proc.requestExit(5);
        });
        CHECK_EQ(r.proc.runMain(*r.t), 5);
        stopper.join();
    }
    {
        A32Rig r(dir);
        r.proc.cpu().setEntry(*r.t->ctx, r.sym("fx_undef"), r.stackTop);
        CHECK_EQ(r.proc.runMain(*r.t), 128 + 4);
    }
    {
        A32Rig r(dir);
        r.proc.cpu().setEntry(*r.t->ctx, r.sym("fx_load"), r.stackTop);
        r.t->ctx->setReg(0, 8);
        CHECK_EQ(r.proc.runMain(*r.t), 128 + 11);
    }
}

}  // namespace

void runA32Tests(const std::string& dir) {
    RUN_TEST(testCalls(dir));
    RUN_TEST(testThunks(dir));
    RUN_TEST(testTlsAndKuser(dir));
    RUN_TEST(testStops(dir));
    RUN_TEST(testSyscalls(dir));
    RUN_TEST(testSelfModifying(dir));
    RUN_TEST(testExit(dir));
}

}  // namespace vxtest
