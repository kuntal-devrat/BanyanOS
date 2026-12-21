#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

#include <ctime>

#include "cpu_registry.h"
#include "test_util.h"

namespace vxtest {

using namespace vx;

namespace {

void testSyscallTable() {
    auto abi = makeA32SyscallAbi();
    CHECK_EQ(abi->numberOf(Sys::exit), 1);
    CHECK_EQ(abi->numberOf(Sys::read), 3);
    CHECK_EQ(abi->numberOf(Sys::write), 4);
    CHECK_EQ(abi->numberOf(Sys::getpid), 20);
    CHECK_EQ(abi->numberOf(Sys::brk), 45);
    CHECK_EQ(abi->numberOf(Sys::munmap), 91);
    CHECK_EQ(abi->numberOf(Sys::clone), 120);
    CHECK_EQ(abi->numberOf(Sys::uname), 122);
    CHECK_EQ(abi->numberOf(Sys::gettid), 224);
    CHECK_EQ(abi->numberOf(Sys::futex), 240);
    CHECK_EQ(abi->numberOf(Sys::exit_group), 248);
    CHECK_EQ(abi->numberOf(Sys::clock_gettime), 263);
    CHECK_EQ(abi->numberOf(Sys::openat), 322);
    CHECK_EQ(abi->numberOf(Sys::getrandom), 384);
    CHECK(abi->lookup(4) == Sys::write);
    CHECK(abi->lookup(9999) == Sys::Invalid);
    CHECK(abi->lookup(0xF0005) == Sys::Invalid);
    CHECK(hostSyscallNr(Sys::write) >= 0);
    CHECK(sysByName("write") == Sys::write);
    CHECK(strcmp(sysName(Sys::exit_group), "exit_group") == 0);
    CHECK(abi->wordSize() == 4);
    CHECK(abi->isa() == Isa::Arm);
}

void testIo() {
    Rig r;
    uint64_t buf = r.alloc();
    CHECK(buf != 0 && buf < (1ull << 32));
    int fds[2];
    CHECK(pipe(fds) == 0);
    const char msg[] = "hello vinex";
    CHECK(r.proc.mem.write(buf, msg, sizeof msg));
    CHECK_EQ(r.sys(Sys::write, fds[1], buf, sizeof msg), sizeof msg);
    char back[32] = {};
    CHECK_EQ(read(fds[0], back, sizeof back), sizeof msg);
    CHECK(strcmp(back, msg) == 0);

    CHECK_EQ(write(fds[1], "xyz", 3), 3);
    CHECK_EQ(r.sys(Sys::read, fds[0], buf + 100, 16), 3);
    char got[4] = {};
    CHECK(r.proc.mem.read(buf + 100, got, 3));
    CHECK(strcmp(got, "xyz") == 0);

    CHECK_EQ(r.sys(Sys::write, fds[1], 0x10, 4), -EFAULT);
    CHECK_EQ(r.sys(Sys::read, 9999, buf, 4), -EBADF);
    close(fds[0]);
    close(fds[1]);

    char path[] = "/tmp/vinex-test-XXXXXX";
    int tmp = mkstemp(path);
    CHECK(tmp >= 0);
    CHECK_EQ(write(tmp, "0123456789", 10), 10);
    close(tmp);
    CHECK(r.proc.mem.write(buf + 200, path, strlen(path) + 1));
    int64_t fd = r.sys(Sys::openat, u32(-100), buf + 200, 0, 0);
    CHECK(fd >= 0);
    uint64_t st = buf + 512;
    CHECK_EQ(r.sys(Sys::fstat64, fd, st), 0);
    uint32_t mode = 0;
    uint64_t size = 0;
    CHECK(r.proc.mem.read(st + 16, &mode, 4));
    CHECK(r.proc.mem.read(st + 48, &size, 8));
    CHECK((mode & S_IFMT) == S_IFREG);
    CHECK_EQ(size, 10);
    CHECK_EQ(r.sys(Sys::lseek, fd, 4, 0), 4);
    CHECK_EQ(r.sys(Sys::close, fd), 0);
    CHECK_EQ(r.sys(Sys::close, fd), -EBADF);
    CHECK_EQ(r.sys(Sys::openat, u32(-100), buf + 300, 0, 0), -ENOENT);
    unlink(path);
}

void testOpenFlags() {
    auto abi = makeA32SyscallAbi();
    OpenFlagBits b = abi->openFlagBits();
    CHECK_EQ(b.directory, 0x4000);
    CHECK_EQ(b.nofollow, 0x8000);
    CHECK_EQ(b.direct, 0x10000);
    CHECK_EQ(b.largefile, 0x20000);
    CHECK_EQ(abi->openFlagsToHost(0x8000) & O_NOFOLLOW, O_NOFOLLOW);
    CHECK_EQ(abi->openFlagsToHost(0x4000) & O_DIRECTORY, O_DIRECTORY);
    CHECK_EQ(abi->openFlagsFromHost(O_DIRECTORY | O_RDONLY), 0x4000);
    CHECK_EQ(abi->openFlagsFromHost(abi->openFlagsToHost(0x8000 | O_WRONLY | O_CREAT)), 0x8000 | O_WRONLY | O_CREAT);
}

void testMemory() {
    Rig r;
    int64_t a = r.sys(Sys::mmap, 0, 8192, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, u32(-1), 0);
    CHECK(a > 0 && a < (1ll << 32));
    uint32_t v = 0xc0ffee;
    CHECK(r.proc.mem.write(a, &v, 4));
    CHECK(r.proc.mem.isMapped(a, 8192, PROT_WRITE));
    CHECK_EQ(r.sys(Sys::mprotect, a, 4096, PROT_READ), 0);
    CHECK(!r.proc.mem.isMapped(a, 4096, PROT_WRITE));
    CHECK(r.proc.mem.isMapped(a + 4096, 4096, PROT_WRITE));
    CHECK_EQ(r.sys(Sys::munmap, a, 8192), 0);
    CHECK(!r.proc.mem.isMapped(a, 4096));
    CHECK_EQ(r.sys(Sys::munmap, a + 1, 4096), -EINVAL);
    CHECK_EQ(r.sys(Sys::mmap, 0, 0, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, u32(-1), 0), -EINVAL);

    int64_t b0 = r.sys(Sys::brk, 0);
    CHECK(b0 > 0);
    int64_t b1 = r.sys(Sys::brk, b0 + 8192);
    CHECK_EQ(b1, b0 + 8192);
    uint32_t w = 77;
    CHECK(r.proc.mem.write(b0 + 4096, &w, 4));
    CHECK_EQ(r.sys(Sys::brk, b0), b0);
}

void testTimeAndUname() {
    Rig r;
    uint64_t buf = r.alloc();
    CHECK_EQ(r.sys(Sys::clock_gettime, CLOCK_REALTIME, buf), 0);
    int32_t sec = 0, nsec = 0;
    CHECK(r.proc.mem.read(buf, &sec, 4));
    CHECK(r.proc.mem.read(buf + 4, &nsec, 4));
    CHECK(llabs(static_cast<long long>(sec) - static_cast<long long>(time(nullptr))) < 5);
    CHECK(nsec >= 0 && nsec < 1000000000);
    CHECK_EQ(r.sys(Sys::clock_gettime, 99, buf), -EINVAL);

    CHECK_EQ(r.sys(Sys::gettimeofday, buf, 0), 0);
    CHECK(r.proc.mem.read(buf, &sec, 4));
    CHECK(llabs(static_cast<long long>(sec) - static_cast<long long>(time(nullptr))) < 5);

    r.wr32(buf, 0);
    r.wr32(buf + 4, 1000000);
    CHECK_EQ(r.sys(Sys::nanosleep, buf, 0), 0);

    char un[65 * 6] = {};
    CHECK_EQ(r.sys(Sys::uname, buf + 1024), 0);
    CHECK(r.proc.mem.read(buf + 1024, un, sizeof un));
    CHECK(strcmp(un, "Linux") == 0);
    CHECK(strcmp(un + 65 * 4, r.proc.abi().machineName()) == 0);
    CHECK(strlen(un + 65 * 4) > 0);
}

void testUnknownSyscalls() {
    Rig r;
    uint64_t a[6] = {};
    CHECK_EQ(r.proc.syscall(*r.t, 9999, a), -ENOSYS);
    CHECK_EQ(r.proc.syscall(*r.t, 9999, a), -ENOSYS);
    CHECK_EQ(r.proc.syscall(*r.t, 7777, a), -ENOSYS);
    CHECK_EQ(r.proc.unknownSyscalls(), 3);
    auto list = r.proc.unknownSyscallList();
    CHECK_EQ(list.size(), 2);
    CHECK(list.size() == 2 && list[0].first == 9999 && list[0].second == 2);
    CHECK_EQ(r.proc.syscallCount(), 3);
}

void testIdsAndFutex() {
    Rig r;
    CHECK_EQ(r.sys(Sys::getpid), r.proc.pid());
    CHECK_EQ(r.sys(Sys::gettid), r.t->tid);
    CHECK_EQ(r.t->tid, r.proc.pid());
    uint64_t buf = r.alloc();
    r.wr32(buf, 5);
    CHECK_EQ(r.sys(Sys::futex, buf, 0x81, 1, 0, 0, 0), 0);
    CHECK_EQ(r.sys(Sys::futex, buf, 0x80, 4, 0, 0, 0), -EAGAIN);
    r.wr32(buf + 16, 0);
    r.wr32(buf + 20, 1000000);
    CHECK_EQ(r.sys(Sys::futex, buf, 0x80, 5, buf + 16, 0, 0), -ETIMEDOUT);
    CHECK_EQ(r.sys(Sys::set_tid_address, buf), r.t->tid);
    CHECK_EQ(r.t->clearChildTid, buf);
}

void testStartFrame(const std::string& fixtureDir) {
    std::vector<uint8_t> image;
    {
        FILE* f = fopen((fixtureDir + "/exe.elf").c_str(), "rb");
        CHECK(f != nullptr);
        if (!f) return;
        uint8_t chunk[4096];
        size_t n;
        while ((n = fread(chunk, 1, sizeof chunk, f)) > 0) image.insert(image.end(), chunk, chunk + n);
        fclose(f);
    }
    bool frameChecked = false;
    uint64_t exeEntry = 0;
    uint32_t exePhnum = 0;
    Rig r([&](Process& p, GuestThread& t, FakeCtx& f) -> StopInfo {
        uint64_t sp = f.sp();
        CHECK_EQ(sp % 16, 0);
        CHECK_EQ(f.pc(), exeEntry);
        auto rdw = [&](uint64_t a) {
            uint32_t v = 0;
            CHECK(p.mem.read(a, &v, 4));
            return v;
        };
        CHECK_EQ(rdw(sp), 3);
        std::string s;
        uint64_t argv = sp + 4;
        CHECK(p.mem.readCString(rdw(argv), s, 256));
        CHECK(s == "prog");
        CHECK(p.mem.readCString(rdw(argv + 4), s, 256));
        CHECK(s == "a b");
        CHECK(p.mem.readCString(rdw(argv + 8), s, 256));
        CHECK(s == "c");
        CHECK_EQ(rdw(argv + 12), 0);
        uint64_t envp = argv + 16;
        CHECK(p.mem.readCString(rdw(envp), s, 256));
        CHECK(s == "X=1");
        CHECK_EQ(rdw(envp + 4), 0);
        uint64_t aux = envp + 8;
        uint32_t at[40] = {};
        for (int i = 0; i < 38; ++i) {
            uint32_t k = rdw(aux + 8 * i), v = rdw(aux + 8 * i + 4);
            if (k == 0) break;
            if (k < 40) at[k] = v;
        }
        CHECK_EQ(at[6], 4096);
        CHECK_EQ(at[9], exeEntry);
        CHECK_EQ(at[5], exePhnum);
        CHECK_EQ(at[4], 32);
        CHECK_EQ(at[11], getuid());
        CHECK_EQ(at[25] != 0, 1);
        uint8_t rnd[16];
        CHECK(p.mem.read(at[25], rnd, 16));
        CHECK(p.mem.readCString(at[31], s, 256));
        CHECK(s.find("exe.elf") != std::string::npos);
        uint32_t phType = rdw(at[3]);
        CHECK(phType == 1 || phType == 6);
        frameChecked = true;
        sysOn(p, t, Sys::exit_group, 3);
        return StopInfo();
    });
    ElfLoader loader(r.proc.mem);
    std::string err;
    ElfModule* exe = loader.load(image.data(), image.size(), fixtureDir + "/exe.elf", &err);
    CHECK(exe != nullptr);
    if (!exe) {
        fprintf(stderr, "load: %s\n", err.c_str());
        return;
    }
    exeEntry = exe->entry;
    exePhnum = exe->phnum;
    CHECK(r.proc.prepareStart(*r.t, *exe, {"prog", "a b", "c"}, {"X=1"}, &err));
    CHECK_EQ(r.proc.runMain(*r.t), 3);
    CHECK(frameChecked);
    CHECK(r.proc.exiting());
}

void testPrepareStartRejects() {
    Rig r;
    ElfModule exe;
    exe.name = "x";
    std::string err;
    CHECK(!r.proc.prepareStart(*r.t, exe, {"x"}, {}, &err));
    CHECK(!err.empty());
    exe.entry = 0x10000;
    exe.interp = "/system/bin/linker";
    CHECK(!r.proc.prepareStart(*r.t, exe, {"x"}, {}, &err));
    exe.interp.clear();
    std::vector<std::string> huge(70000, "a");
    CHECK(!r.proc.prepareStart(*r.t, exe, huge, {}, &err));
    std::string big(10u << 20, 'z');
    CHECK(!r.proc.prepareStart(*r.t, exe, {big}, {}, &err));
}

void testExitCodes() {
    {
        Rig r([](Process& p, GuestThread& t, FakeCtx&) {
            sysOn(p, t, Sys::exit_group, 7);
            return StopInfo();
        });
        CHECK_EQ(r.start(), 7);
        CHECK(r.proc.exiting());
    }
    {
        Rig r([](Process& p, GuestThread& t, FakeCtx&) {
            sysOn(p, t, Sys::exit, 9);
            return StopInfo();
        });
        CHECK_EQ(r.start(), 9);
    }
    {
        Rig r([](Process&, GuestThread&, FakeCtx&) {
            StopInfo si;
            si.reason = StopReason::Fault;
            si.addr = 0x1234;
            return si;
        });
        CHECK_EQ(r.start(), 128 + SIGSEGV);
    }
    {
        Rig r([](Process&, GuestThread&, FakeCtx& f) {
            StopInfo si;
            si.reason = StopReason::Illegal;
            si.pc = f.pc();
            return si;
        });
        CHECK_EQ(r.start(), 128 + SIGILL);
    }
    {
        int exitGroupSeen = -1;
        Rig r([](Process& p, GuestThread& t, FakeCtx&) {
            sysOn(p, t, Sys::exit_group, 21);
            return StopInfo();
        });
        r.proc.onExitGroup = [&](int s) { exitGroupSeen = s; };
        CHECK_EQ(r.start(), 21);
        CHECK_EQ(exitGroupSeen, 21);
    }
}

void testFaultHandler() {
    Rig r([](Process& p, GuestThread& t, FakeCtx& f) {
        StopInfo si;
        if (f.runs == 1) {
            si.reason = StopReason::Fault;
            si.addr = 0xdead0000;
            si.pc = f.pc();
            return si;
        }
        sysOn(p, t, Sys::exit_group, 0);
        return si;
    });
    r.proc.sigActions[SIGSEGV].handler = 0x2000;
    r.proc.sigActions[SIGSEGV].mask = 1ull << (SIGUSR1 - 1);
    CHECK_EQ(r.start(), 0);
    CHECK_EQ(r.cpu->delivered.size(), 1);
    if (r.cpu->delivered.size() == 1) {
        CHECK_EQ(r.cpu->delivered[0].info.sig, SIGSEGV);
        CHECK_EQ(r.cpu->delivered[0].info.addr, 0xdead0000u);
        CHECK_EQ(r.cpu->delivered[0].handler, 0x2000);
    }
    CHECK((r.t->sigMask >> (SIGSEGV - 1)) & 1);
    CHECK((r.t->sigMask >> (SIGUSR1 - 1)) & 1);
}

void testFaultWhileBlockedKills() {
    Rig r([](Process&, GuestThread&, FakeCtx&) {
        StopInfo si;
        si.reason = StopReason::Fault;
        return si;
    });
    r.proc.sigActions[SIGSEGV].handler = 0x2000;
    r.t->sigMask = 1ull << (SIGSEGV - 1);
    CHECK_EQ(r.start(), 128 + SIGSEGV);
    CHECK_EQ(r.cpu->delivered.size(), 0);
}

void testSignalQueue() {
    Rig r;
    uint64_t buf = r.alloc();
    r.proc.sigActions[SIGUSR1].handler = 0x3000;
    r.proc.sigActions[SIGUSR1].flags = 0x40000000;
    CHECK_EQ(r.sys(Sys::tkill, r.t->tid, SIGUSR1), 0);
    CHECK((r.t->sigPending.load() >> (SIGUSR1 - 1)) & 1);
    CHECK(r.t->ctx->attn.load() & kAttnSignal);
    CHECK(r.proc.deliverPending(*r.t));
    CHECK_EQ(r.cpu->delivered.size(), 1);
    CHECK_EQ(r.t->sigPending.load(), 0);
    CHECK(!(r.t->ctx->attn.load() & kAttnSignal));
    CHECK(!((r.t->sigMask >> (SIGUSR1 - 1)) & 1));

    r.proc.sigActions[SIGUSR2].handler = 0x3100;
    r.t->sigMask = 1ull << (SIGUSR2 - 1);
    CHECK_EQ(r.sys(Sys::tgkill, r.proc.pid(), r.t->tid, SIGUSR2), 0);
    CHECK(!r.proc.deliverPending(*r.t));
    CHECK(!(r.t->ctx->attn.load() & kAttnSignal));
    uint64_t set = 1ull << (SIGUSR2 - 1);
    CHECK(r.proc.mem.write(buf, &set, 8));
    CHECK_EQ(r.sys(Sys::rt_sigprocmask, 1, buf, 0, 8), 0);
    CHECK(r.t->ctx->attn.load() & kAttnSignal);
    CHECK(r.proc.deliverPending(*r.t));
    CHECK_EQ(r.cpu->delivered.size(), 2);
    CHECK_EQ(r.cpu->delivered[1].info.sig, SIGUSR2);

    r.proc.sigActions[SIGUSR1].handler = 1;
    CHECK_EQ(r.sys(Sys::kill, r.proc.pid(), SIGUSR1), 0);
    CHECK_EQ(r.t->sigPending.load(), 0);
    CHECK_EQ(r.sys(Sys::kill, r.proc.pid(), SIGCHLD), 0);
    CHECK(!r.proc.exiting());
    CHECK_EQ(r.sys(Sys::kill, r.proc.pid(), 0), 0);
    CHECK_EQ(r.sys(Sys::kill, r.proc.pid(), 65), -EINVAL);
    CHECK_EQ(r.sys(Sys::tkill, 123456, SIGUSR1), -ESRCH);
    CHECK_EQ(r.sys(Sys::kill, r.proc.pid() + 100000, SIGUSR1), -ESRCH);
    CHECK_EQ(r.sys(Sys::kill, r.proc.pid(), SIGTERM), 0);
    CHECK(r.proc.exiting());
    CHECK_EQ(r.proc.exitCode(), 128 + SIGTERM);
}

void testSigaction() {
    Rig r;
    uint64_t buf = r.alloc();
    uint32_t act[5] = {0x4000, 0x04000000, 0x4100, 0x00000040, 0};
    CHECK(r.proc.mem.write(buf, act, sizeof act));
    CHECK_EQ(r.sys(Sys::rt_sigaction, SIGUSR1, buf, 0, 8), 0);
    CHECK_EQ(r.proc.sigActions[SIGUSR1].handler, 0x4000);
    CHECK_EQ(r.proc.sigActions[SIGUSR1].restorer, 0x4100);
    CHECK_EQ(r.proc.sigActions[SIGUSR1].mask, 0x40);
    CHECK_EQ(r.sys(Sys::rt_sigaction, SIGUSR1, 0, buf + 64, 8), 0);
    uint32_t old[5] = {};
    CHECK(r.proc.mem.read(buf + 64, old, sizeof old));
    CHECK_EQ(old[0], 0x4000);
    CHECK_EQ(old[2], 0x4100);
    CHECK_EQ(r.sys(Sys::rt_sigaction, SIGKILL, buf, 0, 8), -EINVAL);
    CHECK_EQ(r.sys(Sys::rt_sigaction, 0, buf, 0, 8), -EINVAL);
    CHECK_EQ(r.sys(Sys::rt_sigaction, SIGUSR1, buf, 0, 4), -EINVAL);
}

void testClone() {
    int pfd[2];
    CHECK(pipe(pfd) == 0);
    uint64_t area = 0;
    constexpr uint64_t kFlags = 0x100 | 0x200 | 0x400 | 0x800 | 0x10000 | 0x40000 | 0x80000 | 0x100000 | 0x200000 | 0x1000000;
    int64_t cloneRet = 0;
    uint32_t seenPtid = 0, seenCtid = 0;
    Rig r([&](Process& p, GuestThread& t, FakeCtx& f) -> StopInfo {
        if (!t.isMain) {
            CHECK_EQ(f.tlsv, 0x1234);
            CHECK_EQ(f.sp(), area + 4096);
            CHECK_EQ(f.r[0], 0);
            CHECK(t.tid != p.pid());
            sysOn(p, t, Sys::write, pfd[1], area + 64, 1);
            sysOn(p, t, Sys::exit, 0);
            return StopInfo();
        }
        uint64_t ctid = area, ptid = area + 4, tmo = area + 128;
        cloneRet = sysOn(p, t, Sys::clone, kFlags, area + 4096, ptid, 0x1234, ctid);
        if (cloneRet <= 0) {
            sysOn(p, t, Sys::exit_group, 90);
            return StopInfo();
        }
        p.mem.read(ptid, &seenPtid, 4);
        p.mem.read(ctid, &seenCtid, 4);
        uint32_t two[2] = {1, 0};
        p.mem.write(tmo, two, 8);
        for (int i = 0; i < 10; ++i) {
            uint32_t v = 0;
            p.mem.read(ctid, &v, 4);
            if (v == 0) break;
            sysOn(p, t, Sys::futex, ctid, 0x80, v, tmo, 0, 0);
        }
        sysOn(p, t, Sys::exit_group, 0);
        return StopInfo();
    });
    area = r.alloc(8192);
    char one = 'k';
    CHECK(r.proc.mem.write(area + 64, &one, 1));
    CHECK_EQ(r.start(), 0);
    CHECK(cloneRet > 0);
    CHECK_EQ(seenPtid, cloneRet);
    CHECK(r.rd32(area) == 0);
    CHECK(r.proc.threads().size() == 2);
    char got = 0;
    CHECK_EQ(read(pfd[0], &got, 1), 1);
    CHECK_EQ(got, 'k');
    close(pfd[0]);
    close(pfd[1]);
    (void)seenCtid;
}

void testCloneRejects() {
    Rig r;
    CHECK_EQ(r.sys(Sys::clone, 17, 0, 0, 0, 0), -EINVAL);
    CHECK_EQ(r.sys(Sys::clone, 0x100 | 0x800 | 0x10000 | 0x20000, 0, 0, 0, 0), -EINVAL);
    CHECK_EQ(r.sys(Sys::clone, 0x100 | 0x800 | 0x10000 | 0x100000, 0, 0x10, 0, 0), -EFAULT);
    CHECK_EQ(r.proc.threads().size(), 1);
}

void testThunk() {
    Rig r;
    CHECK(r.proc.thunks.ready());
    int calls = 0;
    uint64_t addr = r.proc.thunks.add("add", "i:ii", [&](ThunkCall& c) {
        calls++;
        c.setI32(c.i32(0) + c.i32(1));
    });
    CHECK(addr != 0);
    CHECK_EQ(addr % 4, 0);
    CHECK(r.proc.thunks.contains(addr));
    CHECK_EQ(r.proc.thunks.find("add"), addr);
    CHECK_EQ(r.proc.thunks.find("nope"), 0);
    const ThunkEntry* e = r.proc.thunks.at(addr);
    CHECK(e != nullptr);
    if (!e) return;
    auto* f = static_cast<FakeCtx*>(r.t->ctx.get());
    f->r[0] = 40;
    f->r[1] = 2;
    r.proc.invokeThunk(*r.t, *e);
    CHECK_EQ(calls, 1);
    CHECK_EQ(f->r[0], 42);
    CHECK(!ThunkSig::parse("bogus").valid);
    CHECK(ThunkSig::parse("v:").valid);
}

void testCodeEpoch() {
    Rig r;
    uint64_t base = r.alloc(3 * 4096);
    uint64_t e0 = r.proc.codeEpoch();
    r.proc.invalidateCode(base, 16);
    CHECK_EQ(r.proc.codeEpoch(), e0);
    r.proc.noteDecoded(base + 100);
    r.proc.invalidateCode(base + 2 * 4096, 16);
    CHECK_EQ(r.proc.codeEpoch(), e0);
    r.proc.invalidateCode(base + 4000, 200);
    CHECK_EQ(r.proc.codeEpoch(), e0 + 1);
    CHECK(r.t->ctx->attn.load() & kAttnFlush);
    r.proc.invalidateCode(base, 16);
    CHECK_EQ(r.proc.codeEpoch(), e0 + 1);
    r.proc.noteDecoded(base + 4096);
    CHECK_EQ(r.proc.mem.unmap(base + 4096, 4096), 0);
    CHECK_EQ(r.proc.codeEpoch(), e0 + 2);
}

void testRegistry() {
    clearCpuBackends();
    CHECK(findCpuBackend(kEmArm) == nullptr);
    CpuBackend b;
    b.elfMachine = kEmArm;
    b.isa = Isa::Arm;
    b.name = "fake";
    b.makeCpu = [] { return std::make_unique<FakeCpu>(); };
    b.makeAbi = [] { return makeA32SyscallAbi(); };
    registerCpuBackend(b);
    const CpuBackend* f = findCpuBackend(kEmArm);
    CHECK(f != nullptr);
    CHECK(f && f->name == "fake");
    b.name = "second";
    registerCpuBackend(b);
    CHECK(findCpuBackend(kEmArm)->name == "second");
    CHECK(findCpuBackend(kEmX86_64) == nullptr);
    clearCpuBackends();
    CHECK(findCpuBackend(kEmArm) == nullptr);
}

}  // namespace

void runCoreTests() {
    RUN_TEST(testSyscallTable());
    RUN_TEST(testIo());
    RUN_TEST(testOpenFlags());
    RUN_TEST(testMemory());
    RUN_TEST(testTimeAndUname());
    RUN_TEST(testUnknownSyscalls());
    RUN_TEST(testIdsAndFutex());
    RUN_TEST(testPrepareStartRejects());
    RUN_TEST(testExitCodes());
    RUN_TEST(testFaultHandler());
    RUN_TEST(testFaultWhileBlockedKills());
    RUN_TEST(testSignalQueue());
    RUN_TEST(testSigaction());
    RUN_TEST(testClone());
    RUN_TEST(testCloneRejects());
    RUN_TEST(testThunk());
    RUN_TEST(testCodeEpoch());
    RUN_TEST(testRegistry());
}

void runStartFrameTest(const std::string& fixtureDir) { RUN_TEST(testStartFrame(fixtureDir)); }

}  // namespace vxtest
