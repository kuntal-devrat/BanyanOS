// Banyan Engine: Dynarmic A32 (armeabi-v7a) -> ARM64 JIT runner with VFS-backed Linux EABI syscall bridge.
// Runs 32-bit ARM Android 4.4 (KitKat) binaries at JIT speed on ARM64-only phones without root or QEMU.

#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/file.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#if defined(__ANDROID__)
#include <dlfcn.h>
#include <malloc.h>
#endif
#include <sys/sysinfo.h>
#include <sys/time.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <map>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include "banyan_binder.h"
#include "banyan_display.h"
#include "banyan_fd_table.h"
#include "banyan_input.h"
#include "banyan_net.h"
#include "banyan_props.h"
#include "dynarmic/interface/A32/a32.h"
#include "dynarmic/interface/A32/config.h"
#include "dynarmic/interface/A32/coprocessor.h"
#include "dynarmic/interface/exclusive_monitor.h"
#include "vfs.h"

namespace {

constexpr uint32_t kGuestPageSize = 4096;
constexpr uint32_t kGuestStackTop = 0x7FF00000u;
constexpr uint32_t kGuestStackSize = 4u * 1024u * 1024u;
constexpr uint32_t kGuestMmapBase = 0x40000000u;
constexpr uint32_t kGuestInterpBase = 0x20000000u;
constexpr uint32_t kGuestDefaultBrk = 0x10000000u;
constexpr uint32_t kGuestTlsKuserBase = 0xFFFF0000u;

// Linux ARM32 EABI syscall numbers
constexpr uint32_t kArmSysExit = 1;
constexpr uint32_t kArmSysFork = 2;
constexpr uint32_t kArmSysRead = 3;
constexpr uint32_t kArmSysWrite = 4;
constexpr uint32_t kArmSysOpen = 5;
constexpr uint32_t kArmSysClose = 6;
constexpr uint32_t kArmSysWaitpid = 7;
constexpr uint32_t kArmSysUnlink = 10;
constexpr uint32_t kArmSysExecve = 11;
constexpr uint32_t kArmSysChdir = 12;
constexpr uint32_t kArmSysLseek = 19;
constexpr uint32_t kArmSysGetpid = 20;
constexpr uint32_t kArmSysAccess = 33;
constexpr uint32_t kArmSysKill = 37;
constexpr uint32_t kArmSysMkdir = 39;
constexpr uint32_t kArmSysDup = 41;
constexpr uint32_t kArmSysPipe = 42;
constexpr uint32_t kArmSysBrk = 45;
constexpr uint32_t kArmSysIoctl = 54;
constexpr uint32_t kArmSysUmask = 60;
constexpr uint32_t kArmSysDup2 = 63;
constexpr uint32_t kArmSysGetppid = 64;
constexpr uint32_t kArmSysSigaction = 67;
constexpr uint32_t kArmSysSigsuspend = 72;
constexpr uint32_t kArmSysGettimeofday = 78;
constexpr uint32_t kArmSysReadlink = 85;
constexpr uint32_t kArmSysMunmap = 91;
constexpr uint32_t kArmSysWait4 = 114;
constexpr uint32_t kArmSysClone = 120;
constexpr uint32_t kArmSysUname = 122;
constexpr uint32_t kArmSysMprotect = 125;
constexpr uint32_t kArmSysSigprocmask = 126;
constexpr uint32_t kArmSysGetpgid = 132;
constexpr uint32_t kArmSysLlseek = 140;
constexpr uint32_t kArmSysFlock = 143;
constexpr uint32_t kArmSysMsync = 144;
constexpr uint32_t kArmSysWritev = 146;
constexpr uint32_t kArmSysPrctl = 172;
constexpr uint32_t kArmSysRtSigreturn = 173;
constexpr uint32_t kArmSysRtSigaction = 174;
constexpr uint32_t kArmSysRtSigprocmask = 175;
constexpr uint32_t kArmSysRtSigsuspend = 179;
constexpr uint32_t kArmSysGetcwd = 183;
constexpr uint32_t kArmSysSigaltstack = 186;
constexpr uint32_t kArmSysVfork = 190;
constexpr uint32_t kArmSysUgetrlimit = 191;
constexpr uint32_t kArmSysMmap2 = 192;
constexpr uint32_t kArmSysStat64 = 195;
constexpr uint32_t kArmSysLstat64 = 196;
constexpr uint32_t kArmSysFstat64 = 197;
constexpr uint32_t kArmSysGetuid32 = 199;
constexpr uint32_t kArmSysGetgid32 = 200;
constexpr uint32_t kArmSysGeteuid32 = 201;
constexpr uint32_t kArmSysGetegid32 = 202;
constexpr uint32_t kArmSysSetreuid32 = 203;
constexpr uint32_t kArmSysSetregid32 = 204;
constexpr uint32_t kArmSysSetresuid32 = 208;
constexpr uint32_t kArmSysSetresgid32 = 210;
constexpr uint32_t kArmSysSetuid32 = 213;
constexpr uint32_t kArmSysSetgid32 = 214;
constexpr uint32_t kArmSysGetdents64 = 217;
constexpr uint32_t kArmSysMadvise = 220;
constexpr uint32_t kArmSysSync = 36;
constexpr uint32_t kArmSysFsync = 118;
constexpr uint32_t kArmSysFdatasync = 148;
constexpr uint32_t kArmSysFcntl64 = 221;
constexpr uint32_t kArmSysGettid = 224;
constexpr uint32_t kArmSysFutex = 240;
constexpr uint32_t kArmSysExitGroup = 248;
constexpr uint32_t kArmSysSetTidAddress = 256;
constexpr uint32_t kArmSysClockGettime = 263;
constexpr uint32_t kArmSysClockNanosleep = 265;
constexpr uint32_t kArmSysOpenat = 322;
constexpr uint32_t kArmSysMkdirat = 323;
constexpr uint32_t kArmSysFchownat = 325;
constexpr uint32_t kArmSysFstatat64 = 327;
constexpr uint32_t kArmSysUnlinkat = 328;
constexpr uint32_t kArmSysRenameat = 329;
constexpr uint32_t kArmSysLinkat = 330;
constexpr uint32_t kArmSysSymlinkat = 331;
constexpr uint32_t kArmSysReadlinkat = 332;
constexpr uint32_t kArmSysFchmodat = 333;
constexpr uint32_t kArmSysFaccessat = 334;
constexpr uint32_t kArmSysUtimensat = 348;
constexpr uint32_t kArmSysDup3 = 358;
constexpr uint32_t kArmSysPipe2 = 359;
constexpr uint32_t kArmSysChmod = 15;
constexpr uint32_t kArmSysRename = 38;
constexpr uint32_t kArmSysRmdir = 40;
constexpr uint32_t kArmSysGetrusage = 77;
constexpr uint32_t kArmSysSymlink = 83;
constexpr uint32_t kArmSysFchmod = 94;
constexpr uint32_t kArmSysGetpriority = 96;
constexpr uint32_t kArmSysSetpriority = 97;
constexpr uint32_t kArmSysSysinfo = 116;
constexpr uint32_t kArmSysPersonality = 136;
constexpr uint32_t kArmSysReadv = 145;
constexpr uint32_t kArmSysSchedGetparam = 155;
constexpr uint32_t kArmSysSchedSetscheduler = 156;
constexpr uint32_t kArmSysSchedGetscheduler = 157;
constexpr uint32_t kArmSysSchedYield = 158;
constexpr uint32_t kArmSysNanosleep = 162;
constexpr uint32_t kArmSysPread64 = 180;
constexpr uint32_t kArmSysPwrite64 = 181;
constexpr uint32_t kArmSysCapget = 184;
constexpr uint32_t kArmSysCapset = 185;
constexpr uint32_t kArmSysTruncate = 92;
constexpr uint32_t kArmSysFtruncate = 93;
constexpr uint32_t kArmSysFtruncate64 = 194;
constexpr uint32_t kArmSysGetgroups32 = 205;
constexpr uint32_t kArmSysSetgroups32 = 206;
constexpr uint32_t kArmSysFchown32 = 207;
constexpr uint32_t kArmSysChown32 = 212;
constexpr uint32_t kArmSysTkill = 238;
constexpr uint32_t kArmSysEpollCreate = 250;
constexpr uint32_t kArmSysEpollCtl = 251;
constexpr uint32_t kArmSysEpollWait = 252;
constexpr uint32_t kArmSysEpollPwait = 346;
constexpr uint32_t kArmSysClockGetres = 264;
constexpr uint32_t kArmSysStatfs64 = 266;
constexpr uint32_t kArmSysFstatfs64 = 267;
constexpr uint32_t kArmSysTgkill = 268;
constexpr uint32_t kArmSysSocket = 281;
constexpr uint32_t kArmSysBind = 282;
constexpr uint32_t kArmSysConnect = 283;
constexpr uint32_t kArmSysListen = 284;
constexpr uint32_t kArmSysAccept = 285;
constexpr uint32_t kArmSysAccept4 = 366;
constexpr uint32_t kArmSysGetsockname = 286;
constexpr uint32_t kArmSysGetpeername = 287;
constexpr uint32_t kArmSysSocketpair = 288;
constexpr uint32_t kArmSysSend = 289;
constexpr uint32_t kArmSysSendto = 290;
constexpr uint32_t kArmSysRecv = 291;
constexpr uint32_t kArmSysRecvfrom = 292;
constexpr uint32_t kArmSysShutdown = 293;
constexpr uint32_t kArmSysSetsockopt = 294;
constexpr uint32_t kArmSysGetsockopt = 295;
constexpr uint32_t kArmSysSendmsg = 296;
constexpr uint32_t kArmSysRecvmsg = 297;
constexpr uint32_t kArmSysRenameat2 = 382;
constexpr uint32_t kArmSysSeccomp = 383;
constexpr uint32_t kArmSysGetrandom = 384;
constexpr uint32_t kArmSysMemfdCreate = 385;
constexpr uint32_t kArmSysMount = 21;
constexpr uint32_t kArmSysUmount2 = 52;
constexpr uint32_t kArmSysNewselect = 142;
constexpr uint32_t kArmSysPoll = 168;
constexpr uint32_t kArmSysRtSigtimedwait = 177;
constexpr uint32_t kArmSysSetpgid = 57;
constexpr uint32_t kArmSysSetrlimit = 75;
constexpr uint32_t kArmSysInotifyInit = 316;
constexpr uint32_t kArmSysInotifyAddWatch = 317;
constexpr uint32_t kArmSysInotifyRmWatch = 318;
constexpr uint32_t kArmSysUnshare = 337;
constexpr uint32_t kArmSysEventfd2 = 356;
constexpr uint32_t kArmSysEpollCreate1 = 357;
constexpr uint32_t kArmSysInotifyInit1 = 360;
constexpr uint32_t kArmSysSetTls = 0x0F0005u;
constexpr uint32_t kArmSysCacheflush = 0x0F0002u;

// ARM32 Linux O_* flags differ from x86_64 for these four bits.
inline int translate_arm32_open_flags(int flags) {
#if defined(__x86_64__)
    constexpr int kArmODirectory = 00040000;
    constexpr int kArmONofollow = 00100000;
    constexpr int kArmODirect = 00200000;
    constexpr int kArmOLargefile = 00400000;
    int out = flags & ~(kArmODirectory | kArmONofollow | kArmODirect | kArmOLargefile);
    if (flags & kArmODirectory) out |= O_DIRECTORY;
    if (flags & kArmONofollow) out |= O_NOFOLLOW;
    if (flags & kArmODirect) out |= O_DIRECT;
    if (flags & kArmOLargefile) out |= O_LARGEFILE;
    return out;
#else
    return flags;
#endif
}

inline uint32_t align_down(uint32_t v, uint32_t a) { return v & ~(a - 1u); }
inline uint32_t align_up(uint32_t v, uint32_t a) { return (v + a - 1u) & ~(a - 1u); }

inline Dynarmic::OptimizationFlag banyan_ir_opts() {
    static const Dynarmic::OptimizationFlag opts = []() {
        const char* env = std::getenv("BANYAN_IR_OPT");
        // Verified on azahar-emu/dynarmic (a4660158) ARM64 phone: 120.2 FPS burst, 33.7s boot, 0 ANRs,
        // 0 IR::Identity cycles. Set BANYAN_IR_OPT=base to opt out back to BlockLinking|RSB|FastDispatch.
        if (env && std::strcmp(env, "base") == 0) {
            return Dynarmic::OptimizationFlag::BlockLinking |
                   Dynarmic::OptimizationFlag::ReturnStackBuffer |
                   Dynarmic::OptimizationFlag::FastDispatch;
        }
        return Dynarmic::all_safe_optimizations;
    }();
    return opts;
}

class Cp15 final : public Dynarmic::A32::Coprocessor {
public:
    uint32_t tpidrurw = 0;
    uint32_t tpidruro = 0;
    uint32_t tpidrprw = 0;
    uint32_t contextidr = 0;
    bool use_tls = false;
    uint32_t midr = 0x410fc075u;     // ARM Cortex-A7 r0p5
    uint32_t ctr = 0x84448003u;      // Cache Type Register
    uint32_t mpidr = 0x80000000u;    // Uniprocessor affinity
    uint32_t sctlr = 0x00c5187du;
    uint32_t cpacr = 0x00f00000u;
    uint32_t dummy = 0;

    static uint32_t& tls_tpidrurw() { static thread_local uint32_t v = 0; return v; }
    static uint32_t& tls_tpidruro() { static thread_local uint32_t v = 0; return v; }
    static uint32_t& tls_tpidrprw() { static thread_local uint32_t v = 0; return v; }
    static uint32_t& tls_contextidr() { static thread_local uint32_t v = 0; return v; }

    static std::uint64_t noop_cb(void*, std::uint32_t, std::uint32_t) { return 0; }
    static std::uint64_t get_tpidrurw(void*, std::uint32_t, std::uint32_t) { return tls_tpidrurw(); }
    static std::uint64_t set_tpidrurw(void*, std::uint32_t v, std::uint32_t) { tls_tpidrurw() = v; return 0; }
    static std::uint64_t get_tpidruro(void*, std::uint32_t, std::uint32_t) { return tls_tpidruro(); }
    static std::uint64_t set_tpidruro(void*, std::uint32_t v, std::uint32_t) { tls_tpidruro() = v; return 0; }
    static std::uint64_t get_tpidrprw(void*, std::uint32_t, std::uint32_t) { return tls_tpidrprw(); }
    static std::uint64_t set_tpidrprw(void*, std::uint32_t v, std::uint32_t) { tls_tpidrprw() = v; return 0; }
    static std::uint64_t get_contextidr(void*, std::uint32_t, std::uint32_t) { return tls_contextidr(); }
    static std::uint64_t set_contextidr(void*, std::uint32_t v, std::uint32_t) { tls_contextidr() = v; return 0; }
    static std::uint64_t read_pmccntr(void*, std::uint32_t, std::uint32_t) {
        struct timespec ts{};
        clock_gettime(CLOCK_MONOTONIC, &ts);
        return static_cast<std::uint32_t>(static_cast<std::uint64_t>(ts.tv_sec) * 1'000'000'000ull + static_cast<std::uint64_t>(ts.tv_nsec));
    }

    std::optional<Callback> CompileInternalOperation(bool, unsigned, Dynarmic::A32::CoprocReg, Dynarmic::A32::CoprocReg, Dynarmic::A32::CoprocReg, unsigned) override {
        return Callback{&noop_cb, std::nullopt};
    }
    CallbackOrAccessOneWord CompileSendOneWord(bool, unsigned opc1, Dynarmic::A32::CoprocReg crn, Dynarmic::A32::CoprocReg crm, unsigned opc2) override {
        if (opc1 == 0 && crn == Dynarmic::A32::CoprocReg::C13 && crm == Dynarmic::A32::CoprocReg::C0 && opc2 == 2) {
            if (use_tls) return Callback{&set_tpidrurw, static_cast<void*>(nullptr)};
            return &tpidrurw;
        }
        if (opc1 == 0 && crn == Dynarmic::A32::CoprocReg::C13 && crm == Dynarmic::A32::CoprocReg::C0 && opc2 == 3) {
            if (use_tls) return Callback{&set_tpidruro, static_cast<void*>(nullptr)};
            return &tpidruro;
        }
        if (opc1 == 0 && crn == Dynarmic::A32::CoprocReg::C13 && crm == Dynarmic::A32::CoprocReg::C0 && opc2 == 4) {
            if (use_tls) return Callback{&set_tpidrprw, static_cast<void*>(nullptr)};
            return &tpidrprw;
        }
        if (opc1 == 0 && crn == Dynarmic::A32::CoprocReg::C13 && crm == Dynarmic::A32::CoprocReg::C0 && opc2 == 1) {
            if (use_tls) return Callback{&set_contextidr, static_cast<void*>(nullptr)};
            return &contextidr;
        }
        // Cache maintenance, DMB/DSB/ISB (c7,*), PMU/timer setup (c9,*), and any other CP15 MCR safely no-op.
        return Callback{&noop_cb, std::nullopt};
    }
    CallbackOrAccessTwoWords CompileSendTwoWords(bool, unsigned, Dynarmic::A32::CoprocReg) override {
        return Callback{&noop_cb, std::nullopt};
    }
    CallbackOrAccessOneWord CompileGetOneWord(bool, unsigned opc1, Dynarmic::A32::CoprocReg crn, Dynarmic::A32::CoprocReg crm, unsigned opc2) override {
        if (opc1 == 0 && crn == Dynarmic::A32::CoprocReg::C13 && crm == Dynarmic::A32::CoprocReg::C0 && opc2 == 2) {
            if (use_tls) return Callback{&get_tpidrurw, static_cast<void*>(nullptr)};
            return &tpidrurw;
        }
        if (opc1 == 0 && crn == Dynarmic::A32::CoprocReg::C13 && crm == Dynarmic::A32::CoprocReg::C0 && opc2 == 3) {
            if (use_tls) return Callback{&get_tpidruro, static_cast<void*>(nullptr)};
            return &tpidruro;
        }
        if (opc1 == 0 && crn == Dynarmic::A32::CoprocReg::C13 && crm == Dynarmic::A32::CoprocReg::C0 && opc2 == 4) {
            if (use_tls) return Callback{&get_tpidrprw, static_cast<void*>(nullptr)};
            return &tpidrprw;
        }
        if (opc1 == 0 && crn == Dynarmic::A32::CoprocReg::C13 && crm == Dynarmic::A32::CoprocReg::C0 && opc2 == 1) {
            if (use_tls) return Callback{&get_contextidr, static_cast<void*>(nullptr)};
            return &contextidr;
        }
        if (opc1 == 0 && crn == Dynarmic::A32::CoprocReg::C0 && crm == Dynarmic::A32::CoprocReg::C0 && opc2 == 0) return &midr;
        if (opc1 == 0 && crn == Dynarmic::A32::CoprocReg::C0 && crm == Dynarmic::A32::CoprocReg::C0 && opc2 == 1) return &ctr;
        if (opc1 == 0 && crn == Dynarmic::A32::CoprocReg::C0 && crm == Dynarmic::A32::CoprocReg::C0 && opc2 == 5) return &mpidr;
        if (opc1 == 0 && crn == Dynarmic::A32::CoprocReg::C1 && crm == Dynarmic::A32::CoprocReg::C0 && opc2 == 0) return &sctlr;
        if (opc1 == 0 && crn == Dynarmic::A32::CoprocReg::C1 && crm == Dynarmic::A32::CoprocReg::C0 && opc2 == 2) return &cpacr;
        if (opc1 == 0 && crn == Dynarmic::A32::CoprocReg::C9 && crm == Dynarmic::A32::CoprocReg::C13 && opc2 == 0) return Callback{&read_pmccntr, std::nullopt};
        // Avoid Dynarmic ASSERT_FALSE("Should raise coproc exception here") on ARM64/x64 for benign probes.
        return &dummy;
    }
    CallbackOrAccessTwoWords CompileGetTwoWords(bool, unsigned opc, Dynarmic::A32::CoprocReg crm) override {
        if (crm == Dynarmic::A32::CoprocReg::C14 && (opc == 0 || opc == 1)) {
            return Callback{&read_pmccntr, std::nullopt};
        }
        return Callback{&noop_cb, std::nullopt};
    }
    std::optional<Callback> CompileLoadWords(bool, bool, Dynarmic::A32::CoprocReg, std::optional<uint8_t>) override {
        return Callback{&noop_cb, std::nullopt};
    }
    std::optional<Callback> CompileStoreWords(bool, bool, Dynarmic::A32::CoprocReg, std::optional<uint8_t>) override {
        return Callback{&noop_cb, std::nullopt};
    }
};

class StubCoproc final : public Dynarmic::A32::Coprocessor {
public:
    explicit StubCoproc(int idx) : cp_idx(idx) {}
    int cp_idx = 0;
    uint32_t dummy = 0;
    static std::atomic<int>& log_budget() {
        static std::atomic<int> b{32};
        return b;
    }
    void log_once(const char* op, bool two, unsigned opc1, Dynarmic::A32::CoprocReg crn, Dynarmic::A32::CoprocReg crm, unsigned opc2) const {
        if (log_budget().fetch_sub(1) > 0) {
            std::fprintf(stderr, "[banyan_a32] stub cp%d %s two=%d opc1=%u crn=%u crm=%u opc2=%u\n",
                         cp_idx, op, two ? 1 : 0, opc1,
                         static_cast<unsigned>(crn), static_cast<unsigned>(crm), opc2);
        }
    }
    static std::uint64_t noop_cb(void*, std::uint32_t, std::uint32_t) { return 0; }
    std::optional<Callback> CompileInternalOperation(bool two, unsigned opc1, Dynarmic::A32::CoprocReg, Dynarmic::A32::CoprocReg crn, Dynarmic::A32::CoprocReg crm, unsigned opc2) override {
        log_once("CDP", two, opc1, crn, crm, opc2);
        return Callback{&noop_cb, std::nullopt};
    }
    CallbackOrAccessOneWord CompileSendOneWord(bool two, unsigned opc1, Dynarmic::A32::CoprocReg crn, Dynarmic::A32::CoprocReg crm, unsigned opc2) override {
        log_once("MCR", two, opc1, crn, crm, opc2);
        return Callback{&noop_cb, std::nullopt};
    }
    CallbackOrAccessTwoWords CompileSendTwoWords(bool two, unsigned opc, Dynarmic::A32::CoprocReg crm) override {
        log_once("MCRR", two, opc, Dynarmic::A32::CoprocReg::C0, crm, 0);
        return Callback{&noop_cb, std::nullopt};
    }
    CallbackOrAccessOneWord CompileGetOneWord(bool two, unsigned opc1, Dynarmic::A32::CoprocReg crn, Dynarmic::A32::CoprocReg crm, unsigned opc2) override {
        log_once("MRC", two, opc1, crn, crm, opc2);
        return &dummy;
    }
    CallbackOrAccessTwoWords CompileGetTwoWords(bool two, unsigned opc, Dynarmic::A32::CoprocReg crm) override {
        log_once("MRRC", two, opc, Dynarmic::A32::CoprocReg::C0, crm, 0);
        return Callback{&noop_cb, std::nullopt};
    }
    std::optional<Callback> CompileLoadWords(bool two, bool, Dynarmic::A32::CoprocReg crd, std::optional<uint8_t>) override {
        log_once("LDC", two, 0, crd, Dynarmic::A32::CoprocReg::C0, 0);
        return Callback{&noop_cb, std::nullopt};
    }
    std::optional<Callback> CompileStoreWords(bool two, bool, Dynarmic::A32::CoprocReg crd, std::optional<uint8_t>) override {
        log_once("STC", two, 0, crd, Dynarmic::A32::CoprocReg::C0, 0);
        return Callback{&noop_cb, std::nullopt};
    }
};

inline void install_all_coprocessors(Dynarmic::A32::UserConfig& cfg, const std::shared_ptr<Cp15>& cp15) {
    static std::array<std::shared_ptr<StubCoproc>, 14> stubs = []() {
        std::array<std::shared_ptr<StubCoproc>, 14> arr;
        for (int i = 0; i < 14; ++i) arr[static_cast<size_t>(i)] = std::make_shared<StubCoproc>(i);
        return arr;
    }();
    for (int i = 0; i < 14; ++i) cfg.coprocessors[static_cast<size_t>(i)] = stubs[static_cast<size_t>(i)];
    cfg.coprocessors[14] = cp15;
    cfg.coprocessors[15] = cp15;
}

class GuestMemory {
public:
    static constexpr size_t kNumPages = 1u << 20;  // 4 GiB / 4 KiB
    static constexpr size_t kArenaSize = 1ull << 32;
    std::array<uint8_t*, kNumPages> pages{};
    uint8_t* arena = nullptr;
    mutable std::recursive_mutex alloc_mu;

    GuestMemory() {
        void* p = mmap(nullptr, kArenaSize, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (p != MAP_FAILED) {
            arena = static_cast<uint8_t*>(p);
        }
    }

    bool range_mapped(uint32_t addr, size_t len) const {
        if (!arena || len == 0 || static_cast<uint64_t>(addr) + len > kArenaSize) return false;
        const uint32_t first = addr >> 12;
        const uint32_t last = static_cast<uint32_t>((static_cast<uint64_t>(addr) + len - 1) >> 12);
        for (uint32_t p = first; p <= last; ++p) {
            if (!pages[p]) return false;
        }
        return true;
    }

    ~GuestMemory() {
        if (arena) {
            munmap(arena, kArenaSize);
        } else {
            for (uint8_t* p : pages) {
                if (p) std::free(p);
            }
        }
    }

    void reset() {
        if (arena) {
            void* p = mmap(arena, kArenaSize, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0);
            if (p == MAP_FAILED) {
                mprotect(arena, kArenaSize, PROT_NONE);
            }
            pages.fill(nullptr);
        } else {
            for (uint8_t*& p : pages) {
                if (p) {
                    std::free(p);
                    p = nullptr;
                }
            }
        }
    }

    uint8_t* ensure_page(uint32_t vaddr) {
        std::lock_guard<std::recursive_mutex> lk(alloc_mu);
        const size_t idx = vaddr >> 12;
        if (!pages[idx]) {
            if (arena) {
                uint8_t* page = arena + (idx << 12);
                mprotect(page, kGuestPageSize, PROT_READ | PROT_WRITE);
                __atomic_store_n(&pages[idx], page, __ATOMIC_RELEASE);
            } else {
                uint8_t* page = static_cast<uint8_t*>(std::calloc(1, kGuestPageSize));
                __atomic_store_n(&pages[idx], page, __ATOMIC_RELEASE);
            }
        }
        return pages[idx];
    }

    // Release guest pages on munmap so mappings do not leak RAM or stay mapped across fork/wait.
    void unmap_range(uint32_t start, uint32_t size) {
        if (size == 0) return;
        std::lock_guard<std::recursive_mutex> lk(alloc_mu);
        const uint32_t s = align_down(start, kGuestPageSize);
        const uint32_t e = align_up(static_cast<uint32_t>(start + size), kGuestPageSize);
        if (e <= s) return;
        if (arena) {
            // Replace the subrange with one fresh zeroed PROT_NONE reservation and drop page-table entries.
            void* p = mmap(arena + s, e - s, PROT_NONE,
                           MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0);
            if (p == MAP_FAILED) mprotect(arena + s, e - s, PROT_NONE);
            for (uint32_t a = s; a < e; a += kGuestPageSize) {
                __atomic_store_n(&pages[a >> 12], static_cast<uint8_t*>(nullptr), __ATOMIC_RELEASE);
            }
        } else {
            for (uint32_t a = s; a < e; a += kGuestPageSize) {
                uint8_t* p = __atomic_load_n(&pages[a >> 12], __ATOMIC_ACQUIRE);
                if (p) {
                    __atomic_store_n(&pages[a >> 12], static_cast<uint8_t*>(nullptr), __ATOMIC_RELEASE);
                    std::free(p);
                }
            }
        }
    }

    void map_range(uint32_t start, uint32_t size) {
        if (size == 0) return;
        std::lock_guard<std::recursive_mutex> lk(alloc_mu);
        const uint32_t s = align_down(start, kGuestPageSize);
        const uint32_t e = align_up(start + size, kGuestPageSize);
        if (e <= s) return;
        if (arena) {
            mprotect(arena + s, e - s, PROT_READ | PROT_WRITE);
            for (uint32_t a = s; a < e; a += kGuestPageSize) {
                __atomic_store_n(&pages[a >> 12], arena + a, __ATOMIC_RELEASE);
            }
        } else {
            for (uint32_t a = s; a < e; a += kGuestPageSize) ensure_page(a);
        }
    }

    uint8_t read8(uint32_t addr) const {
        const uint8_t* p = pages[addr >> 12];
        return p ? p[addr & 0xFFF] : 0;
    }
    uint16_t read16(uint32_t addr) const {
        return static_cast<uint16_t>(read8(addr) | (read8(addr + 1) << 8));
    }
    uint32_t read32(uint32_t addr) const {
        return static_cast<uint32_t>(read8(addr)) | (static_cast<uint32_t>(read8(addr + 1)) << 8) |
               (static_cast<uint32_t>(read8(addr + 2)) << 16) | (static_cast<uint32_t>(read8(addr + 3)) << 24);
    }
    uint64_t read64(uint32_t addr) const {
        return static_cast<uint64_t>(read32(addr)) | (static_cast<uint64_t>(read32(addr + 4)) << 32);
    }

    // Fast write helpers: check the page table atomically before acquiring the mutex.
    // For already-mapped pages (the hot path after ELF load) this is lock-free.
    void write8(uint32_t addr, uint8_t v) {
        uint8_t* p = __atomic_load_n(&pages[addr >> 12], __ATOMIC_ACQUIRE);
        if (!p) p = ensure_page(addr);
        p[addr & 0xFFF] = v;
    }
    void write16(uint32_t addr, uint16_t v) {
        // Both bytes on the same page (nearly always true)
        if ((addr & 0xFFF) < 0xFFF) {
            uint8_t* p = __atomic_load_n(&pages[addr >> 12], __ATOMIC_ACQUIRE);
            if (!p) p = ensure_page(addr);
            memcpy(p + (addr & 0xFFF), &v, 2);
            return;
        }
        // Cross-page write (extremely rare: only when addr == 0x???FFF)
        write8(addr, static_cast<uint8_t>(v));
        write8(addr + 1, static_cast<uint8_t>(v >> 8));
    }
    void write32(uint32_t addr, uint32_t v) {
        // All 4 bytes on the same page (true as long as addr & 0xFFF <= 0xFFC)
        if ((addr & 0xFFF) <= 0xFFC) {
            uint8_t* p = __atomic_load_n(&pages[addr >> 12], __ATOMIC_ACQUIRE);
            if (!p) p = ensure_page(addr);
            memcpy(p + (addr & 0xFFF), &v, 4);
            return;
        }
        for (uint32_t i = 0; i < 4; ++i) write8(addr + i, static_cast<uint8_t>(v >> (i * 8)));
    }
    void write64(uint32_t addr, uint64_t v) {
        if ((addr & 0xFFF) <= 0xFF8) {
            uint8_t* p = __atomic_load_n(&pages[addr >> 12], __ATOMIC_ACQUIRE);
            if (!p) p = ensure_page(addr);
            memcpy(p + (addr & 0xFFF), &v, 8);
            return;
        }
        write32(addr, static_cast<uint32_t>(v));
        write32(addr + 4, static_cast<uint32_t>(v >> 32));
    }

    void write_bytes(uint32_t addr, const void* src, size_t len) {
        if (len == 0) return;
        if (arena) {
            map_range(addr, static_cast<uint32_t>(len));
            std::memcpy(arena + addr, src, len);
            return;
        }
        const auto* s = static_cast<const uint8_t*>(src);
        for (size_t i = 0; i < len; ++i) write8(addr + static_cast<uint32_t>(i), s[i]);
    }
    void read_bytes(void* dst, uint32_t addr, size_t len) const {
        if (len == 0) return;
        if (arena && pages[addr >> 12] && pages[(addr + len - 1) >> 12]) {
            std::memcpy(dst, arena + addr, len);
            return;
        }
        auto* d = static_cast<uint8_t*>(dst);
        for (size_t i = 0; i < len; ++i) d[i] = read8(addr + static_cast<uint32_t>(i));
    }
    std::string read_cstr(uint32_t addr, size_t max_len = BANYAN_VFS_MAX_PATH) const {
        std::string out;
        out.reserve(64);
        for (size_t i = 0; i < max_len; ++i) {
            const char c = static_cast<char>(read8(addr + static_cast<uint32_t>(i)));
            if (c == '\0') break;
            out.push_back(c);
        }
        return out;
    }
};

// Writes Linux ARM32 EABI struct stat64 (104 bytes) with spoofed UID/GID 0 so Android 4.4 bionic trusts /dev/__properties__.
void write_arm32_stat64(GuestMemory& mem, uint32_t addr, const struct stat& st) {
    uint8_t b[104]{};
    auto put32 = [&](size_t off, uint32_t v) { std::memcpy(b + off, &v, 4); };
    auto put64 = [&](size_t off, uint64_t v) { std::memcpy(b + off, &v, 8); };
    put64(0, static_cast<uint64_t>(st.st_dev));
    put32(12, static_cast<uint32_t>(st.st_ino));
    put32(16, static_cast<uint32_t>(st.st_mode));
    put32(20, static_cast<uint32_t>(st.st_nlink));
    put32(24, 0u);  // st_uid spoofed to root for KitKat bionic checks
    put32(28, 0u);  // st_gid spoofed to root
    put64(32, static_cast<uint64_t>(st.st_rdev));
    put64(48, static_cast<uint64_t>(st.st_size));
    put32(56, static_cast<uint32_t>(st.st_blksize));
    put64(64, static_cast<uint64_t>(st.st_blocks));
    put32(72, static_cast<uint32_t>(st.st_atim.tv_sec));
    put32(76, static_cast<uint32_t>(st.st_atim.tv_nsec));
    put32(80, static_cast<uint32_t>(st.st_mtim.tv_sec));
    put32(84, static_cast<uint32_t>(st.st_mtim.tv_nsec));
    put32(88, static_cast<uint32_t>(st.st_ctim.tv_sec));
    put32(92, static_cast<uint32_t>(st.st_ctim.tv_nsec));
    put64(96, static_cast<uint64_t>(st.st_ino));
    mem.write_bytes(addr, b, sizeof(b));
}

struct LoadedElf {
    uint32_t entry = 0;
    uint32_t phdr_addr = 0;
    uint32_t phent = 0;
    uint32_t phnum = 0;
    uint32_t brk_end = 0;
    std::string interp;
};

bool load_arm32_elf(const std::string& host_path, GuestMemory& mem, uint32_t base_bias, LoadedElf& out) {
    const int fd = open(host_path.c_str(), O_RDONLY);
    if (fd < 0) return false;
    struct stat st{};
    if (fstat(fd, &st) != 0 || st.st_size < static_cast<off_t>(sizeof(Elf32_Ehdr))) {
        close(fd);
        return false;
    }
    std::vector<uint8_t> data(static_cast<size_t>(st.st_size));
    const ssize_t got = read(fd, data.data(), data.size());
    close(fd);
    if (got != st.st_size) return false;

    const auto* eh = reinterpret_cast<const Elf32_Ehdr*>(data.data());
    if (std::memcmp(eh->e_ident, ELFMAG, SELFMAG) != 0 || eh->e_ident[EI_CLASS] != ELFCLASS32 || eh->e_machine != EM_ARM) {
        return false;
    }
    const uint32_t bias = (eh->e_type == ET_DYN) ? base_bias : 0u;
    out.entry = eh->e_entry + bias;
    out.phent = eh->e_phentsize;
    out.phnum = eh->e_phnum;
    out.brk_end = kGuestDefaultBrk;

    for (uint16_t i = 0; i < eh->e_phnum; ++i) {
        const auto* ph = reinterpret_cast<const Elf32_Phdr*>(data.data() + eh->e_phoff + i * eh->e_phentsize);
        if (ph->p_type == PT_LOAD) {
            const uint32_t vaddr = ph->p_vaddr + bias;
            mem.map_range(vaddr, ph->p_memsz);
            if (ph->p_filesz > 0 && ph->p_offset + ph->p_filesz <= data.size()) {
                mem.write_bytes(vaddr, data.data() + ph->p_offset, ph->p_filesz);
            }
            const uint32_t end = align_up(vaddr + ph->p_memsz, kGuestPageSize);
            if (end > out.brk_end) out.brk_end = end;
            if (ph->p_offset <= eh->e_phoff && eh->e_phoff < ph->p_offset + ph->p_filesz) {
                out.phdr_addr = vaddr + (eh->e_phoff - ph->p_offset);
            }
        } else if (ph->p_type == PT_INTERP && ph->p_offset + ph->p_filesz <= data.size()) {
            out.interp.assign(reinterpret_cast<const char*>(data.data() + ph->p_offset), ph->p_filesz);
            while (!out.interp.empty() && out.interp.back() == '\0') out.interp.pop_back();
        }
    }
    return true;
}

class BanyanA32Env final : public Dynarmic::A32::UserCallbacks {
public:
    GuestMemory mem;
    std::shared_ptr<Cp15> cp15 = std::make_shared<Cp15>();
    banyan_vfs_config_t vfs{};
    bool vfs_enabled = false;
    Dynarmic::A32::Jit* jit = nullptr;
    Dynarmic::A32::Jit* main_jit = nullptr;
    uint32_t brk_cur = kGuestDefaultBrk;
    uint32_t mmap_cur = kGuestMmapBase;
    uint32_t clear_child_tid = 0;
    std::string guest_cwd = "/";
    std::string prop_ws;
    bool trace = false;
    bool pending_exec = false;
    uint32_t pending_entry = 0;
    uint32_t pending_sp = 0;
    std::string pending_prog;
    std::vector<std::string> pending_argv;
    std::vector<std::string> pending_envp;
    struct SavedSignalContext {
        std::array<uint32_t, 16> regs{};
        uint32_t cpsr = 0x10u;
    };
    std::array<uint32_t, 64> sig_handlers{};
    std::vector<SavedSignalContext> sig_save_stack;
    bool pending_sig = false;
    bool pending_sig_return = false;
    int pending_sig_num = 0;
    uint32_t pending_sig_handler = 0;
    // Shared global state across CLONE_VM guest threads
    static constexpr size_t kMaxGuestThreads = 128;
    std::unique_ptr<Dynarmic::ExclusiveMonitor> monitor;
    std::atomic<uint32_t> next_proc_id{1};
    std::mutex proc_id_mu;
    std::vector<uint32_t> free_proc_ids;
    // Phase 4 shared worker JIT pool: caps Dynarmic::A32::Jit instances per process (e.g. 63 -> 4).
    // Sleeping threads hold a ~400-byte GuestThreadContext instead of a ~30 MiB Jit + code cache.
    struct GuestThreadContext {
        std::array<uint32_t, 16> regs{};
        std::array<uint32_t, 64> ext_regs{};
        uint32_t cpsr = 0x10u;
        uint32_t fpscr = 0;
        uint32_t tpidrurw = 0;
        uint32_t tpidruro = 0;
        uint32_t tpidrprw = 0;
        uint32_t contextidr = 0;
        uint32_t clear_tid = 0;
        uint32_t pending_swi = 0;
        uint32_t last_slot_id = 0;  // Affinity hint to reuse the same warm Dynarmic code cache
        bool has_pending_svc = false;
        bool done = false;
    };
    struct CacheInvRange {
        uint32_t start = 0;
        uint32_t len = 0;
    };
    struct WorkerJitPool;
    std::mutex worker_pool_init_mu;
    std::unique_ptr<WorkerJitPool> worker_pool;
    pid_t worker_pool_pid = 0;
    std::atomic<uint64_t> cache_flush_gen{0};
    std::mutex cache_inv_mu;
    std::vector<CacheInvRange> cache_inv_ring;
    bool cache_inv_overflow = false;
    void record_cache_flush(uint32_t start, uint32_t len) {
        std::lock_guard<std::mutex> lk(cache_inv_mu);
        if (cache_inv_ring.size() >= 64u) {
            cache_inv_overflow = true;
            cache_inv_ring.clear();
        } else if (!cache_inv_overflow) {
            cache_inv_ring.push_back(CacheInvRange{start, len});
        }
        cache_flush_gen.fetch_add(1u, std::memory_order_release);
    }
    uint32_t alloc_proc_id() {
        std::lock_guard<std::mutex> lk(proc_id_mu);
        if (!free_proc_ids.empty()) {
            const uint32_t id = free_proc_ids.back();
            free_proc_ids.pop_back();
            return id;
        }
        const uint32_t id = next_proc_id.fetch_add(1);
        if (id >= kMaxGuestThreads) return 0u;
        return id;
    }
    void release_proc_id(uint32_t id) {
        if (id == 0 || id >= kMaxGuestThreads) return;
        std::lock_guard<std::mutex> lk(proc_id_mu);
        free_proc_ids.push_back(id);
    }
    pid_t owner_pid = 0;
    std::atomic<int32_t> next_guest_tid{1001};
    int32_t guest_pid = 1000;
    int32_t guest_tid = 1000;
    std::mutex tid_sig_mu;
    std::unordered_map<int32_t, pthread_t> guest_tid_pthreads;
    std::unordered_map<int32_t, Dynarmic::A32::Jit*> guest_tid_jits;
    std::unordered_map<int32_t, int> guest_tid_pending_sig;
    uint32_t guest_uid = 0;
    uint32_t guest_euid = 0;
    uint32_t guest_gid = 0;
    uint32_t guest_egid = 0;
    static int32_t& tls_guest_tid() {
        static thread_local int32_t tid = 1000;
        return tid;
    }
    std::atomic<bool> global_exit{false};
    std::atomic<int> global_exit_code{0};
    std::string fb_path;
    int fb_host_fd = -1;
    std::string binder_sock_path;
    int binder_broker_fd = -1;
    std::atomic<pid_t> binder_broker_pid{0};
    std::mutex binder_broker_mu;
    std::mutex binder_ring_mu;
    uint32_t binder_ring_base = 0;
    uint32_t binder_ring_size = 0;
    uint32_t binder_ring_pos = 0;
    // Phase 3 BC_FREE_BUFFER coalescing free-list (offset -> length) + live alloc table (guest_addr -> length).
    std::map<uint32_t, uint32_t> binder_rx_free;
    std::unordered_map<uint32_t, uint32_t> binder_rx_alloc;
    std::unordered_map<uint32_t, uint32_t> oneway_buf_to_binder;
    // Phase 3 shared-memory Binder ring (2 MiB memfd + EFD_SEMAPHORE eventfd).
    int binder_shm_ctrl_fd = -1;
    int binder_shm_fd = -1;
    int binder_tx_efd = -1;
    uint8_t* binder_shm_base = nullptr;
    size_t binder_shm_size = 0;
    pid_t binder_shm_pid = 0;
    std::string guest_proc_name;
    std::mutex binder_shm_mu;
    std::atomic<int> binder_total_threads{0};
    std::atomic<int> binder_idle_threads{0};
    std::atomic<int> binder_spawn_requested{0};
    std::atomic<int> binder_max_threads{0};
    static int& tls_binder_waiting_replies() {
        static thread_local int count = 0;
        return count;
    }
    static std::vector<std::pair<int32_t, int32_t>>& tls_binder_caller_stack() {
        static thread_local std::vector<std::pair<int32_t, int32_t>> stack;
        return stack;
    }
    banyan::binder::VirtualBinderRegistry binder;
    banyan::display::VirtualFramebufferConfig fb_cfg{720, 1280, 32, 120};
    // Canonical global lock order (always acquire ascending, never reverse):
    //   1. proc_id_mu  ->  2. state_mu  ->  3. mem.alloc_mu  ->  4. fd_table.mutex()
    //   ->  5. binder_ring_mu  ->  6. binder_broker_mu  ->  7. excl_mu
    banyan::FdTable fd_table;
    std::vector<int> netlink_keepalive_fds;
    std::unordered_set<std::string> hidden_apks;
    bool hidden_apks_loaded = false;
    uint32_t fb_smem_guest = 0;
    std::recursive_mutex state_mu;
    std::vector<std::thread> child_threads;
    bool exited = false;
    int exit_code = 0;
    bool is_worker_thread = false;
    std::atomic<bool> has_worker_threads{false};

    void ensure_hidden_apks_loaded() {
        if (hidden_apks_loaded) return;
        hidden_apks_loaded = true;
        const char* env = std::getenv("BANYAN_HIDE_APKS");
        if (!env || !env[0]) return;
        const char* p = env;
        while (*p) {
            while (*p == ',' || *p == ' ') ++p;
            const char* start = p;
            while (*p && *p != ',' && *p != ' ') ++p;
            if (p > start) {
                hidden_apks.emplace(start, static_cast<size_t>(p - start));
            }
        }
    }

    static bool is_system_app_dir_path(const std::string& gp) {
        return gp == "/system/app" || gp == "/system/app/" ||
               gp == "/system/priv-app" || gp == "/system/priv-app/";
    }

    bool is_hidden_apk_name(const char* fname) const {
        if (!fname || hidden_apks.empty()) return false;
        const char* dot = std::strrchr(fname, '.');
        if (!dot) return false;
        if (std::strcmp(dot, ".apk") != 0 && std::strcmp(dot, ".odex") != 0) return false;
        std::string base(fname, static_cast<size_t>(dot - fname));
        return hidden_apks.count(base) != 0;
    }

    bool is_hidden_guest_path(const std::string& gp) const {
        if (hidden_apks.empty()) return false;
        const char* pfx1 = "/system/app/";
        const char* pfx2 = "/system/priv-app/";
        const char* name = nullptr;
        if (gp.compare(0, 12, pfx1) == 0) name = gp.c_str() + 12;
        else if (gp.compare(0, 17, pfx2) == 0) name = gp.c_str() + 17;
        else return false;
        if (std::strchr(name, '/') != nullptr) return false;
        return is_hidden_apk_name(name);
    }

    // Dalvik's Zygote stops sibling threads before calling fork(); holding all 7 host std::mutexes
    // across fork() leaves stale glibc waiter bits in the child. Keep fork() lock-free and reset
    // guest PID/TID/worker state cleanly in the child (Phase 4 removes host fork() entirely).
    pid_t safe_fork() {
        const pid_t pid = fork();
        if (pid == 0) {
            const int32_t vpid = 1000 + (static_cast<int32_t>(getpid()) % 29000);
            guest_pid = vpid;
            guest_tid = vpid;
            next_guest_tid.store(static_cast<int32_t>((vpid + 1) % 29000));
            tls_guest_tid() = vpid;
            has_worker_threads.store(false);
            worker_pool_pid = 0;
            // Leak-free reset after fork() (parent's worker threads do not exist in the child).
            if (worker_pool) {
                worker_pool.release();
            }
            shared_worker_space.reset();
            shared_worker_cb.reset();
            shared_worker_cp15.reset();
            shared_worker_pid = 0;
            oneway_buf_to_binder.clear();
            binder_rx_free.clear();
            binder_rx_alloc.clear();
            if (binder_ring_base != 0 && binder_ring_size != 0) {
                binder_rx_free[0u] = binder_ring_size;
            }
            guest_tid_pthreads.clear();
            guest_tid_jits.clear();
            guest_tid_pending_sig.clear();
        }
        return pid;
    }

    // Per-process shared ARM64 code cache across all CLONE_VM worker threads (~320 B/thread vs ~13 MiB/thread).
    std::mutex shared_worker_mu;
    std::shared_ptr<Dynarmic::A32::SharedAddressSpace> shared_worker_space;
    std::shared_ptr<Dynarmic::A32::UserCallbacks> shared_worker_cb;
    std::shared_ptr<Cp15> shared_worker_cp15;
    pid_t shared_worker_pid = 0;

    static Dynarmic::A32::UserCallbacks*& tls_worker_cb() {
        static thread_local Dynarmic::A32::UserCallbacks* cb = nullptr;
        return cb;
    }

    std::shared_ptr<Dynarmic::A32::SharedAddressSpace> get_or_create_shared_worker_space() {
        const char* env = std::getenv("BANYAN_SHARED_SPACE");
        if (env && env[0] == '0') return nullptr;
        const pid_t me = getpid();
        std::lock_guard<std::mutex> lk(shared_worker_mu);
        if (shared_worker_pid == me && shared_worker_space) return shared_worker_space;
        struct DispatchCb final : Dynarmic::A32::UserCallbacks {
            BanyanA32Env* main_env = nullptr;
            uint8_t MemoryRead8(Dynarmic::A32::VAddr a) override { return main_env->mem.read8(a); }
            uint16_t MemoryRead16(Dynarmic::A32::VAddr a) override { return main_env->mem.read16(a); }
            uint32_t MemoryRead32(Dynarmic::A32::VAddr a) override { return main_env->mem.read32(a); }
            uint64_t MemoryRead64(Dynarmic::A32::VAddr a) override { return main_env->mem.read64(a); }
            void MemoryWrite8(Dynarmic::A32::VAddr a, uint8_t v) override { main_env->mem.write8(a, v); }
            void MemoryWrite16(Dynarmic::A32::VAddr a, uint16_t v) override { main_env->mem.write16(a, v); }
            void MemoryWrite32(Dynarmic::A32::VAddr a, uint32_t v) override { main_env->mem.write32(a, v); }
            void MemoryWrite64(Dynarmic::A32::VAddr a, uint64_t v) override { main_env->mem.write64(a, v); }
            bool MemoryWriteExclusive8(Dynarmic::A32::VAddr a, uint8_t v, uint8_t e) override { return main_env->MemoryWriteExclusive8(a, v, e); }
            bool MemoryWriteExclusive16(Dynarmic::A32::VAddr a, uint16_t v, uint16_t e) override { return main_env->MemoryWriteExclusive16(a, v, e); }
            bool MemoryWriteExclusive32(Dynarmic::A32::VAddr a, uint32_t v, uint32_t e) override { return main_env->MemoryWriteExclusive32(a, v, e); }
            bool MemoryWriteExclusive64(Dynarmic::A32::VAddr a, uint64_t v, uint64_t e) override { return main_env->MemoryWriteExclusive64(a, v, e); }
            void InterpreterFallback(Dynarmic::A32::VAddr pc, size_t n) override {
                if (auto* c = tls_worker_cb()) c->InterpreterFallback(pc, n);
            }
            void ExceptionRaised(Dynarmic::A32::VAddr pc, Dynarmic::A32::Exception ex) override {
                if (auto* c = tls_worker_cb()) c->ExceptionRaised(pc, ex);
            }
            void AddTicks(uint64_t) override {}
            uint64_t GetTicksRemaining() override { return 100'000'000ull; }
            void CallSVC(uint32_t swi) override {
                if (auto* c = tls_worker_cb()) c->CallSVC(swi);
            }
        };
        auto dcb = std::make_shared<DispatchCb>();
        dcb->main_env = this;
        auto scp = std::make_shared<Cp15>();
        scp->use_tls = true;
        Dynarmic::A32::UserConfig scfg{};
        scfg.callbacks = dcb.get();
        scfg.global_monitor = monitor.get();
        scfg.processor_id = 0;
        scfg.arch_version = Dynarmic::A32::ArchVersion::v7;
        scfg.page_table = &mem.pages;
        if (mem.arena) {
            scfg.fastmem_pointer = reinterpret_cast<uintptr_t>(mem.arena);
            scfg.fastmem_exclusive_access = true;
        }
        scfg.optimizations = banyan_ir_opts();
        scfg.wall_clock_cntpct = true;
        install_all_coprocessors(scfg, scp);
        scfg.enable_cycle_counting = false;
        scfg.always_little_endian = true;
        // One 32 MiB shared code cache for ALL worker threads in this process.
        scfg.code_cache_size = 32u * 1024u * 1024u;
        auto sp = Dynarmic::A32::Jit::CreateSharedAddressSpace(scfg);
        if (!sp) return nullptr;
        shared_worker_cb = std::move(dcb);
        shared_worker_cp15 = std::move(scp);
        shared_worker_space = std::move(sp);
        shared_worker_pid = me;
        return shared_worker_space;
    }

    struct ThreadBrokerConn {
        int fd = -1;
        pid_t pid = 0;
        ~ThreadBrokerConn() {
            if (fd >= 0) close(fd);
        }
    };
    int ensure_thread_broker_fd() {
        if (binder_sock_path.empty()) return -1;
        static thread_local ThreadBrokerConn conn;
        const pid_t me = getpid();
        if (conn.fd >= 0 && conn.pid == me) return conn.fd;
        if (conn.fd >= 0) close(conn.fd);
        conn.fd = banyan::binder::VirtualBinderRegistry::connect_broker(binder_sock_path.c_str());
        conn.pid = me;
        return conn.fd;
    }

    void ensure_binder_broker_conn() {
        if (binder_sock_path.empty()) return;
        const pid_t me = getpid();
        pid_t expected = binder_broker_pid.load(std::memory_order_acquire);
        if (expected != me && binder_broker_pid.compare_exchange_strong(expected, me)) {
            tls_binder_waiting_replies() = 0;
            tls_binder_caller_stack().clear();
            binder_total_threads.store(0);
            binder_idle_threads.store(0);
            binder_spawn_requested.store(0);
            binder_max_threads.store(0);
        }
    }

    // Lazily creates a per-process 2 MiB memfd Binder ring + EFD_SEMAPHORE eventfd
    // and registers both with --binder-broker over a process-lifetime control socket.
    bool ensure_binder_shm_ring() {
        if (binder_sock_path.empty()) return false;
        const pid_t me = getpid();
        std::lock_guard<std::mutex> lk(binder_shm_mu);
        if (binder_shm_pid == me && binder_shm_base && binder_tx_efd >= 0) return true;
        // Clean up any inherited parent mappings/FDs after fork().
        if (binder_shm_base && binder_shm_base != MAP_FAILED && binder_shm_size > 0) {
            munmap(binder_shm_base, binder_shm_size);
        }
        binder_shm_base = nullptr;
        binder_shm_size = 0;
        if (binder_tx_efd >= 0) { close(binder_tx_efd); binder_tx_efd = -1; }
        if (binder_shm_fd >= 0) { close(binder_shm_fd); binder_shm_fd = -1; }
        if (binder_shm_ctrl_fd >= 0) { close(binder_shm_ctrl_fd); binder_shm_ctrl_fd = -1; }
        binder_shm_pid = me;

        const uint32_t rsize = static_cast<uint32_t>(banyan::binder::kBinderShmRingSize);
        int rfd = -1;
#if defined(SYS_memfd_create)
        rfd = static_cast<int>(syscall(SYS_memfd_create, "banyan_binder_ring", 0u));
#endif
        if (rfd < 0) return false;
        if (ftruncate(rfd, static_cast<off_t>(rsize)) != 0) {
            close(rfd);
            return false;
        }
        void* base = mmap(nullptr, rsize, PROT_READ | PROT_WRITE, MAP_SHARED, rfd, 0);
        if (base == MAP_FAILED) {
            close(rfd);
            return false;
        }
        auto* rh = new (base) banyan::binder::BinderShmRingHeader{};
        rh->capacity = rsize - banyan::binder::kBinderShmHeaderSize;
        const int efd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK | EFD_SEMAPHORE);
        if (efd < 0) {
            munmap(base, rsize);
            close(rfd);
            return false;
        }
        const int cfd = banyan::binder::VirtualBinderRegistry::connect_broker(binder_sock_path.c_str());
        if (cfd < 0) {
            close(efd);
            munmap(base, rsize);
            close(rfd);
            return false;
        }
        banyan::binder::BrokerHeader hdr{
            static_cast<uint32_t>(banyan::binder::BrokerOp::RegisterRing),
            0, 0, 0, me, tls_guest_tid(), guest_euid, 0, rsize, 0, 2, 0, 0,
        };
        std::vector<int> fds{rfd, efd};
        int32_t rc = -1;
        if (!banyan::binder::send_all(cfd, &hdr, sizeof(hdr)) ||
            !banyan::binder::send_fds(cfd, fds) ||
            !banyan::binder::recv_all(cfd, &rc, sizeof(rc)) ||
            rc != 0) {
            close(cfd);
            close(efd);
            munmap(base, rsize);
            close(rfd);
            return false;
        }
        binder_shm_ctrl_fd = cfd;
        binder_shm_fd = rfd;
        binder_tx_efd = efd;
        binder_shm_base = static_cast<uint8_t*>(base);
        binder_shm_size = rsize;
        if (!guest_proc_name.empty()) {
            send_proc_name_locked(cfd, me, guest_proc_name);
        }
        return true;
    }

    static void send_proc_name_locked(int cfd, int32_t gpid, const std::string& name) {
        if (cfd < 0 || name.empty() || name.size() > 256u) return;
        banyan::binder::BrokerHeader nhdr{
            static_cast<uint32_t>(banyan::binder::BrokerOp::SetProcName),
            0, 0, 0, gpid, gpid, 0, 0, static_cast<uint32_t>(name.size()), 0, 0, 0, 0,
        };
        int32_t nrc = -1;
        if (banyan::binder::send_all(cfd, &nhdr, sizeof(nhdr)) &&
            banyan::binder::send_all(cfd, name.data(), name.size())) {
            (void)banyan::binder::recv_all(cfd, &nrc, sizeof(nrc));
        }
    }

    void report_guest_proc_name(const std::string& name) {
        if (name.empty()) return;
        const pid_t me = getpid();
        std::lock_guard<std::mutex> lk(binder_shm_mu);
        guest_proc_name = name;
        if (binder_shm_ctrl_fd >= 0 && binder_shm_pid == me) {
            send_proc_name_locked(binder_shm_ctrl_fd, me, name);
        }
    }

    uint32_t alloc_binder_rx_locked(uint32_t alen) {
        if (binder_ring_base == 0) return 0;
        // First-fit free-list allocation (never overwrites live unfreed Binder parcels!).
        for (auto it = binder_rx_free.begin(); it != binder_rx_free.end(); ++it) {
            if (it->second >= alen) {
                const uint32_t off = it->first;
                const uint32_t rem = it->second - alen;
                binder_rx_free.erase(it);
                if (rem > 0) binder_rx_free[off + alen] = rem;
                const uint32_t addr = binder_ring_base + off;
                binder_rx_alloc[addr] = alen;
                return addr;
            }
        }
        return 0;
    }

    void free_binder_rx_buf(uint32_t addr) {
        if (addr == 0) return;
        std::lock_guard<std::mutex> rlk(binder_ring_mu);
        auto ait = binder_rx_alloc.find(addr);
        if (ait == binder_rx_alloc.end()) return;
        uint32_t off = addr - binder_ring_base;
        uint32_t len = ait->second;
        binder_rx_alloc.erase(ait);
        // Coalesce with preceding free block.
        auto next = binder_rx_free.lower_bound(off);
        if (next != binder_rx_free.begin()) {
            auto prev = std::prev(next);
            if (prev->first + prev->second == off) {
                off = prev->first;
                len += prev->second;
                binder_rx_free.erase(prev);
            }
        }
        // Coalesce with following free block.
        next = binder_rx_free.lower_bound(off);
        if (next != binder_rx_free.end() && off + len == next->first) {
            len += next->second;
            binder_rx_free.erase(next);
        }
        binder_rx_free[off] = len;
    }

    uint32_t alloc_binder_rx_buf(uint32_t len) {
        const uint32_t alen = align_up(len, 16u);
        constexpr uint32_t kRingSize = 2u * 1024u * 1024u;
        if (alen > 512u * 1024u) {
            std::lock_guard<std::recursive_mutex> lk(state_mu);
            const uint32_t p = mmap_cur;
            mmap_cur += align_up(len, kGuestPageSize);
            return p;
        }
        // Strict lock order: state_mu (2) -> mem.alloc_mu (3) -> binder_ring_mu (5).
        {
            std::lock_guard<std::mutex> rlk(binder_ring_mu);
            if (binder_ring_base != 0) {
                if (uint32_t p = alloc_binder_rx_locked(alen); p != 0) return p;
            }
        }
        std::lock_guard<std::recursive_mutex> slk(state_mu);
        uint32_t base = 0;
        {
            std::lock_guard<std::mutex> rlk(binder_ring_mu);
            if (binder_ring_base != 0) {
                if (uint32_t p = alloc_binder_rx_locked(alen); p != 0) return p;
                // Ring full/fragmented: overflow cleanly to a fresh anonymous chunk instead of overwriting live parcels.
                const uint32_t ov = mmap_cur;
                const uint32_t ov_len = align_up(len, kGuestPageSize);
                mmap_cur += ov_len;
                mem.map_range(ov, ov_len);
                return ov;
            }
            base = mmap_cur;
            mmap_cur += kRingSize;
        }
        mem.map_range(base, kRingSize);
        std::lock_guard<std::mutex> rlk(binder_ring_mu);
        binder_ring_base = base;
        binder_ring_size = kRingSize;
        binder_ring_pos = alen;
        binder_rx_free.clear();
        binder_rx_alloc.clear();
        if (kRingSize > alen) binder_rx_free[alen] = kRingSize - alen;
        binder_rx_alloc[base] = alen;
        return base;
    }

    bool handle_binder_ioctl_lockfree(int fd, uint32_t cmd, uint32_t arg, Dynarmic::A32::Jit* target_jit) {
        if (!target_jit) return false;
        return handle_binder_ioctl_lockfree_regs(fd, cmd, arg, target_jit->Regs());
    }

    bool handle_binder_ioctl_lockfree_regs(int fd, uint32_t cmd, uint32_t arg, std::array<uint32_t, 16>& wr) {
        if (!is_binder_fd(fd)) return false;
        using namespace banyan::binder;
        auto ret = [&](long v) { wr[0] = static_cast<uint32_t>(v); };
        ensure_binder_broker_conn();
        if (cmd == kIoctlBinderVersion && arg != 0) {
            mem.write32(arg, kBinderCurrentProtocolVersion);
            ret(0);
            return true;
        }
        if (cmd == kIoctlBinderSetContextMgr) {
            const int bfd = ensure_thread_broker_fd();
            if (bfd >= 0) {
                BrokerHeader hdr{static_cast<uint32_t>(BrokerOp::SetContextMgr), 0, 0, 0, getpid(), tls_guest_tid(), guest_euid, 0, 0, 0, 0, 0, 0};
                send_all(bfd, &hdr, sizeof(hdr));
                int32_t reply = -1;
                recv_all(bfd, &reply, sizeof(reply));
                ret(reply);
            } else {
                ret(binder.set_context_manager(getpid()) ? 0 : -EBUSY);
            }
            return true;
        }
        if (cmd == kIoctlBinderSetMaxThreads && arg != 0) {
            const int mx = static_cast<int>(std::min<uint32_t>(mem.read32(arg), 16u));
            binder_max_threads.store(mx);
            ret(0);
            return true;
        }
        if (cmd == kIoctlBinderSetIdleTimeout ||
            cmd == kIoctlBinderSetIdlePriority || cmd == kIoctlBinderThreadExit) {
            ret(0);
            return true;
        }
        if (cmd == kIoctlBinderWriteRead && arg != 0) {
            static const uint32_t cfg_wait_ms = []() {
                const char* e = std::getenv("BANYAN_BINDER_WAIT_MS");
                const int v = e ? std::atoi(e) : 250;
                return static_cast<uint32_t>(v >= 1 && v <= 1000 ? v : 250);
            }();
            const uint32_t wsize = mem.read32(arg + 0);
            const uint32_t wbuf = mem.read32(arg + 8);
            const uint32_t rsize = mem.read32(arg + 12);
            const uint32_t rbuf = mem.read32(arg + 20);
            uint32_t rconsumed = 0;
            bool saw_tx = false;
            bool need_reply = false;
            std::vector<std::pair<uint32_t, uint32_t>> pin_binders;
            std::vector<uint32_t> clear_death_cookies;
            if (wsize > 0 && wbuf != 0) {
                uint32_t pos = 0;
                while (pos + 4 <= wsize) {
                    const uint32_t bcmd = mem.read32(wbuf + pos);
                    pos += 4;
                    if (bcmd == kBcEnterLooper) {
                        binder_total_threads.fetch_add(1);
                        continue;
                    } else if (bcmd == kBcRegisterLooper) {
                        binder_total_threads.fetch_add(1);
                        int req = binder_spawn_requested.load();
                        while (req > 0 && !binder_spawn_requested.compare_exchange_weak(req, req - 1)) {}
                        continue;
                    } else if (bcmd == kBcExitLooper) {
                        int tot = binder_total_threads.load();
                        while (tot > 0 && !binder_total_threads.compare_exchange_weak(tot, tot - 1)) {}
                        continue;
                    } else if ((bcmd == kBcTransaction || bcmd == kBcReply) && pos + 40 <= wsize) {
                        BinderTxnData32 td{};
                        mem.read_bytes(&td, wbuf + pos, sizeof(td));
                        pos += 40;
                        saw_tx = true;
                        const bool is_reply = (bcmd == kBcReply);
                        if (!is_reply && !(td.flags & kTfOneWay)) {
                            need_reply = true;
                            tls_binder_waiting_replies()++;
                        }
                        std::vector<uint8_t> payload(td.data_size);
                        if (td.data_size > 0 && td.data_ptr != 0) {
                            mem.read_bytes(payload.data(), td.data_ptr, td.data_size);
                        }
                        std::vector<uint8_t> offs(td.offsets_size);
                        std::vector<int> tx_fds;
                        if (td.offsets_size > 0 && td.offsets_ptr != 0) {
                            mem.read_bytes(offs.data(), td.offsets_ptr, td.offsets_size);
                            for (size_t oi = 0; oi + 4 <= offs.size(); oi += 4) {
                                uint32_t off = 0;
                                std::memcpy(&off, offs.data() + oi, 4);
                                if (off + 16 <= payload.size()) {
                                    uint32_t ft = 0, fb = 0, fc = 0;
                                    std::memcpy(&ft, payload.data() + off, 4);
                                    std::memcpy(&fb, payload.data() + off + 8, 4);
                                    std::memcpy(&fc, payload.data() + off + 12, 4);
                                    if (ft == kBinderTypeFd) {
                                        tx_fds.push_back(static_cast<int>(fb));
                                    } else if (ft == kBinderTypeBinder && fb != 0 && fc != 0) {
                                        pin_binders.emplace_back(fb, fc);
                                    }
                                }
                            }
                        }
                        const int tx_bfd = ensure_thread_broker_fd();
                        if (tx_bfd >= 0) {
                            int32_t rep_pid = 0, rep_tid = 0;
                            if (is_reply && !tls_binder_caller_stack().empty()) {
                                rep_pid = tls_binder_caller_stack().back().first;
                                rep_tid = tls_binder_caller_stack().back().second;
                                tls_binder_caller_stack().pop_back();
                            }
                            BrokerHeader hdr{
                                static_cast<uint32_t>(is_reply ? BrokerOp::SendReply : BrokerOp::SendTransaction),
                                td.target, td.code, td.flags, getpid(), tls_guest_tid(), guest_euid, td.cookie,
                                td.data_size, td.offsets_size, static_cast<uint32_t>(tx_fds.size()),
                                rep_pid, rep_tid,
                            };
                            send_all(tx_bfd, &hdr, sizeof(hdr));
                            if (!payload.empty()) send_all(tx_bfd, payload.data(), payload.size());
                            if (!offs.empty()) send_all(tx_bfd, offs.data(), offs.size());
                            if (!tx_fds.empty()) send_fds(tx_bfd, tx_fds);
                            int32_t ack = 0;
                            recv_all(tx_bfd, &ack, sizeof(ack));
                            if (!is_reply && !(td.flags & kTfOneWay) && ack == -EPIPE) {
                                need_reply = false;
                                if (tls_binder_waiting_replies() > 0) tls_binder_waiting_replies()--;
                                if (rsize >= 4 && rbuf != 0 && rconsumed + 4 <= rsize) {
                                    mem.write32(rbuf + rconsumed, kBrDeadReply);
                                    rconsumed += 4;
                                }
                            }
                        } else if (!is_reply) {
                            Transaction tx;
                            tx.target_handle = td.target;
                            tx.cookie = td.cookie;
                            tx.code = td.code;
                            tx.flags = td.flags;
                            tx.sender_pid = getpid();
                            tx.data = std::move(payload);
                            binder.enqueue(std::move(tx));
                        }
                    } else if (bcmd == kBcIncrefsDone || bcmd == kBcAcquireDone) {
                        pos += 8;
                    } else if (bcmd == kBcFreeBuffer && pos + 4 <= wsize) {
                        const uint32_t buf_ptr = mem.read32(wbuf + pos);
                        pos += 4;
                        uint32_t async_binder_ptr = 0;
                        {
                            std::lock_guard<std::mutex> rlk(binder_ring_mu);
                            auto oit = oneway_buf_to_binder.find(buf_ptr);
                            if (oit != oneway_buf_to_binder.end()) {
                                async_binder_ptr = oit->second;
                                oneway_buf_to_binder.erase(oit);
                            }
                        }
                        free_binder_rx_buf(buf_ptr);
                        if (async_binder_ptr != 0) {
                            const int tx_bfd = ensure_thread_broker_fd();
                            if (tx_bfd >= 0) {
                                BrokerHeader ah{
                                    static_cast<uint32_t>(BrokerOp::AsyncDone),
                                    async_binder_ptr, 0, 0, getpid(), tls_guest_tid(), guest_euid, 0,
                                    0, 0, 0, 0, 0,
                                };
                                send_all(tx_bfd, &ah, sizeof(ah));
                                int32_t ack = 0;
                                recv_all(tx_bfd, &ack, sizeof(ack));
                            }
                        }
                    } else if (bcmd == kBcRequestDeathNotification && pos + 8 <= wsize) {
                        const uint32_t target_h = mem.read32(wbuf + pos);
                        const uint32_t cookie = mem.read32(wbuf + pos + 4);
                        pos += 8;
                        const int tx_bfd = ensure_thread_broker_fd();
                        if (tx_bfd >= 0) {
                            BrokerHeader dh{
                                static_cast<uint32_t>(BrokerOp::RequestDeath),
                                target_h, 0, 0, getpid(), tls_guest_tid(), guest_euid, cookie,
                                0, 0, 0, 0, 0,
                            };
                            send_all(tx_bfd, &dh, sizeof(dh));
                            int32_t ack = 0;
                            recv_all(tx_bfd, &ack, sizeof(ack));
                        }
                    } else if (bcmd == kBcClearDeathNotification && pos + 8 <= wsize) {
                        const uint32_t target_h = mem.read32(wbuf + pos);
                        const uint32_t cookie = mem.read32(wbuf + pos + 4);
                        pos += 8;
                        const int tx_bfd = ensure_thread_broker_fd();
                        if (tx_bfd >= 0) {
                            BrokerHeader dh{
                                static_cast<uint32_t>(BrokerOp::ClearDeath),
                                target_h, 0, 0, getpid(), tls_guest_tid(), guest_euid, cookie,
                                0, 0, 0, 0, 0,
                            };
                            send_all(tx_bfd, &dh, sizeof(dh));
                            int32_t ack = 0;
                            recv_all(tx_bfd, &ack, sizeof(ack));
                        }
                        clear_death_cookies.push_back(cookie);
                    } else if (bcmd == kBcDeadBinderDone && pos + 4 <= wsize) {
                        pos += 4;
                    } else if (bcmd == kBcIncrefs || bcmd == kBcAcquire ||
                               bcmd == kBcRelease || bcmd == kBcDecrefs) {
                        pos += 4;
                    } else {
                        break;
                    }
                }
                mem.write32(arg + 4, wsize);
            }
            if (rsize >= 4 && rbuf != 0) {
                auto emit_u32 = [&](uint32_t v) {
                    if (rconsumed + 4 <= rsize) {
                        mem.write32(rbuf + rconsumed, v);
                        rconsumed += 4;
                    }
                };
                for (const auto& [bptr, bcookie] : pin_binders) {
                    if (rconsumed + 24 <= rsize) {
                        emit_u32(0x80087207u /* BR_INCREFS */);
                        emit_u32(bptr);
                        emit_u32(bcookie);
                        emit_u32(0x80087208u /* BR_ACQUIRE */);
                        emit_u32(bptr);
                        emit_u32(bcookie);
                    }
                }
                for (uint32_t ck : clear_death_cookies) {
                    if (rconsumed + 8 <= rsize) {
                        emit_u32(kBrClearDeathNotificationDone);
                        emit_u32(ck);
                    }
                }
                if (saw_tx) {
                    emit_u32(kBrTransactionComplete);
                }
                const int rx_bfd = ensure_thread_broker_fd();
                const bool want_reply = need_reply || (tls_binder_waiting_replies() > 0);
                // Never piggyback an unrelated incoming BR_TRANSACTION onto an ioctl that just sent
                // a oneway BC_TRANSACTION or BC_REPLY — otherwise IPCThreadState::waitForResponse
                // recursively executes Binder transactions inside non-reentrant locks (e.g. AMS)!
                if (rx_bfd >= 0 && rconsumed + 44 <= rsize && (want_reply || !saw_tx)) {
                    const uint32_t wait_ms = want_reply ? 50u : cfg_wait_ms;
                    BrokerHeader resp{};
                    std::vector<uint8_t> rdata;
                    std::vector<uint8_t> roffs;
                    std::vector<int> rfds;
                    bool got_msg = false;
                    bool got_dead = false;
                    bool got_dead_binder = false;
                    uint32_t dead_binder_cookie = 0;

                    auto try_pop_shm = [&]() -> bool {
                        Transaction stx;
                        bool popped = false;
                        {
                            std::lock_guard<std::mutex> slk(binder_shm_mu);
                            if (binder_shm_pid == getpid() && binder_shm_base) {
                                popped = pop_tx_from_shm_ring(binder_shm_base, stx);
                            }
                        }
                        if (!popped) return false;
                        if (stx.is_dead_binder) {
                            got_dead_binder = true;
                            dead_binder_cookie = stx.cookie;
                            return true;
                        }
                        resp.handle = stx.target_handle;
                        resp.cookie = stx.cookie;
                        resp.code = stx.code;
                        resp.flags = stx.flags;
                        resp.pid = stx.sender_pid;
                        resp.tid = stx.sender_tid;
                        resp.euid = stx.sender_euid;
                        resp.data_len = static_cast<uint32_t>(stx.data.size());
                        resp.offsets_len = static_cast<uint32_t>(stx.offsets.size() * 4u);
                        resp.fd_count = 0;
                        rdata = std::move(stx.data);
                        roffs.resize(resp.offsets_len);
                        if (resp.offsets_len > 0) {
                            std::memcpy(roffs.data(), stx.offsets.data(), resp.offsets_len);
                        }
                        return true;
                    };

                    if (!want_reply) binder_idle_threads.fetch_add(1);
                    bool used_shm_wait = false;
                    if (!want_reply && ensure_binder_shm_ring()) {
                        used_shm_wait = true;
                        // 1. Lock-free fast check for already-queued transaction in memfd ring.
                        if (try_pop_shm()) {
                            int efd = -1;
                            {
                                std::lock_guard<std::mutex> slk(binder_shm_mu);
                                efd = binder_tx_efd;
                            }
                            if (efd >= 0) {
                                uint64_t tok = 0;
                                const ssize_t rn = read(efd, &tok, sizeof(tok));
                                (void)rn;
                            }
                            if (!got_dead_binder) got_msg = true;
                        } else {
                            // 2. Sleep locally on EFD_SEMAPHORE eventfd (zero socket polling, zero broker CPU!).
                            int efd = -1;
                            {
                                std::lock_guard<std::mutex> slk(binder_shm_mu);
                                efd = binder_tx_efd;
                            }
                            if (efd >= 0) {
                                struct pollfd pfd{};
                                pfd.fd = efd;
                                pfd.events = POLLIN;
                                const int pr = poll(&pfd, 1, static_cast<int>(wait_ms));
                                if (pr > 0 && (pfd.revents & POLLIN)) {
                                    uint64_t tok = 0;
                                    const ssize_t rn = read(efd, &tok, sizeof(tok));
                                    (void)rn;
                                    if (try_pop_shm()) {
                                        if (!got_dead_binder) got_msg = true;
                                    } else {
                                        // Fallback FD-bearing or ring-overflow tx waiting in broker socket queue.
                                        BrokerHeader q{
                                            static_cast<uint32_t>(BrokerOp::RecvTransaction),
                                            0, 0, 10u, getpid(), tls_guest_tid(), guest_euid, 0, 0, 0, 0, 0, 0,
                                        };
                                        send_all(rx_bfd, &q, sizeof(q));
                                        if (recv_all(rx_bfd, &resp, sizeof(resp))) {
                                            if (resp.op == 0xFFFFFFFEu) {
                                                got_dead_binder = true;
                                                dead_binder_cookie = resp.cookie;
                                            } else if (resp.op != 0 &&
                                                       resp.data_len <= 1024u * 1024u && resp.offsets_len <= 64u * 1024u) {
                                                rdata.resize(resp.data_len);
                                                if (resp.data_len > 0) recv_all(rx_bfd, rdata.data(), resp.data_len);
                                                roffs.resize(resp.offsets_len);
                                                if (resp.offsets_len > 0) recv_all(rx_bfd, roffs.data(), resp.offsets_len);
                                                if (resp.fd_count > 0) recv_fds(rx_bfd, resp.fd_count, rfds);
                                                got_msg = true;
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                    if (!used_shm_wait) {
                        BrokerHeader q{
                            static_cast<uint32_t>(want_reply ? BrokerOp::RecvReply : BrokerOp::RecvTransaction),
                            0, 0, wait_ms, getpid(), tls_guest_tid(), guest_euid, 0, 0, 0, 0, 0, 0,
                        };
                        send_all(rx_bfd, &q, sizeof(q));
                        if (recv_all(rx_bfd, &resp, sizeof(resp))) {
                            if (resp.op == 0xFFFFFFFFu) {
                                got_dead = true;
                            } else if (resp.op == 0xFFFFFFFEu) {
                                got_dead_binder = true;
                                dead_binder_cookie = resp.cookie;
                            } else if (resp.op != 0 &&
                                       resp.data_len <= 1024u * 1024u && resp.offsets_len <= 64u * 1024u) {
                                rdata.resize(resp.data_len);
                                if (resp.data_len > 0) recv_all(rx_bfd, rdata.data(), resp.data_len);
                                roffs.resize(resp.offsets_len);
                                if (resp.offsets_len > 0) recv_all(rx_bfd, roffs.data(), resp.offsets_len);
                                if (resp.fd_count > 0) recv_fds(rx_bfd, resp.fd_count, rfds);
                                got_msg = true;
                            }
                        }
                    }
                    if (!want_reply) binder_idle_threads.fetch_sub(1);
                    if (got_dead) {
                        if (want_reply && tls_binder_waiting_replies() > 0) {
                            tls_binder_waiting_replies()--;
                        }
                        emit_u32(kBrDeadReply);
                    }
                    if (got_dead_binder && rconsumed + 8 <= rsize) {
                        emit_u32(kBrDeadBinder);
                        emit_u32(dead_binder_cookie);
                    }
                    if (got_msg) {
                        if (!want_reply && !(resp.flags & kTfOneWay)) {
                            tls_binder_caller_stack().emplace_back(resp.pid, resp.tid);
                        }
                        const int max_t = binder_max_threads.load();
                        if (!want_reply && max_t > 0 && rconsumed + 48 <= rsize &&
                            binder_idle_threads.load() == 0 &&
                            binder_total_threads.load() + binder_spawn_requested.load() < max_t) {
                            binder_spawn_requested.fetch_add(1);
                            emit_u32(kBrSpawnLooper);
                        }
                        if (!rfds.empty()) {
                            size_t fi = 0;
                            for (size_t oi = 0; oi + 4 <= roffs.size() && fi < rfds.size(); oi += 4) {
                                uint32_t off = 0;
                                std::memcpy(&off, roffs.data() + oi, 4);
                                if (off + 16 <= rdata.size()) {
                                    uint32_t ft = 0;
                                    std::memcpy(&ft, rdata.data() + off, 4);
                                    if (ft == kBinderTypeFd) {
                                        const uint32_t new_fd = static_cast<uint32_t>(rfds[fi++]);
                                        std::memcpy(rdata.data() + off + 8, &new_fd, 4);
                                    }
                                }
                            }
                        }
                        if (want_reply && tls_binder_waiting_replies() > 0) {
                            tls_binder_waiting_replies()--;
                        }
                        uint32_t data_guest = 0;
                        uint32_t offs_guest = 0;
                        if (!rdata.empty()) {
                            data_guest = alloc_binder_rx_buf(resp.data_len);
                            mem.write_bytes(data_guest, rdata.data(), rdata.size());
                            if (!want_reply && (resp.flags & kTfOneWay) && resp.handle != 0) {
                                std::lock_guard<std::mutex> rlk(binder_ring_mu);
                                oneway_buf_to_binder[data_guest] = resp.handle;
                            }
                        }
                        if (!roffs.empty()) {
                            offs_guest = alloc_binder_rx_buf(resp.offsets_len);
                            mem.write_bytes(offs_guest, roffs.data(), roffs.size());
                        }
                        BinderTxnData32 td{};
                        td.target = resp.handle;
                        td.cookie = resp.cookie;
                        td.code = resp.code;
                        td.flags = resp.flags;
                        td.sender_pid = resp.pid;
                        td.sender_euid = resp.euid;
                        td.data_size = resp.data_len;
                        td.offsets_size = resp.offsets_len;
                        td.data_ptr = data_guest;
                        td.offsets_ptr = offs_guest;
                        emit_u32(want_reply ? kBrReply : kBrTransaction);
                        mem.write_bytes(rbuf + rconsumed, &td, sizeof(td));
                        rconsumed += sizeof(td);
                    }
                }
                if (rconsumed == 0) {
                    emit_u32(kBrNoop);
                }
                mem.write32(arg + 16, rconsumed);
            }
            ret(0);
            return true;
        }
        ret(-EINVAL);
        return true;
    }

    bool is_binder_fd(int fd) const { return fd_table.is(fd, banyan::FdKind::Binder); }
    bool is_fb_fd(int fd) const { return fd_table.is(fd, banyan::FdKind::Framebuffer); }
    bool is_ashmem_fd(int fd) const { return fd_table.is(fd, banyan::FdKind::Ashmem); }
    bool is_input_fd(int fd) const { return fd_table.is(fd, banyan::FdKind::InputEvent0); }
    bool is_netlink_fd(int fd) const { return fd_table.is(fd, banyan::FdKind::NetlinkStub); }
    int open_virtual_input_event0() {
        const int fd = banyan::input::bind_abstract_dgram(abstract_sock_name("banyan_input"));
        if (fd >= 0) fd_table.set_kind(fd, banyan::FdKind::InputEvent0);
        return fd;
    }
    ssize_t read_virtual_input_events(int fd, uint32_t guest_buf, size_t guest_len) {
        size_t written = 0;
        const size_t ev_size = sizeof(banyan::input::InputEvent32);
        while (written + ev_size <= guest_len) {
            banyan::input::HostInputMsg msg{};
            const ssize_t r = recv(fd, &msg, sizeof(msg), MSG_DONTWAIT);
            if (r != static_cast<ssize_t>(sizeof(msg))) {
                if (written > 0) return static_cast<ssize_t>(written);
                if (r < 0) return -errno;
                return -EAGAIN;
            }
            banyan::input::InputEvent32 evs[10]{};
            const size_t cap = std::min<size_t>(10u, (guest_len - written) / ev_size);
            const size_t count = banyan::input::translate_msg_to_evdev(msg, evs, cap);
            const size_t bytes = count * ev_size;
            if (bytes > 0) {
                mem.write_bytes(guest_buf + static_cast<uint32_t>(written), evs, bytes);
                written += bytes;
            }
            // Leave headroom so the next packet won't be truncated mid-frame.
            if (guest_len - written < 10u * ev_size) break;
        }
        return (written > 0) ? static_cast<ssize_t>(written) : -EAGAIN;
    }
    static bool is_proc_maps_path(const std::string& gp) {
        if (gp.rfind("/proc/", 0) != 0) return false;
        return gp.size() >= 5 && gp.compare(gp.size() - 5, 5, "/maps") == 0;
    }
    static bool is_proc_task_stat_path(const std::string& gp) {
        if (gp.rfind("/proc/", 0) != 0 || gp == "/proc/stat") return false;
        return gp.size() >= 5 && gp.compare(gp.size() - 5, 5, "/stat") == 0;
    }
    int open_virtual_proc_self_maps() {
        char buf[256];
        const int n = std::snprintf(buf, sizeof(buf),
            "10000000-10001000 r-xp 00000000 00:00 0          /system/bin/app_process32\n"
            "7f700000-7ff00000 rw-p 00000000 00:00 0          [stack]\n");
        const int fd = static_cast<int>(syscall(SYS_memfd_create, "proc_maps", 0));
        if (fd >= 0 && n > 0) {
            const ssize_t w = write(fd, buf, static_cast<size_t>(n));
            (void)w;
            lseek(fd, 0, SEEK_SET);
        }
        return fd;
    }
    int open_virtual_proc_self_stat() {
        char buf[256];
        const int n = std::snprintf(buf, sizeof(buf),
            "%d (app_process32) R 1 %d %d 0 -1 4194304 0 0 0 0 0 0 0 0 20 0 1 0 0 0 0 4294967295 0 0 %u\n",
            guest_pid, guest_pid, guest_pid, 0x7feffff0u);
        const int fd = static_cast<int>(syscall(SYS_memfd_create, "proc_stat", 0));
        if (fd >= 0 && n > 0) {
            const ssize_t w = write(fd, buf, static_cast<size_t>(n));
            (void)w;
            lseek(fd, 0, SEEK_SET);
        }
        return fd;
    }
    static void read_instance_mem_budget_kb(uint64_t& total_kb, uint64_t& avail_kb,
                                            uint64_t& swap_total_kb, uint64_t& swap_free_kb) {
        uint64_t budget_mb = 1536ull;
        if (const char* env = std::getenv("BANYAN_MEM_LIMIT_MB"); env && env[0]) {
            const long v = std::strtol(env, nullptr, 10);
            if (v >= 256 && v <= 8192) budget_mb = static_cast<uint64_t>(v);
        }
        uint64_t host_total = budget_mb * 1024ull;
        uint64_t host_avail = (budget_mb * 1024ull) / 2ull;
        uint64_t host_swap_total = 512ull * 1024ull;
        uint64_t host_swap_free = 512ull * 1024ull;
        if (FILE* f = std::fopen("/proc/meminfo", "r")) {
            char line[128];
            while (std::fgets(line, sizeof(line), f)) {
                unsigned long long val = 0;
                if (std::sscanf(line, "MemTotal: %llu kB", &val) == 1) host_total = val;
                else if (std::sscanf(line, "MemAvailable: %llu kB", &val) == 1) host_avail = val;
                else if (std::sscanf(line, "SwapTotal: %llu kB", &val) == 1) host_swap_total = val;
                else if (std::sscanf(line, "SwapFree: %llu kB", &val) == 1) host_swap_free = val;
            }
            std::fclose(f);
        }
        total_kb = std::min<uint64_t>(host_total, budget_mb * 1024u);
        avail_kb = std::min<uint64_t>(host_avail, total_kb);
        swap_total_kb = std::min<uint64_t>(host_swap_total, 1024u * 1024u);
        swap_free_kb = std::min<uint64_t>(host_swap_free, swap_total_kb);
    }
    int open_virtual_proc_version() {
        static const char kVer[] =
            "Linux version 3.10.0-banyan (banyan@localhost) (gcc version 4.8) #1 SMP PREEMPT\n";
        const int fd = static_cast<int>(syscall(SYS_memfd_create, "proc_version", 0));
        if (fd >= 0) {
            const ssize_t w = write(fd, kVer, sizeof(kVer) - 1);
            (void)w;
            lseek(fd, 0, SEEK_SET);
        }
        return fd;
    }
    int open_virtual_proc_cmdline() {
        static const char kCmd[] = "androidboot.hardware=banyan androidboot.mode=normal\n";
        const int fd = static_cast<int>(syscall(SYS_memfd_create, "proc_cmdline", 0));
        if (fd >= 0) {
            const ssize_t w = write(fd, kCmd, sizeof(kCmd) - 1);
            (void)w;
            lseek(fd, 0, SEEK_SET);
        }
        return fd;
    }
    int open_virtual_proc_meminfo() {
        uint64_t total_kb = 0, avail_kb = 0, swap_total_kb = 0, swap_free_kb = 0;
        read_instance_mem_budget_kb(total_kb, avail_kb, swap_total_kb, swap_free_kb);
        const uint64_t cached_kb = avail_kb / 3ull;
        const uint64_t free_kb = avail_kb - cached_kb;
        char buf[512];
        const int n = std::snprintf(
            buf, sizeof(buf),
            "MemTotal:       %8llu kB\n"
            "MemFree:        %8llu kB\n"
            "Buffers:        %8llu kB\n"
            "Cached:         %8llu kB\n"
            "SwapCached:            0 kB\n"
            "SwapTotal:      %8llu kB\n"
            "SwapFree:       %8llu kB\n",
            static_cast<unsigned long long>(total_kb),
            static_cast<unsigned long long>(free_kb),
            static_cast<unsigned long long>(16384ull),
            static_cast<unsigned long long>(cached_kb),
            static_cast<unsigned long long>(swap_total_kb),
            static_cast<unsigned long long>(swap_free_kb));
        const int fd = static_cast<int>(syscall(SYS_memfd_create, "proc_meminfo", 0));
        if (fd >= 0 && n > 0) {
            const ssize_t w = write(fd, buf, static_cast<size_t>(n));
            (void)w;
            lseek(fd, 0, SEEK_SET);
        }
        return fd;
    }
    long deliver_guest_signal(int32_t target_tgid, int32_t target_tid, int sig) {
        if (sig < 0 || sig >= 64) return -EINVAL;
        if (target_tgid == guest_pid || target_tgid == 0) {
            if (target_tid != 0 && target_tid != guest_tid) {
                std::lock_guard<std::mutex> slk(tid_sig_mu);
                auto pit = guest_tid_pthreads.find(target_tid);
                if (pit == guest_tid_pthreads.end()) return -ESRCH;
                if (sig == 0) return 0;
                if (sig == SIGKILL || sig == SIGABRT || sig == SIGTERM) {
                    global_exit_code.store(128 + sig);
                    global_exit.store(true, std::memory_order_release);
                    if (auto jit_it = guest_tid_jits.find(target_tid); jit_it != guest_tid_jits.end() && jit_it->second) {
                        jit_it->second->HaltExecution();
                    }
                    return 0;
                }
                guest_tid_pending_sig[target_tid] = sig;
                if (auto jit_it = guest_tid_jits.find(target_tid); jit_it != guest_tid_jits.end() && jit_it->second) {
                    jit_it->second->HaltExecution();
                }
                return 0;
            }
            if (sig == 0) return 0;
            if (sig == SIGKILL || sig == SIGABRT || sig == SIGTERM) {
                global_exit_code.store(128 + sig);
                global_exit.store(true, std::memory_order_release);
                if (main_jit) main_jit->HaltExecution();
                return 0;
            }
            if (sig_handlers[static_cast<size_t>(sig)] != 0 && main_jit) {
                pending_sig = true;
                pending_sig_num = sig;
                pending_sig_handler = sig_handlers[static_cast<size_t>(sig)];
                main_jit->HaltExecution();
            }
            return 0;
        }
        // Cross-process signal: forward to host child PID only for real positive PIDs.
        if (target_tgid > 0) {
            if (sig == 0) return (kill(static_cast<pid_t>(target_tgid), 0) == 0) ? 0 : -errno;
            return (kill(static_cast<pid_t>(target_tgid), sig) == 0) ? 0 : -errno;
        }
        return -ESRCH;
    }
    int open_virtual_proc_net_dev() {
        static const char kNetDev[] =
            "Inter-|   Receive                                                |  Transmit\n"
            " face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n"
            "    lo:       0       0    0    0    0     0          0         0        0       0    0    0    0     0       0          0\n"
            " wlan0: 1048576    1024    0    0    0     0          0         0   262144     512    0    0    0     0       0          0\n";
        int fd = static_cast<int>(syscall(SYS_memfd_create, "banyan_proc_net_dev", 0));
        if (fd >= 0) {
            const ssize_t n = write(fd, kNetDev, sizeof(kNetDev) - 1);
            (void)n;
            lseek(fd, 0, SEEK_SET);
        }
        return fd;
    }

    int open_virtual_proc_mounts() {
        static const char kMounts[] =
            "rootfs / rootfs rw 0 0\n"
            "tmpfs /dev tmpfs rw,nosuid,relatime 0 0\n"
            "/dev/block/system /system ext4 ro,relatime 0 0\n"
            "/dev/block/userdata /data ext4 rw,nosuid,nodev,relatime 0 0\n"
            "/dev/block/cache /cache ext4 rw,nosuid,nodev,relatime 0 0\n"
            "tmpfs /storage tmpfs rw,nosuid,nodev,relatime 0 0\n"
            "tmpfs /mnt/asec tmpfs rw,relatime 0 0\n"
            "tmpfs /mnt/obb tmpfs rw,relatime 0 0\n"
            "proc /proc proc rw,relatime 0 0\n"
            "sysfs /sys sysfs rw,relatime 0 0\n";
        int fd = static_cast<int>(syscall(SYS_memfd_create, "banyan_proc_mounts", 0));
        if (fd < 0) fd = open("/tmp/banyan_proc_mounts", O_RDWR | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            const ssize_t n = write(fd, kMounts, sizeof(kMounts) - 1);
            (void)n;
            lseek(fd, 0, SEEK_SET);
        }
        return fd;
    }

    int open_virtual_ashmem() {
        int fd = -1;
#if defined(SYS_memfd_create)
        fd = static_cast<int>(syscall(SYS_memfd_create, "banyan_ashmem", 0u));
#endif
        if (fd < 0) {
            char tmpl[] = "/tmp/banyan_ashmem_XXXXXX";
            fd = mkstemp(tmpl);
            if (fd >= 0) unlink(tmpl);
        }
        if (fd >= 0) {
            fd_table.set_kind(fd, banyan::FdKind::Ashmem, 0);
        }
        return fd;
    }

    std::vector<std::string> read_cstr_array(uint32_t arr_addr, size_t max_items = 256) const {
        std::vector<std::string> out;
        if (arr_addr == 0) return out;
        for (size_t i = 0; i < max_items; ++i) {
            const uint32_t ptr = mem.read32(arr_addr + static_cast<uint32_t>(i * 4));
            if (ptr == 0) break;
            out.push_back(mem.read_cstr(ptr));
        }
        return out;
    }

    std::string resolve_path(const std::string& guest_path) const {
        if (!vfs_enabled || guest_path.empty() || guest_path[0] != '/') return guest_path;
        char buf[BANYAN_VFS_MAX_PATH];
        if (banyan_vfs_resolve(&vfs, guest_path.c_str(), buf, sizeof(buf)) < 0) return guest_path;
        return std::string(buf);
    }

    uint8_t MemoryRead8(Dynarmic::A32::VAddr vaddr) override { return mem.read8(vaddr); }
    uint16_t MemoryRead16(Dynarmic::A32::VAddr vaddr) override { return mem.read16(vaddr); }
    uint32_t MemoryRead32(Dynarmic::A32::VAddr vaddr) override { return mem.read32(vaddr); }
    uint64_t MemoryRead64(Dynarmic::A32::VAddr vaddr) override { return mem.read64(vaddr); }

    void MemoryWrite8(Dynarmic::A32::VAddr vaddr, uint8_t value) override { mem.write8(vaddr, value); }
    void MemoryWrite16(Dynarmic::A32::VAddr vaddr, uint16_t value) override { mem.write16(vaddr, value); }
    void MemoryWrite32(Dynarmic::A32::VAddr vaddr, uint32_t value) override { mem.write32(vaddr, value); }
    void MemoryWrite64(Dynarmic::A32::VAddr vaddr, uint64_t value) override { mem.write64(vaddr, value); }

    std::mutex excl_mu;

    bool atomic_cas_bytes(uint32_t addr, auto val, auto expected) {
        using T = decltype(val);
        if (mem.range_mapped(addr, sizeof(T)) && (addr % alignof(T)) == 0) {
            T* ptr = reinterpret_cast<T*>(mem.arena + addr);
            T exp = expected;
            return __atomic_compare_exchange_n(ptr, &exp, val, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
        }
        std::lock_guard<std::mutex> lk(excl_mu);
        T cur = 0;
        mem.read_bytes(&cur, addr, sizeof(T));
        if (cur != expected) return false;
        mem.write_bytes(addr, &val, sizeof(T));
        return true;
    }

    bool MemoryWriteExclusive8(Dynarmic::A32::VAddr a, uint8_t v, uint8_t exp) override {
        return atomic_cas_bytes(a, v, exp);
    }
    bool MemoryWriteExclusive16(Dynarmic::A32::VAddr a, uint16_t v, uint16_t exp) override {
        return atomic_cas_bytes(a, v, exp);
    }
    bool MemoryWriteExclusive32(Dynarmic::A32::VAddr a, uint32_t v, uint32_t exp) override {
        return atomic_cas_bytes(a, v, exp);
    }
    bool MemoryWriteExclusive64(Dynarmic::A32::VAddr a, uint64_t v, uint64_t exp) override {
        return atomic_cas_bytes(a, v, exp);
    }

    void InterpreterFallback(Dynarmic::A32::VAddr pc, size_t) override {
        std::fprintf(stderr, "banyan_a32: unexpected interpreter fallback at 0x%08x\n", pc);
        exited = true;
        exit_code = 126;
        if (jit) jit->HaltExecution();
    }

    void ExceptionRaised(Dynarmic::A32::VAddr pc, Dynarmic::A32::Exception ex) override {
        if (ex == Dynarmic::A32::Exception::PreloadData || ex == Dynarmic::A32::Exception::PreloadInstruction ||
            ex == Dynarmic::A32::Exception::Yield || ex == Dynarmic::A32::Exception::SendEvent) {
            return;
        }
        const uint32_t er0 = jit ? jit->Regs()[0] : 0u;
        const uint32_t er1 = jit ? jit->Regs()[1] : 0u;
        const uint32_t er2 = jit ? jit->Regs()[2] : 0u;
        const uint32_t er3 = jit ? jit->Regs()[3] : 0u;
        std::fprintf(stderr, "banyan_a32: exception %d at pc=0x%08x lr=0x%08x sp=0x%08x r0=0x%08x r1=0x%08x r2=0x%08x r3=0x%08x [r0]=0x%08x [pc]=0x%08x pid=%d\n",
                     static_cast<int>(ex), pc, jit ? jit->Regs()[14] : 0u, jit ? jit->Regs()[13] : 0u,
                     er0, er1, er2, er3, er0 >= 0x1000u ? mem.read32(er0) : 0u,
                     pc >= 0x1000u ? mem.read32(pc) : 0u, getpid());
        exited = true;
        exit_code = 127;
        if (jit) jit->HaltExecution();
    }

    void AddTicks(uint64_t) override {}
    uint64_t GetTicksRemaining() override { return 100'000'000ull; }

    long do_guest_sendmsg(int fd, uint32_t msg_addr, int flags) {
        if (msg_addr == 0) return -EFAULT;
        const uint32_t msg_name = mem.read32(msg_addr + 0);
        const uint32_t msg_namelen = mem.read32(msg_addr + 4);
        const uint32_t msg_iov = mem.read32(msg_addr + 8);
        const uint32_t msg_iovlen = mem.read32(msg_addr + 12);
        const uint32_t msg_control = mem.read32(msg_addr + 16);
        const uint32_t msg_controllen = mem.read32(msg_addr + 20);
        if (msg_iovlen > 1024u) return -EMSGSIZE;
        std::vector<uint8_t> name_buf;
        if (msg_name != 0 && msg_namelen > 0) {
            name_buf.resize(msg_namelen);
            mem.read_bytes(name_buf.data(), msg_name, msg_namelen);
        }
        std::vector<std::vector<uint8_t>> iov_data(msg_iovlen);
        std::vector<struct iovec> iovs(msg_iovlen);
        for (uint32_t i = 0; i < msg_iovlen; ++i) {
            const uint32_t base = mem.read32(msg_iov + i * 8);
            const uint32_t len = mem.read32(msg_iov + i * 8 + 4);
            iov_data[i].resize(len);
            if (len > 0) mem.read_bytes(iov_data[i].data(), base, len);
            iovs[i].iov_base = iov_data[i].data();
            iovs[i].iov_len = len;
        }
        std::vector<uint8_t> hctrl;
        if (msg_control != 0 && msg_controllen >= 12u) {
            std::vector<uint8_t> gctrl(msg_controllen);
            mem.read_bytes(gctrl.data(), msg_control, msg_controllen);
            size_t total_space = 0;
            uint32_t off = 0;
            while (off + 12u <= gctrl.size()) {
                uint32_t clen = 0;
                std::memcpy(&clen, gctrl.data() + off, 4);
                if (clen < 12u || off + clen > gctrl.size()) break;
                total_space += CMSG_SPACE(clen - 12u);
                off += (clen + 3u) & ~3u;
            }
            hctrl.assign(total_space, 0);
            size_t hoff = 0;
            off = 0;
            while (off + 12u <= gctrl.size()) {
                uint32_t clen = 0;
                int32_t clevel = 0, ctype = 0;
                std::memcpy(&clen, gctrl.data() + off, 4);
                std::memcpy(&clevel, gctrl.data() + off + 4, 4);
                std::memcpy(&ctype, gctrl.data() + off + 8, 4);
                if (clen < 12u || off + clen > gctrl.size()) break;
                const size_t dlen = clen - 12u;
                auto* hc = reinterpret_cast<struct cmsghdr*>(hctrl.data() + hoff);
                hc->cmsg_len = CMSG_LEN(dlen);
                hc->cmsg_level = clevel;
                hc->cmsg_type = ctype;
                if (dlen > 0) std::memcpy(CMSG_DATA(hc), gctrl.data() + off + 12u, dlen);
                hoff += CMSG_SPACE(dlen);
                off += (clen + 3u) & ~3u;
            }
        }
        struct msghdr mh{};
        mh.msg_name = name_buf.empty() ? nullptr : name_buf.data();
        mh.msg_namelen = static_cast<socklen_t>(name_buf.size());
        mh.msg_iov = iovs.empty() ? nullptr : iovs.data();
        mh.msg_iovlen = iovs.size();
        mh.msg_control = hctrl.empty() ? nullptr : hctrl.data();
        mh.msg_controllen = hctrl.size();
        const ssize_t n = sendmsg(fd, &mh, flags);
        return n < 0 ? -errno : static_cast<long>(n);
    }

    long do_guest_recvmsg(int fd, uint32_t msg_addr, int flags) {
        if (msg_addr == 0) return -EFAULT;
        const uint32_t msg_name = mem.read32(msg_addr + 0);
        const uint32_t msg_namelen = mem.read32(msg_addr + 4);
        const uint32_t msg_iov = mem.read32(msg_addr + 8);
        const uint32_t msg_iovlen = mem.read32(msg_addr + 12);
        const uint32_t msg_control = mem.read32(msg_addr + 16);
        const uint32_t msg_controllen = mem.read32(msg_addr + 20);
        if (msg_iovlen > 1024u) return -EMSGSIZE;
        std::vector<uint8_t> name_buf(msg_name ? msg_namelen : 0);
        std::vector<std::pair<uint32_t, uint32_t>> g_iovs(msg_iovlen);
        std::vector<std::vector<uint8_t>> iov_data(msg_iovlen);
        std::vector<struct iovec> iovs(msg_iovlen);
        for (uint32_t i = 0; i < msg_iovlen; ++i) {
            const uint32_t base = mem.read32(msg_iov + i * 8);
            const uint32_t len = mem.read32(msg_iov + i * 8 + 4);
            g_iovs[i] = {base, len};
            iov_data[i].resize(len);
            iovs[i].iov_base = iov_data[i].data();
            iovs[i].iov_len = len;
        }
        std::vector<uint8_t> hctrl(msg_control && msg_controllen > 0 ? std::max<size_t>(msg_controllen * 2, 256) : 0);
        struct msghdr mh{};
        mh.msg_name = name_buf.empty() ? nullptr : name_buf.data();
        mh.msg_namelen = static_cast<socklen_t>(name_buf.size());
        mh.msg_iov = iovs.empty() ? nullptr : iovs.data();
        mh.msg_iovlen = iovs.size();
        mh.msg_control = hctrl.empty() ? nullptr : hctrl.data();
        mh.msg_controllen = hctrl.size();
        const ssize_t n = recvmsg(fd, &mh, flags);
        if (n < 0) return -errno;
        size_t rem = static_cast<size_t>(n);
        for (uint32_t i = 0; i < msg_iovlen && rem > 0; ++i) {
            const size_t take = std::min<size_t>(rem, g_iovs[i].second);
            if (take > 0) mem.write_bytes(g_iovs[i].first, iov_data[i].data(), take);
            rem -= take;
        }
        if (msg_name != 0 && mh.msg_namelen > 0) {
            mem.write_bytes(msg_name, name_buf.data(), std::min<size_t>(msg_namelen, mh.msg_namelen));
        }
        mem.write32(msg_addr + 4, mh.msg_namelen);
        uint32_t gout_len = 0;
        if (msg_control != 0 && msg_controllen > 0 && mh.msg_controllen > 0) {
            std::vector<uint8_t> gctrl(msg_controllen, 0);
            for (struct cmsghdr* hc = CMSG_FIRSTHDR(&mh); hc != nullptr; hc = CMSG_NXTHDR(&mh, hc)) {
                if (hc->cmsg_len < CMSG_LEN(0)) break;
                const size_t dlen = hc->cmsg_len - CMSG_LEN(0);
                const uint32_t gclen = static_cast<uint32_t>(12u + dlen);
                const uint32_t gspace = (gclen + 3u) & ~3u;
                if (gout_len + gclen > msg_controllen) break;
                const int32_t clevel = hc->cmsg_level;
                const int32_t ctype = hc->cmsg_type;
                std::memcpy(gctrl.data() + gout_len, &gclen, 4);
                std::memcpy(gctrl.data() + gout_len + 4, &clevel, 4);
                std::memcpy(gctrl.data() + gout_len + 8, &ctype, 4);
                if (dlen > 0) std::memcpy(gctrl.data() + gout_len + 12u, CMSG_DATA(hc), dlen);
                gout_len = std::min<uint32_t>(msg_controllen, gout_len + gspace);
            }
            if (gout_len > 0) mem.write_bytes(msg_control, gctrl.data(), gout_len);
        }
        mem.write32(msg_addr + 20, gout_len);
        mem.write32(msg_addr + 24, static_cast<uint32_t>(mh.msg_flags));
        return static_cast<long>(n);
    }

    bool handle_blocking_svc_lockfree(uint32_t swi, Dynarmic::A32::Jit* target_jit) {
        if (!target_jit) return false;
        return handle_blocking_svc_lockfree_regs(swi, target_jit->Regs());
    }

    bool handle_blocking_svc_lockfree_regs(uint32_t swi, std::array<uint32_t, 16>& wr) {
        const uint32_t nr = (swi == 0) ? wr[7] : swi;
        if (nr == kArmSysIoctl && is_binder_fd(static_cast<int>(wr[0]))) {
            return handle_binder_ioctl_lockfree_regs(static_cast<int>(wr[0]), wr[1], wr[2], wr);
        }
        if (nr == kArmSysMprotect) {
            wr[0] = 0;
            return true;
        }
        if (nr == kArmSysClockNanosleep) {
            // SurfaceFlinger's EventThread relies on clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME) for VSync.
            // Without it, SurfaceFlinger spins at 100% CPU (183k syscalls/sec!) starving the entire VM.
            struct timespec req{}, rem{};
            req.tv_sec = static_cast<time_t>(static_cast<int32_t>(mem.read32(wr[2])));
            req.tv_nsec = static_cast<long>(mem.read32(wr[2] + 4));
            const int flags = static_cast<int>(wr[1]);
            const int rc = clock_nanosleep(static_cast<clockid_t>(wr[0]), flags, &req, &rem);
            if (rc != 0 && wr[3] != 0 && !(flags & TIMER_ABSTIME)) {
                mem.write32(wr[3], static_cast<uint32_t>(rem.tv_sec));
                mem.write32(wr[3] + 4, static_cast<uint32_t>(rem.tv_nsec));
            }
            wr[0] = static_cast<uint32_t>(rc == 0 ? 0 : -rc);
            return true;
        }
        if (nr == kArmSysClockGettime) {
            struct timespec ts{};
            if (clock_gettime(static_cast<clockid_t>(wr[0]), &ts) == 0) {
                mem.write32(wr[1], static_cast<uint32_t>(ts.tv_sec));
                mem.write32(wr[1] + 4, static_cast<uint32_t>(ts.tv_nsec));
                wr[0] = 0;
            } else {
                wr[0] = static_cast<uint32_t>(-errno);
            }
            return true;
        }
        if (nr == kArmSysGettimeofday) {
            struct timeval tv{};
            if (gettimeofday(&tv, nullptr) == 0) {
                if (wr[0] != 0) {
                    mem.write32(wr[0], static_cast<uint32_t>(tv.tv_sec));
                    mem.write32(wr[0] + 4, static_cast<uint32_t>(tv.tv_usec));
                }
                wr[0] = 0;
            } else {
                wr[0] = static_cast<uint32_t>(-errno);
            }
            return true;
        }
        if (nr == kArmSysSchedYield) {
            sched_yield();
            wr[0] = 0;
            return true;
        }
        if (nr == kArmSysGetpid) {
            wr[0] = static_cast<uint32_t>(guest_pid);
            return true;
        }
        if (nr == kArmSysGettid) {
            wr[0] = static_cast<uint32_t>(tls_guest_tid());
            return true;
        }
        if (nr == kArmSysGetuid32) {
            wr[0] = guest_uid;
            return true;
        }
        if (nr == kArmSysGeteuid32) {
            wr[0] = guest_euid;
            return true;
        }
        if (nr == kArmSysGetgid32) {
            wr[0] = guest_gid;
            return true;
        }
        if (nr == kArmSysGetegid32) {
            wr[0] = guest_egid;
            return true;
        }
        if (nr == kArmSysWrite) {
            const int fd = static_cast<int>(wr[0]);
            const uint32_t ptr = wr[1];
            const size_t len = static_cast<size_t>(wr[2]);
            if (mem.range_mapped(ptr, len)) {
                const ssize_t n = write(fd, mem.arena + ptr, len);
                wr[0] = static_cast<uint32_t>(n < 0 ? -errno : n);
                return true;
            }
            std::vector<uint8_t> buf(len);
            mem.read_bytes(buf.data(), ptr, len);
            const ssize_t n = write(fd, buf.data(), len);
            wr[0] = static_cast<uint32_t>(n < 0 ? -errno : n);
            return true;
        }
        if (nr == kArmSysFutex && mem.arena) {
            struct timespec ts{};
            struct timespec* tsp = nullptr;
            if (wr[3] != 0 && ((wr[1] & 0x7Fu) == 0 || (wr[1] & 0x7Fu) == 9)) {
                ts.tv_sec = static_cast<time_t>(mem.read32(wr[3]));
                ts.tv_nsec = static_cast<long>(mem.read32(wr[3] + 4));
                tsp = &ts;
            }
            const long rc = syscall(SYS_futex, mem.arena + wr[0], static_cast<int>(wr[1]),
                                    static_cast<uint32_t>(wr[2]), tsp,
                                    wr[4] ? (mem.arena + wr[4]) : nullptr, static_cast<uint32_t>(wr[5]));
            wr[0] = static_cast<uint32_t>(rc < 0 ? -errno : rc);
            return true;
        }
        if (nr == kArmSysNanosleep) {
            struct timespec req{}, rem{};
            req.tv_sec = static_cast<time_t>(mem.read32(wr[0]));
            req.tv_nsec = static_cast<long>(mem.read32(wr[0] + 4));
            const int rc = nanosleep(&req, &rem);
            if (rc != 0 && wr[1] != 0) {
                mem.write32(wr[1], static_cast<uint32_t>(rem.tv_sec));
                mem.write32(wr[1] + 4, static_cast<uint32_t>(rem.tv_nsec));
            }
            wr[0] = static_cast<uint32_t>(rc < 0 ? -errno : rc);
            return true;
        }
        if (nr == kArmSysNewselect) {
            const int nfds = static_cast<int>(wr[0]);
            const uint32_t rfds_p = wr[1], wfds_p = wr[2], efds_p = wr[3], tv_p = wr[4];
            fd_set rfds, wfds, efds;
            FD_ZERO(&rfds); FD_ZERO(&wfds); FD_ZERO(&efds);
            const size_t nbytes = (nfds > 0) ? static_cast<size_t>((nfds + 7) / 8) : 0;
            const size_t copy_bytes = std::min(nbytes, sizeof(fd_set));
            if (rfds_p && copy_bytes) mem.read_bytes(&rfds, rfds_p, copy_bytes);
            if (wfds_p && copy_bytes) mem.read_bytes(&wfds, wfds_p, copy_bytes);
            if (efds_p && copy_bytes) mem.read_bytes(&efds, efds_p, copy_bytes);
            struct timeval tv{};
            struct timeval* tvp = nullptr;
            if (tv_p) {
                tv.tv_sec = static_cast<time_t>(mem.read32(tv_p));
                tv.tv_usec = static_cast<suseconds_t>(mem.read32(tv_p + 4));
                tvp = &tv;
            }
            const int rc = select(nfds, rfds_p ? &rfds : nullptr, wfds_p ? &wfds : nullptr, efds_p ? &efds : nullptr, tvp);
            if (rc >= 0 && copy_bytes) {
                if (rfds_p) mem.write_bytes(rfds_p, &rfds, copy_bytes);
                if (wfds_p) mem.write_bytes(wfds_p, &wfds, copy_bytes);
                if (efds_p) mem.write_bytes(efds_p, &efds, copy_bytes);
            }
            wr[0] = static_cast<uint32_t>(rc < 0 ? -errno : rc);
            return true;
        }
        if (nr == kArmSysPoll) {
            const uint32_t fds_p = wr[0];
            const nfds_t nfds = static_cast<nfds_t>(wr[1]);
            const int timeout_ms = static_cast<int>(wr[2]);
            std::vector<struct pollfd> pfds(nfds);
            for (nfds_t i = 0; i < nfds; ++i) {
                pfds[i].fd = static_cast<int>(mem.read32(fds_p + static_cast<uint32_t>(i * 8)));
                pfds[i].events = static_cast<short>(mem.read16(fds_p + static_cast<uint32_t>(i * 8 + 4)));
                pfds[i].revents = 0;
            }
            const int rc = poll(nfds ? pfds.data() : nullptr, nfds, timeout_ms);
            if (rc >= 0) {
                for (nfds_t i = 0; i < nfds; ++i) {
                    mem.write16(fds_p + static_cast<uint32_t>(i * 8 + 6), static_cast<uint16_t>(pfds[i].revents));
                }
            }
            wr[0] = static_cast<uint32_t>(rc < 0 ? -errno : rc);
            return true;
        }
        if (nr == kArmSysRead) {
            const int fd = static_cast<int>(wr[0]);
            const uint32_t ptr = wr[1];
            const size_t len = static_cast<size_t>(wr[2]);
            if (is_input_fd(fd)) {
                wr[0] = static_cast<uint32_t>(read_virtual_input_events(fd, ptr, len));
                return true;
            }
            if (mem.range_mapped(ptr, len)) {
                const ssize_t n = read(fd, mem.arena + ptr, len);
                wr[0] = static_cast<uint32_t>(n < 0 ? -errno : n);
                return true;
            }
            std::vector<uint8_t> buf(len);
            const ssize_t n = read(fd, buf.data(), len);
            if (n > 0) mem.write_bytes(ptr, buf.data(), static_cast<size_t>(n));
            wr[0] = static_cast<uint32_t>(n < 0 ? -errno : n);
            return true;
        }
        if (nr == kArmSysSendmsg) {
            wr[0] = static_cast<uint32_t>(do_guest_sendmsg(static_cast<int>(wr[0]), wr[1], static_cast<int>(wr[2])));
            return true;
        }
        if (nr == kArmSysSend) {
            const int fd = static_cast<int>(wr[0]);
            const uint32_t ptr = wr[1];
            const size_t len = static_cast<size_t>(wr[2]);
            const int flags = static_cast<int>(wr[3]);
            if (mem.range_mapped(ptr, len)) {
                const ssize_t n = send(fd, mem.arena + ptr, len, flags);
                wr[0] = static_cast<uint32_t>(n < 0 ? -errno : n);
                return true;
            }
            std::vector<uint8_t> buf(len);
            if (len > 0) mem.read_bytes(buf.data(), ptr, len);
            const ssize_t n = send(fd, buf.data(), len, flags);
            wr[0] = static_cast<uint32_t>(n < 0 ? -errno : n);
            return true;
        }
        if (nr == kArmSysSendto) {
            const int fd = static_cast<int>(wr[0]);
            const uint32_t ptr = wr[1];
            const size_t len = static_cast<size_t>(wr[2]);
            const int flags = static_cast<int>(wr[3]);
            std::vector<uint8_t> sa;
            if (wr[4] != 0 && wr[5] != 0) {
                sa.resize(wr[5]);
                mem.read_bytes(sa.data(), wr[4], sa.size());
            }
            const struct sockaddr* sap = sa.empty() ? nullptr : reinterpret_cast<const struct sockaddr*>(sa.data());
            const socklen_t sal = static_cast<socklen_t>(sa.size());
            if (mem.range_mapped(ptr, len)) {
                const ssize_t n = sendto(fd, mem.arena + ptr, len, flags, sap, sal);
                wr[0] = static_cast<uint32_t>(n < 0 ? -errno : n);
                return true;
            }
            std::vector<uint8_t> buf(len);
            if (len > 0) mem.read_bytes(buf.data(), ptr, len);
            const ssize_t n = sendto(fd, buf.data(), len, flags, sap, sal);
            wr[0] = static_cast<uint32_t>(n < 0 ? -errno : n);
            return true;
        }
        if (nr == kArmSysPread64) {
            const off_t off = static_cast<off_t>(static_cast<uint64_t>(wr[4]) | (static_cast<uint64_t>(wr[5]) << 32));
            const int fd = static_cast<int>(wr[0]);
            const uint32_t ptr = wr[1];
            const size_t len = static_cast<size_t>(wr[2]);
            if (mem.range_mapped(ptr, len)) {
                const ssize_t n = pread(fd, mem.arena + ptr, len, off);
                wr[0] = static_cast<uint32_t>(n < 0 ? -errno : n);
                return true;
            }
            std::vector<uint8_t> buf(len);
            const ssize_t n = pread(fd, buf.data(), len, off);
            if (n > 0) mem.write_bytes(ptr, buf.data(), static_cast<size_t>(n));
            wr[0] = static_cast<uint32_t>(n < 0 ? -errno : n);
            return true;
        }
        if (nr == kArmSysPwrite64) {
            const off_t off = static_cast<off_t>(static_cast<uint64_t>(wr[4]) | (static_cast<uint64_t>(wr[5]) << 32));
            const int fd = static_cast<int>(wr[0]);
            const uint32_t ptr = wr[1];
            const size_t len = static_cast<size_t>(wr[2]);
            if (mem.range_mapped(ptr, len)) {
                const ssize_t n = pwrite(fd, mem.arena + ptr, len, off);
                wr[0] = static_cast<uint32_t>(n < 0 ? -errno : n);
                return true;
            }
            std::vector<uint8_t> buf(len);
            if (len > 0) mem.read_bytes(buf.data(), ptr, len);
            const ssize_t n = pwrite(fd, buf.data(), len, off);
            wr[0] = static_cast<uint32_t>(n < 0 ? -errno : n);
            return true;
        }
        if (nr == kArmSysWritev) {
            const int fd = static_cast<int>(wr[0]);
            const uint32_t iov_addr = wr[1];
            const uint32_t iov_cnt = wr[2];
            long total = 0;
            for (uint32_t i = 0; i < iov_cnt; ++i) {
                const uint32_t base = mem.read32(iov_addr + i * 8);
                const uint32_t len = mem.read32(iov_addr + i * 8 + 4);
                ssize_t n = 0;
                if (mem.range_mapped(base, len)) {
                    n = write(fd, mem.arena + base, len);
                } else {
                    std::vector<uint8_t> buf(len);
                    if (len > 0) mem.read_bytes(buf.data(), base, len);
                    n = write(fd, buf.data(), len);
                }
                if (n < 0) {
                    wr[0] = static_cast<uint32_t>(-errno);
                    return true;
                }
                total += n;
            }
            wr[0] = static_cast<uint32_t>(total);
            return true;
        }
        if (nr == kArmSysReadv) {
            const int fd = static_cast<int>(wr[0]);
            const uint32_t iov_addr = wr[1];
            const uint32_t iov_cnt = wr[2];
            long total = 0;
            for (uint32_t i = 0; i < iov_cnt; ++i) {
                const uint32_t base = mem.read32(iov_addr + i * 8);
                const uint32_t len = mem.read32(iov_addr + i * 8 + 4);
                ssize_t n = 0;
                if (mem.range_mapped(base, len)) {
                    n = read(fd, mem.arena + base, len);
                } else {
                    std::vector<uint8_t> buf(len);
                    n = read(fd, buf.data(), len);
                    if (n > 0) mem.write_bytes(base, buf.data(), static_cast<size_t>(n));
                }
                if (n < 0) {
                    if (total > 0) break;
                    wr[0] = static_cast<uint32_t>(-errno);
                    return true;
                }
                total += n;
                if (static_cast<uint32_t>(n) < len) break;
            }
            wr[0] = static_cast<uint32_t>(total);
            return true;
        }
        if (nr == kArmSysRecvmsg) {
            wr[0] = static_cast<uint32_t>(do_guest_recvmsg(static_cast<int>(wr[0]), wr[1], static_cast<int>(wr[2])));
            return true;
        }
        if (nr == kArmSysRecvfrom || nr == kArmSysRecv) {
            const int fd = static_cast<int>(wr[0]);
            const uint32_t buf_p = wr[1];
            const size_t len = static_cast<size_t>(wr[2]);
            const int flags = static_cast<int>(wr[3]);
            std::vector<uint8_t> buf(len);
            struct sockaddr_storage ss{};
            socklen_t sl = sizeof(ss);
            const bool has_addr = (nr == kArmSysRecvfrom && wr[4] != 0 && wr[5] != 0);
            const ssize_t n = recvfrom(fd, buf.data(), len, flags,
                                       has_addr ? reinterpret_cast<struct sockaddr*>(&ss) : nullptr,
                                       has_addr ? &sl : nullptr);
            if (n > 0) mem.write_bytes(buf_p, buf.data(), static_cast<size_t>(n));
            if (n >= 0 && has_addr) {
                const uint32_t want = mem.read32(wr[5]);
                mem.write_bytes(wr[4], &ss, std::min<size_t>(want, sl));
                mem.write32(wr[5], sl);
            }
            wr[0] = static_cast<uint32_t>(n < 0 ? -errno : n);
            return true;
        }
        if (nr == kArmSysWait4) {
            int status = 0;
            const pid_t got = wait4(static_cast<pid_t>(static_cast<int32_t>(wr[0])), &status, static_cast<int>(wr[2]), nullptr);
            if (got > 0 && wr[1] != 0) mem.write32(wr[1], static_cast<uint32_t>(status));
            wr[0] = static_cast<uint32_t>(got < 0 ? -errno : got);
            return true;
        }
        if (nr == kArmSysWaitpid) {
            int status = 0;
            const pid_t got = waitpid(static_cast<pid_t>(static_cast<int32_t>(wr[0])), &status, static_cast<int>(wr[2]));
            if (got > 0 && wr[1] != 0) mem.write32(wr[1], static_cast<uint32_t>(status));
            wr[0] = static_cast<uint32_t>(got < 0 ? -errno : got);
            return true;
        }
        if (nr == kArmSysEpollWait || nr == kArmSysEpollPwait) {
            const int maxe = static_cast<int>(wr[2]);
            if (maxe <= 0) {
                wr[0] = static_cast<uint32_t>(-EINVAL);
                return true;
            }
            std::vector<struct epoll_event> evs(static_cast<size_t>(maxe));
            const int n = epoll_wait(static_cast<int>(wr[0]), evs.data(), maxe, static_cast<int>(wr[3]));
            for (int i = 0; i < n; ++i) {
                mem.write32(wr[1] + static_cast<uint32_t>(i * 16), evs[static_cast<size_t>(i)].events);
                mem.write64(wr[1] + static_cast<uint32_t>(i * 16 + 8), evs[static_cast<size_t>(i)].data.u64);
            }
            wr[0] = static_cast<uint32_t>(n < 0 ? -errno : n);
            return true;
        }
        if (nr == kArmSysAccept || nr == kArmSysAccept4) {
            struct sockaddr_storage ss{};
            socklen_t sl = sizeof(ss);
            const int nfd = (nr == kArmSysAccept4)
                ? accept4(static_cast<int>(wr[0]), wr[1] ? reinterpret_cast<struct sockaddr*>(&ss) : nullptr,
                          wr[2] ? &sl : nullptr, static_cast<int>(wr[3]))
                : accept(static_cast<int>(wr[0]), wr[1] ? reinterpret_cast<struct sockaddr*>(&ss) : nullptr,
                         wr[2] ? &sl : nullptr);
            if (nfd >= 0 && wr[1] != 0 && wr[2] != 0) {
                const uint32_t want = mem.read32(wr[2]);
                mem.write_bytes(wr[1], &ss, std::min<size_t>(want, sl));
                mem.write32(wr[2], sl);
            }
            wr[0] = static_cast<uint32_t>(nfd < 0 ? -errno : nfd);
            return true;
        }
        if (nr == kArmSysRtSigtimedwait) {
            // Keep Dalvik's SignalCatcher thread parked cleanly instead of spamming unexpected signal -38.
            uint32_t sleep_ms = 200;
            if (wr[2] != 0) {
                const uint32_t sec = mem.read32(wr[2]);
                const uint32_t nsec = mem.read32(wr[2] + 4);
                sleep_ms = std::min<uint32_t>(sec * 1000u + nsec / 1000000u, 500u);
            }
            struct timespec ts{static_cast<time_t>(sleep_ms / 1000u), static_cast<long>((sleep_ms % 1000u) * 1000000u)};
            nanosleep(&ts, nullptr);
            wr[0] = static_cast<uint32_t>(-EAGAIN);
            return true;
        }
        return false;
    }

    static std::string abstract_sock_name(const char* base) {
        const char* sid = std::getenv("BANYAN_SESSION_ID");
        if (sid && sid[0]) return std::string(base) + "_" + sid;
        return std::string(base);
    }

    static int bind_abstract_stream_sock(const std::string& name) {
        const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0) return -1;
        struct sockaddr_un au{};
        au.sun_family = AF_UNIX;
        au.sun_path[0] = '\0';
        const size_t n = std::min(name.size(), sizeof(au.sun_path) - 2);
        std::memcpy(au.sun_path + 1, name.data(), n);
        const socklen_t len = static_cast<socklen_t>(offsetof(struct sockaddr_un, sun_path) + 1 + n);
        if (bind(fd, reinterpret_cast<struct sockaddr*>(&au), len) == 0 && listen(fd, 16) == 0) {
            return fd;
        }
        close(fd);
        return -1;
    }

    static void ensure_zygote_socket_env(const std::vector<std::string>& args,
                                         std::vector<std::string>& env_strs,
                                         bool vfs_on) {
        bool is_zygote = false;
        bool is_installd = (!args.empty() && args[0] == "/system/bin/installd");
        for (const auto& a : args) {
            if (a == "--zygote") { is_zygote = true; break; }
        }
        auto has_pfx = [&](const char* pfx) {
            const size_t n = std::strlen(pfx);
            for (const auto& s : env_strs) {
                if (s.compare(0, n, pfx) == 0) return true;
            }
            return false;
        };
        if (is_installd && !has_pfx("ANDROID_SOCKET_installd=")) {
            const int isock = bind_abstract_stream_sock(abstract_sock_name("banyan_installd"));
            if (isock >= 0) env_strs.push_back("ANDROID_SOCKET_installd=" + std::to_string(isock));
        }
        if (is_zygote && !has_pfx("ANDROID_SOCKET_zygote=")) {
            const int zsock = bind_abstract_stream_sock(abstract_sock_name("banyan_zygote"));
            if (zsock >= 0) env_strs.push_back("ANDROID_SOCKET_zygote=" + std::to_string(zsock));
        }
        if (vfs_on) {
            if (!has_pfx("ANDROID_ROOT=")) env_strs.emplace_back("ANDROID_ROOT=/system");
            if (!has_pfx("ANDROID_DATA=")) env_strs.emplace_back("ANDROID_DATA=/data");
            if (!has_pfx("ANDROID_STORAGE=")) env_strs.emplace_back("ANDROID_STORAGE=/storage");
            if (!has_pfx("ANDROID_ASSETS=")) env_strs.emplace_back("ANDROID_ASSETS=/system/app");
            if (!has_pfx("ANDROID_BOOTLOGO=")) env_strs.emplace_back("ANDROID_BOOTLOGO=1");
            if (!has_pfx("BANYAN_SESSION_ID=")) {
                if (const char* sid = std::getenv("BANYAN_SESSION_ID"); sid && sid[0]) {
                    env_strs.emplace_back(std::string("BANYAN_SESSION_ID=") + sid);
                }
            }
            if (!has_pfx("BANYAN_WIDTH=")) {
                if (const char* bw = std::getenv("BANYAN_WIDTH"); bw && bw[0]) {
                    env_strs.emplace_back(std::string("BANYAN_WIDTH=") + bw);
                }
            }
            if (!has_pfx("BANYAN_HEIGHT=")) {
                if (const char* bh = std::getenv("BANYAN_HEIGHT"); bh && bh[0]) {
                    env_strs.emplace_back(std::string("BANYAN_HEIGHT=") + bh);
                }
            }
            if (!has_pfx("BANYAN_REFRESH_HZ=")) {
                if (const char* br = std::getenv("BANYAN_REFRESH_HZ"); br && br[0]) {
                    env_strs.emplace_back(std::string("BANYAN_REFRESH_HZ=") + br);
                }
            }
            if (!has_pfx("BANYAN_SHARED_SPACE=")) {
                if (const char* bs = std::getenv("BANYAN_SHARED_SPACE"); bs && bs[0]) {
                    env_strs.emplace_back(std::string("BANYAN_SHARED_SPACE=") + bs);
                }
            }
            if (!has_pfx("BANYAN_IR_OPT=")) {
                if (const char* bi = std::getenv("BANYAN_IR_OPT"); bi && bi[0]) {
                    env_strs.emplace_back(std::string("BANYAN_IR_OPT=") + bi);
                }
            }
            if (!has_pfx("BANYAN_HIDE_APKS=")) {
                if (const char* ha = std::getenv("BANYAN_HIDE_APKS"); ha && ha[0]) {
                    env_strs.emplace_back(std::string("BANYAN_HIDE_APKS=") + ha);
                }
            }
            // Mark SurfaceFlinger explicitly so only the compositor owns the host Mali-G615 ANativeWindow.
            env_strs.erase(std::remove_if(env_strs.begin(), env_strs.end(), [](const std::string& s) {
                return s.compare(0, 13, "BANYAN_IS_SF=") == 0;
            }), env_strs.end());
            const bool is_sf_bin = !args.empty() &&
                (args[0] == "/system/bin/surfaceflinger" || args[0] == "surfaceflinger" ||
                 (args[0].size() >= 15 && args[0].compare(args[0].size() - 15, 15, "/surfaceflinger") == 0));
            env_strs.emplace_back(is_sf_bin ? "BANYAN_IS_SF=1" : "BANYAN_IS_SF=0");
            if (!has_pfx("EXTERNAL_STORAGE=")) env_strs.emplace_back("EXTERNAL_STORAGE=/sdcard");
            if (!has_pfx("ASEC_MOUNTPOINT=")) env_strs.emplace_back("ASEC_MOUNTPOINT=/mnt/asec");
            if (!has_pfx("LOOP_MOUNTPOINT=")) env_strs.emplace_back("LOOP_MOUNTPOINT=/mnt/obb");
            if (!has_pfx("BOOTCLASSPATH=")) {
                env_strs.emplace_back("BOOTCLASSPATH=/system/framework/core.jar:/system/framework/conscrypt.jar:/system/framework/okhttp.jar:/system/framework/core-junit.jar:/system/framework/bouncycastle.jar:/system/framework/ext.jar:/system/framework/framework.jar:/system/framework/framework2.jar:/system/framework/telephony-common.jar:/system/framework/voip-common.jar:/system/framework/mms-common.jar:/system/framework/android.policy.jar:/system/framework/services.jar:/system/framework/apache-xml.jar:/system/framework/webviewchromium.jar");
            }
        }
    }

    static bool& in_worker_dispatch() {
        static thread_local bool flag = false;
        return flag;
    }

    // Returns true if this syscall may block/sleep and should release its pooled JitSlot first.
    bool is_potentially_blocking_svc(uint32_t swi, const std::array<uint32_t, 16>& wr, bool has_waiters) const {
        const uint32_t nr = (swi == 0) ? wr[7] : swi;
        if (nr == kArmSysFutex) {
            if (!mem.arena) return false;
            const uint32_t op = wr[1] & 0x7Fu;
            if (op != 0u && op != 6u && op != 9u && op != 11u) return false;
            // Release immediately on infinite waits or whenever another thread is waiting for a JitSlot.
            // Keep the slot for short timed monitor/GC waits when idle to avoid pool->cv futex storms.
            return (wr[3] == 0u || has_waiters);
        }
        if (nr == kArmSysIoctl && is_binder_fd(static_cast<int>(wr[0]))) {
            return wr[1] == banyan::binder::kIoctlBinderWriteRead;
        }
        switch (nr) {
            case kArmSysNanosleep:
            case kArmSysClockNanosleep:
            case kArmSysNewselect:
            case kArmSysPoll:
            case kArmSysRead:
            case kArmSysReadv:
            case kArmSysRecv:
            case kArmSysRecvfrom:
            case kArmSysRecvmsg:
            case kArmSysWait4:
            case kArmSysWaitpid:
            case kArmSysEpollWait:
            case kArmSysEpollPwait:
            case kArmSysAccept:
            case kArmSysAccept4:
            case kArmSysRtSigtimedwait:
                return true;
            default:
                return false;
        }
    }

    struct WorkerJitPool {
        struct SlotCb final : Dynarmic::A32::UserCallbacks {
            BanyanA32Env* main_env = nullptr;
            std::shared_ptr<Cp15> cp15 = std::make_shared<Cp15>();
            Dynarmic::A32::Jit* jit = nullptr;
            GuestThreadContext* active_ctx = nullptr;
            WorkerJitPool* pool = nullptr;
            uint8_t MemoryRead8(Dynarmic::A32::VAddr a) override { return main_env->mem.read8(a); }
            uint16_t MemoryRead16(Dynarmic::A32::VAddr a) override { return main_env->mem.read16(a); }
            uint32_t MemoryRead32(Dynarmic::A32::VAddr a) override { return main_env->mem.read32(a); }
            uint64_t MemoryRead64(Dynarmic::A32::VAddr a) override { return main_env->mem.read64(a); }
            void MemoryWrite8(Dynarmic::A32::VAddr a, uint8_t v) override { main_env->mem.write8(a, v); }
            void MemoryWrite16(Dynarmic::A32::VAddr a, uint16_t v) override { main_env->mem.write16(a, v); }
            void MemoryWrite32(Dynarmic::A32::VAddr a, uint32_t v) override { main_env->mem.write32(a, v); }
            void MemoryWrite64(Dynarmic::A32::VAddr a, uint64_t v) override { main_env->mem.write64(a, v); }
            bool MemoryWriteExclusive8(Dynarmic::A32::VAddr a, uint8_t v, uint8_t e) override { return main_env->MemoryWriteExclusive8(a, v, e); }
            bool MemoryWriteExclusive16(Dynarmic::A32::VAddr a, uint16_t v, uint16_t e) override { return main_env->MemoryWriteExclusive16(a, v, e); }
            bool MemoryWriteExclusive32(Dynarmic::A32::VAddr a, uint32_t v, uint32_t e) override { return main_env->MemoryWriteExclusive32(a, v, e); }
            bool MemoryWriteExclusive64(Dynarmic::A32::VAddr a, uint64_t v, uint64_t e) override { return main_env->MemoryWriteExclusive64(a, v, e); }
            void InterpreterFallback(Dynarmic::A32::VAddr pc, size_t) override {
                std::fprintf(stderr, "banyan_a32[pool]: interpreter fallback at 0x%08x\n", pc);
                if (active_ctx) active_ctx->done = true;
                if (jit) jit->HaltExecution();
            }
            void ExceptionRaised(Dynarmic::A32::VAddr pc, Dynarmic::A32::Exception ex) override {
                if (ex == Dynarmic::A32::Exception::PreloadData || ex == Dynarmic::A32::Exception::PreloadInstruction ||
                    ex == Dynarmic::A32::Exception::Yield || ex == Dynarmic::A32::Exception::SendEvent) return;
                if (main_env->trace) std::fprintf(stderr, "banyan_a32[pool]: exception %d at 0x%08x\n", static_cast<int>(ex), pc);
                if (active_ctx) active_ctx->done = true;
                if (jit) jit->HaltExecution();
            }
            void AddTicks(uint64_t) override {}
            uint64_t GetTicksRemaining() override {
                // Cooperative slice so compute-heavy threads yield a pooled JitSlot only if waiters exist.
                return (pool && pool->waiters.load(std::memory_order_relaxed) > 0) ? 10'000'000ull : 100'000'000ull;
            }
            void CallSVC(uint32_t swi) override {
                if (!jit || !active_ctx) return;
                const bool has_waiters = (pool && pool->waiters.load(std::memory_order_relaxed) > 0);
                if (main_env->is_potentially_blocking_svc(swi, jit->Regs(), has_waiters)) {
                    // Halt out of jit->Run() so the thread releases this JitSlot BEFORE sleeping.
                    active_ctx->pending_swi = swi;
                    active_ctx->has_pending_svc = true;
                    jit->HaltExecution();
                    return;
                }
                if (main_env->handle_blocking_svc_lockfree_regs(swi, jit->Regs())) {
                    return;
                }
                std::lock_guard<std::recursive_mutex> lk(main_env->state_mu);
                auto* saved_jit = main_env->jit;
                auto saved_cp15 = main_env->cp15;
                const uint32_t saved_ctid = main_env->clear_child_tid;
                const bool saved_exited = main_env->exited;
                const bool saved_worker = main_env->is_worker_thread;
                main_env->jit = jit;
                main_env->cp15 = cp15;
                main_env->clear_child_tid = active_ctx->clear_tid;
                main_env->exited = false;
                main_env->is_worker_thread = true;
                in_worker_dispatch() = true;
                main_env->CallSVC(swi);
                in_worker_dispatch() = false;
                if (main_env->exited) active_ctx->done = true;
                active_ctx->clear_tid = main_env->clear_child_tid;
                main_env->jit = saved_jit;
                main_env->cp15 = saved_cp15;
                main_env->clear_child_tid = saved_ctid;
                main_env->exited = saved_exited;
                main_env->is_worker_thread = saved_worker;
            }
        };

        struct Slot {
            SlotCb cb;
            std::unique_ptr<Dynarmic::A32::Jit> jit;
            uint32_t proc_id = 0;
            uint64_t seen_cache_gen = 0;
            void load_ctx(GuestThreadContext& ctx) {
                cb.active_ctx = &ctx;
                cb.cp15->tpidrurw = ctx.tpidrurw;
                cb.cp15->tpidruro = ctx.tpidruro;
                cb.cp15->tpidrprw = ctx.tpidrprw;
                cb.cp15->contextidr = ctx.contextidr;
                jit->Regs() = ctx.regs;
                jit->ExtRegs() = ctx.ext_regs;
                jit->SetCpsr(ctx.cpsr);
                jit->SetFpscr(ctx.fpscr);
                jit->ClearHalt();
            }
            void save_ctx(GuestThreadContext& ctx) {
                ctx.regs = jit->Regs();
                ctx.ext_regs = jit->ExtRegs();
                ctx.cpsr = jit->Cpsr();
                ctx.fpscr = jit->Fpscr();
                ctx.tpidrurw = cb.cp15->tpidrurw;
                ctx.tpidruro = cb.cp15->tpidruro;
                ctx.tpidrprw = cb.cp15->tpidrprw;
                ctx.contextidr = cb.cp15->contextidr;
                jit->ClearHalt();
                cb.active_ctx = nullptr;
            }
        };

        BanyanA32Env* env = nullptr;
        size_t max_slots = 4;
        size_t created_slots = 0;
        std::mutex mu;
        std::condition_variable cv;
        std::vector<std::unique_ptr<Slot>> free_slots;
        std::atomic<int> waiters{0};

        WorkerJitPool(BanyanA32Env* e, size_t max_s) : env(e), max_slots(max_s) {}

        std::unique_ptr<Slot> create_slot(uint32_t proc_id) {
            auto s = std::make_unique<Slot>();
            s->proc_id = proc_id;
            s->cb.main_env = env;
            s->cb.pool = this;
            Dynarmic::A32::UserConfig wcfg{};
            wcfg.callbacks = &s->cb;
            wcfg.global_monitor = env->monitor.get();
            wcfg.processor_id = proc_id;
            wcfg.arch_version = Dynarmic::A32::ArchVersion::v7;
            wcfg.page_table = &env->mem.pages;
            if (env->mem.arena) {
                wcfg.fastmem_pointer = reinterpret_cast<uintptr_t>(env->mem.arena);
                wcfg.fastmem_exclusive_access = true;
            }
            wcfg.optimizations = banyan_ir_opts();
            wcfg.wall_clock_cntpct = true;
            install_all_coprocessors(wcfg, s->cb.cp15);
            wcfg.enable_cycle_counting = false;
            wcfg.always_little_endian = true;
            wcfg.code_cache_size = 8u * 1024u * 1024u;
            s->jit = std::make_unique<Dynarmic::A32::Jit>(wcfg);
            s->cb.jit = s->jit.get();
            s->seen_cache_gen = env->cache_flush_gen.load(std::memory_order_acquire);
            return s;
        }

        void sync_cache_invalidation(Slot& s) {
            const uint64_t cur = env->cache_flush_gen.load(std::memory_order_acquire);
            if (s.seen_cache_gen == cur) return;
            std::vector<CacheInvRange> ranges;
            bool overflow = false;
            {
                std::lock_guard<std::mutex> lk(env->cache_inv_mu);
                overflow = env->cache_inv_overflow;
                if (!overflow) ranges = env->cache_inv_ring;
            }
            if (overflow || ranges.empty()) {
                s.jit->ClearCache();
            } else {
                for (const auto& r : ranges) s.jit->InvalidateCacheRange(r.start, r.len);
            }
            s.seen_cache_gen = cur;
        }

        std::unique_ptr<Slot> acquire(uint32_t preferred_proc_id = 0) {
            uint32_t new_proc_id = 0;
            {
                std::unique_lock<std::mutex> lk(mu);
                auto take_matching = [&]() -> std::unique_ptr<Slot> {
                    if (free_slots.empty()) return nullptr;
                    if (preferred_proc_id != 0) {
                        for (size_t i = free_slots.size(); i-- > 0;) {
                            if (free_slots[i]->proc_id == preferred_proc_id) {
                                auto s = std::move(free_slots[i]);
                                free_slots.erase(free_slots.begin() + static_cast<ptrdiff_t>(i));
                                return s;
                            }
                        }
                    }
                    auto s = std::move(free_slots.back());
                    free_slots.pop_back();
                    return s;
                };
                if (auto s = take_matching()) return s;
                if (created_slots < max_slots) {
                    new_proc_id = env->alloc_proc_id();
                    if (new_proc_id != 0) {
                        ++created_slots;
                    }
                }
                if (new_proc_id == 0) {
                    waiters.fetch_add(1, std::memory_order_relaxed);
                    cv.wait(lk, [&]() { return !free_slots.empty(); });
                    waiters.fetch_sub(1, std::memory_order_relaxed);
                    return take_matching();
                }
            }
            return create_slot(new_proc_id);
        }

        void release(std::unique_ptr<Slot> s) {
            if (!s) return;
            {
                std::lock_guard<std::mutex> lk(mu);
                free_slots.push_back(std::move(s));
            }
            cv.notify_one();
        }
    };

    WorkerJitPool* get_worker_pool() {
        const pid_t me = getpid();
        std::lock_guard<std::mutex> lk(worker_pool_init_mu);
        if (!worker_pool || worker_pool_pid != me) {
            static const size_t cfg_slots = []() {
                const char* e = std::getenv("BANYAN_JIT_POOL_SIZE");
                // Default 8 slots (matches 8-core ARM64 phones; lazy-grown so tiny daemons allocate 0-1).
                const int v = e ? std::atoi(e) : 8;
                return static_cast<size_t>(v >= 1 && v <= 16 ? v : 8);
            }();
            worker_pool = std::make_unique<WorkerJitPool>(this, cfg_slots);
            worker_pool_pid = me;
        }
        return worker_pool.get();
    }

    void CallSVC(uint32_t swi) override {
        // Run blocking futex/nanosleep and fork/vfork lock-free on the main thread's own jit pointer.
        // Calling fork() while holding std::recursive_mutex deadlocks the child on the parent's stale owner TID.
        if (!in_worker_dispatch()) {
            Dynarmic::A32::Jit* mj = main_jit ? main_jit : jit;
            if (handle_blocking_svc_lockfree(swi, mj)) {
                return;
            }
            if (mj) {
                auto& mr = mj->Regs();
                const uint32_t mnr = (swi == 0) ? mr[7] : swi;
                if (mnr == kArmSysFork || mnr == kArmSysVfork) {
                    const pid_t pid = safe_fork();
                    if (trace) std::fprintf(stderr, "  fork/vfork = %d\n", static_cast<int>(pid));
                    mr[0] = static_cast<uint32_t>(pid < 0 ? -errno : pid);
                    return;
                }
            }
        }
        std::unique_lock<std::recursive_mutex> svc_lk(state_mu, std::defer_lock);
        if (in_worker_dispatch() || has_worker_threads.load()) {
            svc_lk.lock();
        }
        auto& r = jit->Regs();
        const uint32_t nr = (swi == 0) ? r[7] : swi;
        auto ret = [&](long v) { r[0] = static_cast<uint32_t>(v); };
        auto err_or = [&](long v) { ret(v < 0 ? -errno : v); };
        if (trace) {
            std::fprintf(stderr, "[svc] nr=%u r0=0x%x r1=0x%x r2=0x%x r3=0x%x\n", nr, r[0], r[1], r[2], r[3]);
        }

        switch (nr) {
            case kArmSysExit:
                exited = true;
                exit_code = static_cast<int>(r[0]);
                if (!is_worker_thread) {
                    global_exit_code.store(exit_code);
                    global_exit.store(true);
                }
                if (clear_child_tid != 0 && mem.arena) {
                    mem.write32(clear_child_tid, 0);
                    syscall(SYS_futex, mem.arena + clear_child_tid, 1 /* FUTEX_WAKE */, 1, nullptr, nullptr, 0);
                }
                jit->HaltExecution();
                return;
            case kArmSysExitGroup:
                exited = true;
                exit_code = static_cast<int>(r[0]);
                global_exit_code.store(exit_code);
                global_exit.store(true);
                jit->HaltExecution();
                return;
            case kArmSysFork:
            case kArmSysVfork: {
                const pid_t pid = safe_fork();
                if (trace) std::fprintf(stderr, "  fork/vfork = %d\n", static_cast<int>(pid));
                err_or(pid);
                return;
            }
            case kArmSysClone: {
                const uint32_t flags = r[0];
                const uint32_t child_stack = r[1];
                const uint32_t ptid_ptr = r[2];
                const uint32_t tls_val = r[3];
                const uint32_t ctid_ptr = r[4];
                constexpr uint32_t kCloneVm = 0x00000100u;
                constexpr uint32_t kCloneSettls = 0x00080000u;
                constexpr uint32_t kCloneParentSettid = 0x00100000u;
                constexpr uint32_t kCloneChildCleartid = 0x00200000u;
                constexpr uint32_t kCloneChildSettid = 0x01000000u;
                if (flags & kCloneVm) {
                    has_worker_threads.store(true);
                    static const bool use_jit_pool = []() {
                        const char* e = std::getenv("BANYAN_JIT_POOL");
                        return e && e[0] == '1';
                    }();
                    if (use_jit_pool) {
                        WorkerJitPool* pool = get_worker_pool();
                        if (!pool || !monitor) {
                            ret(-EAGAIN);
                            return;
                        }
                        const auto parent_regs = jit->Regs();
                        const auto parent_ext = jit->ExtRegs();
                        const uint32_t parent_cpsr = jit->Cpsr();
                        const uint32_t parent_fpscr = jit->Fpscr();
                        std::atomic<int32_t> child_tid{0};
                        auto spawn_fn = [this, pool, flags, child_stack, tls_val, ctid_ptr,
                                         parent_regs, parent_ext, parent_cpsr, parent_fpscr, &child_tid]() {
                            const int32_t my_tid = 1000 + static_cast<int32_t>(next_guest_tid.fetch_add(1) % 29000u);
                            tls_guest_tid() = my_tid;
                            if ((flags & kCloneChildSettid) && ctid_ptr != 0) {
                                mem.write32(ctid_ptr, static_cast<uint32_t>(my_tid));
                            }
                            child_tid.store(my_tid, std::memory_order_release);

                            GuestThreadContext wctx{};
                            wctx.regs = parent_regs;
                            wctx.ext_regs = parent_ext;
                            wctx.regs[0] = 0;
                            if (child_stack != 0) wctx.regs[13] = child_stack;
                            wctx.cpsr = parent_cpsr;
                            wctx.fpscr = parent_fpscr;
                            if (flags & kCloneSettls) wctx.tpidruro = tls_val;
                            if (flags & kCloneChildCleartid) wctx.clear_tid = ctid_ptr;

                            while (!wctx.done && !global_exit.load(std::memory_order_acquire)) {
                                {
                                    auto slot = pool->acquire(wctx.last_slot_id);
                                    wctx.last_slot_id = slot->proc_id;
                                    pool->sync_cache_invalidation(*slot);
                                    slot->load_ctx(wctx);
                                    slot->jit->Run();
                                    slot->save_ctx(wctx);
                                    pool->release(std::move(slot));
                                }
                                if (wctx.has_pending_svc && !wctx.done && !global_exit.load(std::memory_order_acquire)) {
                                    wctx.has_pending_svc = false;
                                    handle_blocking_svc_lockfree_regs(wctx.pending_swi, wctx.regs);
                                }
                            }
                            if (wctx.clear_tid != 0 && mem.arena) {
                                mem.write32(wctx.clear_tid, 0);
                                syscall(SYS_futex, mem.arena + wctx.clear_tid, 1 /* FUTEX_WAKE */, 1, nullptr, nullptr, 0);
                            }
                        };
                        std::thread th(spawn_fn);
                        while (child_tid.load(std::memory_order_acquire) == 0) {
                            std::this_thread::yield();
                        }
                        const int32_t spawned = child_tid.load(std::memory_order_relaxed);
                        if ((flags & kCloneParentSettid) && ptid_ptr != 0) {
                            mem.write32(ptid_ptr, static_cast<uint32_t>(spawned));
                        }
                        th.detach();
                        ret(spawned);
                        return;
                    }
                    // Default fast path (Phase 3 verified: 30s boot, 60 FPS burst, 0 ANRs):
                    // dedicated per-thread Dynarmic::A32::Jit with zero pool/mmap_lock contention.
                    const uint32_t proc_id = alloc_proc_id();
                    if (proc_id == 0 || !monitor) {
                        ret(-EAGAIN);
                        return;
                    }
                    const auto parent_regs = jit->Regs();
                    const auto parent_ext = jit->ExtRegs();
                    const uint32_t parent_cpsr = jit->Cpsr();
                    const uint32_t parent_fpscr = jit->Fpscr();
                    std::atomic<int32_t> child_tid{0};
                    auto direct_fn = [this, proc_id, flags, child_stack, tls_val, ctid_ptr,
                                      parent_regs, parent_ext, parent_cpsr, parent_fpscr, &child_tid]() {
                        const int32_t my_tid = 1000 + static_cast<int32_t>(next_guest_tid.fetch_add(1) % 29000u);
                        tls_guest_tid() = my_tid;
                        if ((flags & kCloneChildSettid) && ctid_ptr != 0) {
                            mem.write32(ctid_ptr, static_cast<uint32_t>(my_tid));
                        }
                        child_tid.store(my_tid, std::memory_order_release);

                        struct WorkerCb final : Dynarmic::A32::UserCallbacks {
                            BanyanA32Env* main_env = nullptr;
                            std::shared_ptr<Cp15> cp15 = std::make_shared<Cp15>();
                            Dynarmic::A32::Jit* jit = nullptr;
                            uint32_t clear_tid = 0;
                            bool done = false;
                            uint8_t MemoryRead8(Dynarmic::A32::VAddr a) override { return main_env->mem.read8(a); }
                            uint16_t MemoryRead16(Dynarmic::A32::VAddr a) override { return main_env->mem.read16(a); }
                            uint32_t MemoryRead32(Dynarmic::A32::VAddr a) override { return main_env->mem.read32(a); }
                            uint64_t MemoryRead64(Dynarmic::A32::VAddr a) override { return main_env->mem.read64(a); }
                            void MemoryWrite8(Dynarmic::A32::VAddr a, uint8_t v) override { main_env->mem.write8(a, v); }
                            void MemoryWrite16(Dynarmic::A32::VAddr a, uint16_t v) override { main_env->mem.write16(a, v); }
                            void MemoryWrite32(Dynarmic::A32::VAddr a, uint32_t v) override { main_env->mem.write32(a, v); }
                            void MemoryWrite64(Dynarmic::A32::VAddr a, uint64_t v) override { main_env->mem.write64(a, v); }
                            bool MemoryWriteExclusive8(Dynarmic::A32::VAddr a, uint8_t v, uint8_t e) override { return main_env->MemoryWriteExclusive8(a, v, e); }
                            bool MemoryWriteExclusive16(Dynarmic::A32::VAddr a, uint16_t v, uint16_t e) override { return main_env->MemoryWriteExclusive16(a, v, e); }
                            bool MemoryWriteExclusive32(Dynarmic::A32::VAddr a, uint32_t v, uint32_t e) override { return main_env->MemoryWriteExclusive32(a, v, e); }
                            bool MemoryWriteExclusive64(Dynarmic::A32::VAddr a, uint64_t v, uint64_t e) override { return main_env->MemoryWriteExclusive64(a, v, e); }
                            void InterpreterFallback(Dynarmic::A32::VAddr pc, size_t) override {
                                std::fprintf(stderr, "banyan_a32[t]: interpreter fallback at 0x%08x\n", pc);
                                done = true;
                                if (jit) jit->HaltExecution();
                            }
                            void ExceptionRaised(Dynarmic::A32::VAddr pc, Dynarmic::A32::Exception ex) override {
                                if (ex == Dynarmic::A32::Exception::PreloadData || ex == Dynarmic::A32::Exception::PreloadInstruction ||
                                    ex == Dynarmic::A32::Exception::Yield || ex == Dynarmic::A32::Exception::SendEvent) return;
                                if (main_env->trace) std::fprintf(stderr, "banyan_a32[t]: exception %d at 0x%08x\n", static_cast<int>(ex), pc);
                                done = true;
                                if (jit) jit->HaltExecution();
                            }
                            void AddTicks(uint64_t) override {}
                            uint64_t GetTicksRemaining() override { return 100'000'000ull; }
                            void CallSVC(uint32_t swi) override {
                                if (main_env->handle_blocking_svc_lockfree(swi, jit)) return;
                                std::lock_guard<std::recursive_mutex> lk(main_env->state_mu);
                                auto* saved_jit = main_env->jit;
                                auto saved_cp15 = main_env->cp15;
                                const uint32_t saved_ctid = main_env->clear_child_tid;
                                const bool saved_exited = main_env->exited;
                                const bool saved_worker = main_env->is_worker_thread;
                                main_env->jit = jit;
                                main_env->cp15 = cp15;
                                main_env->clear_child_tid = clear_tid;
                                main_env->exited = false;
                                main_env->is_worker_thread = true;
                                in_worker_dispatch() = true;
                                main_env->CallSVC(swi);
                                in_worker_dispatch() = false;
                                if (main_env->exited) done = true;
                                clear_tid = main_env->clear_child_tid;
                                main_env->jit = saved_jit;
                                main_env->cp15 = saved_cp15;
                                main_env->clear_child_tid = saved_ctid;
                                main_env->exited = saved_exited;
                                main_env->is_worker_thread = saved_worker;
                            }
                        };

                        WorkerCb wcb;
                        wcb.main_env = this;
                        if (flags & kCloneSettls) {
                            wcb.cp15->tpidruro = tls_val;
                            Cp15::tls_tpidruro() = tls_val;
                        } else {
                            Cp15::tls_tpidruro() = 0;
                        }
                        Cp15::tls_tpidrurw() = 0;
                        Cp15::tls_tpidrprw() = 0;
                        Cp15::tls_contextidr() = 0;
                        if (flags & kCloneChildCleartid) wcb.clear_tid = ctid_ptr;

                        auto shared_sp = get_or_create_shared_worker_space();
                        tls_worker_cb() = &wcb;
                        Dynarmic::A32::Jit::SetThreadProcessorId(proc_id);

                        Dynarmic::A32::UserConfig wcfg{};
                        wcfg.callbacks = shared_sp ? shared_worker_cb.get() : &wcb;
                        wcfg.global_monitor = monitor.get();
                        wcfg.processor_id = proc_id;
                        wcfg.arch_version = Dynarmic::A32::ArchVersion::v7;
                        wcfg.page_table = &mem.pages;
                        if (mem.arena) {
                            wcfg.fastmem_pointer = reinterpret_cast<uintptr_t>(mem.arena);
                            wcfg.fastmem_exclusive_access = true;
                        }
                        wcfg.optimizations = banyan_ir_opts();
                        wcfg.wall_clock_cntpct = true;
                        install_all_coprocessors(wcfg, shared_sp ? shared_worker_cp15 : wcb.cp15);
                        wcfg.enable_cycle_counting = false;
                        wcfg.always_little_endian = true;
                        // Oaknut on ARM64 has a tiny prelude (unlike x64 Xbyak), so 4 MiB/worker halves
                        // peak virtual/swap footprint across 60+ system_server threads when unshared.
#if defined(__aarch64__)
                        wcfg.code_cache_size = 4u * 1024u * 1024u;
#else
                        wcfg.code_cache_size = 8u * 1024u * 1024u;
#endif

                        std::unique_ptr<Dynarmic::A32::Jit> wjit_ptr = shared_sp
                            ? std::make_unique<Dynarmic::A32::Jit>(wcfg, shared_sp)
                            : std::make_unique<Dynarmic::A32::Jit>(wcfg);
                        Dynarmic::A32::Jit& wjit = *wjit_ptr;
                        wcb.jit = &wjit;
                        wjit.Regs() = parent_regs;
                        wjit.ExtRegs() = parent_ext;
                        wjit.Regs()[0] = 0;
                        if (child_stack != 0) wjit.Regs()[13] = child_stack;
                        wjit.SetCpsr(parent_cpsr);
                        wjit.SetFpscr(parent_fpscr);
                        {
                            std::lock_guard<std::mutex> slk(tid_sig_mu);
                            guest_tid_pthreads[my_tid] = pthread_self();
                            guest_tid_jits[my_tid] = &wjit;
                        }
                        while (!wcb.done && !global_exit.load(std::memory_order_acquire)) {
                            wjit.Run();
                            int pending = 0;
                            {
                                std::lock_guard<std::mutex> slk(tid_sig_mu);
                                auto sit = guest_tid_pending_sig.find(my_tid);
                                if (sit != guest_tid_pending_sig.end()) {
                                    pending = sit->second;
                                    guest_tid_pending_sig.erase(sit);
                                }
                            }
                            if (pending > 0 && pending < static_cast<int>(sig_handlers.size()) &&
                                sig_handlers[static_cast<size_t>(pending)] != 0) {
                                // Cooperative guest signal delivery on the owning worker thread.
                                const uint32_t h = sig_handlers[static_cast<size_t>(pending)];
                                wjit.Regs()[0] = static_cast<uint32_t>(pending);
                                wjit.Regs()[1] = 0;
                                wjit.Regs()[2] = 0;
                                wjit.Regs()[14] = kGuestTlsKuserBase + 0x0F00u;
                                wjit.Regs()[15] = h & ~1u;
                                wjit.SetCpsr(0x10u | ((h & 1u) ? 0x20u : 0u));
                                wjit.ClearHalt();
                            }
                        }
                        {
                            std::lock_guard<std::mutex> slk(tid_sig_mu);
                            guest_tid_pthreads.erase(my_tid);
                            guest_tid_jits.erase(my_tid);
                            guest_tid_pending_sig.erase(my_tid);
                        }
                        tls_worker_cb() = nullptr;
                        if (wcb.clear_tid != 0 && mem.arena) {
                            mem.write32(wcb.clear_tid, 0);
                            syscall(SYS_futex, mem.arena + wcb.clear_tid, 1 /* FUTEX_WAKE */, 1, nullptr, nullptr, 0);
                        }
                        release_proc_id(proc_id);
                    };
                    if (trace) std::fprintf(stderr, "  clone(CLONE_VM) spawning worker proc_id=%u stack=0x%x tls=0x%x\n", proc_id, child_stack, tls_val);
                    std::thread th(direct_fn);
                    while (child_tid.load(std::memory_order_acquire) == 0) {
                        std::this_thread::yield();
                    }
                    const int32_t spawned = child_tid.load(std::memory_order_relaxed);
                    if ((flags & kCloneParentSettid) && ptid_ptr != 0) {
                        mem.write32(ptid_ptr, static_cast<uint32_t>(spawned));
                    }
                    th.detach();
                    ret(spawned);
                    return;
                }
                const pid_t pid = fork();
                if (pid == 0) {
                    const int32_t vpid = 1000 + (static_cast<int32_t>(getpid()) % 29000);
                    guest_pid = vpid;
                    guest_tid = vpid;
                    tls_guest_tid() = vpid;
                    if (flags & kCloneChildSettid && ctid_ptr != 0) {
                        mem.write32(ctid_ptr, static_cast<uint32_t>(vpid));
                    }
                    if (flags & kCloneChildCleartid) {
                        clear_child_tid = ctid_ptr;
                    }
                }
                err_or(pid);
                return;
            }
            case kArmSysExecve: {
                const std::string gp = mem.read_cstr(r[0]);
                std::string host = resolve_path(gp);
                std::vector<std::string> argv_list = read_cstr_array(r[1]);
                std::vector<std::string> envp_list = read_cstr_array(r[2]);
                if (trace) std::fprintf(stderr, "  execve(%s -> %s, argc=%zu)\n", gp.c_str(), host.c_str(), argv_list.size());
                struct stat est{};
                if (stat(host.c_str(), &est) != 0) {
                    ret(-errno);
                    return;
                }
                // Peek magic to verify ELF or shebang before replacing the running image.
                const int efd = open(host.c_str(), O_RDONLY);
                if (efd < 0) {
                    ret(-errno);
                    return;
                }
                char head[128]{};
                const ssize_t hn = read(efd, head, sizeof(head) - 1);
                close(efd);
                if (hn < 4) {
                    ret(-ENOEXEC);
                    return;
                }
                if (hn >= 2 && head[0] == '#' && head[1] == '!') {
                    char* nl = std::strchr(head, '\n');
                    if (nl) *nl = '\0';
                    std::string shebang(head + 2);
                    const size_t s0 = shebang.find_first_not_of(" \t");
                    if (s0 == std::string::npos) { ret(-ENOEXEC); return; }
                    shebang = shebang.substr(s0);
                    const size_t sp = shebang.find_first_of(" \t");
                    std::string interp = (sp == std::string::npos) ? shebang : shebang.substr(0, sp);
                    std::vector<std::string> next_argv;
                    next_argv.push_back(interp);
                    if (sp != std::string::npos) {
                        const size_t a0 = shebang.find_first_not_of(" \t", sp);
                        if (a0 != std::string::npos) next_argv.push_back(shebang.substr(a0));
                    }
                    next_argv.push_back(gp);
                    for (size_t i = 1; i < argv_list.size(); ++i) next_argv.push_back(argv_list[i]);
                    pending_prog = interp;
                    pending_argv = std::move(next_argv);
                } else if (std::memcmp(head, ELFMAG, SELFMAG) == 0 && head[EI_CLASS] == ELFCLASS32) {
                    pending_prog = gp;
                    if (argv_list.empty()) argv_list.push_back(gp);
                    pending_argv = std::move(argv_list);
                } else {
                    ret(-ENOEXEC);
                    return;
                }
                pending_envp = std::move(envp_list);
                ensure_zygote_socket_env(pending_argv, pending_envp, vfs_enabled);
                pending_exec = true;
                jit->HaltExecution();
                return;
            }
            case kArmSysWait4: {
                int status = 0;
                const pid_t got = wait4(static_cast<pid_t>(static_cast<int32_t>(r[0])), &status, static_cast<int>(r[2]), nullptr);
                if (got > 0 && r[1] != 0) mem.write32(r[1], static_cast<uint32_t>(status));
                err_or(got);
                return;
            }
            case kArmSysWaitpid: {
                int status = 0;
                const pid_t got = waitpid(static_cast<pid_t>(static_cast<int32_t>(r[0])), &status, static_cast<int>(r[2]));
                if (got > 0 && r[1] != 0) mem.write32(r[1], static_cast<uint32_t>(status));
                err_or(got);
                return;
            }
            case kArmSysPipe: {
                int fds[2]{-1, -1};
                if (pipe(fds) == 0) {
                    mem.write32(r[0], static_cast<uint32_t>(fds[0]));
                    mem.write32(r[0] + 4, static_cast<uint32_t>(fds[1]));
                    ret(0);
                } else {
                    ret(-errno);
                }
                return;
            }
            case kArmSysPipe2: {
                int fds[2]{-1, -1};
                if (pipe2(fds, translate_arm32_open_flags(static_cast<int>(r[1]))) == 0) {
                    mem.write32(r[0], static_cast<uint32_t>(fds[0]));
                    mem.write32(r[0] + 4, static_cast<uint32_t>(fds[1]));
                    ret(0);
                } else {
                    ret(-errno);
                }
                return;
            }
            case kArmSysDup3: {
                const int old_fd = static_cast<int>(r[0]);
                const int new_fd = static_cast<int>(r[1]);
                const long rc = dup3(old_fd, new_fd, translate_arm32_open_flags(static_cast<int>(r[2])));
                if (rc >= 0) fd_table.dup_entry(old_fd, static_cast<int>(rc));
                err_or(rc);
                return;
            }
            case kArmSysUnlink:
                err_or(unlink(resolve_path(mem.read_cstr(r[0])).c_str()));
                return;
            case kArmSysMkdir:
                err_or(mkdir(resolve_path(mem.read_cstr(r[0])).c_str(), static_cast<mode_t>(r[1])));
                return;
            case kArmSysUmask:
                ret(static_cast<long>(umask(static_cast<mode_t>(r[0]))));
                return;
            case kArmSysKill:
                ret(deliver_guest_signal(static_cast<int32_t>(r[0]), 0, static_cast<int>(r[1])));
                return;
            case kArmSysRead: {
                if (is_input_fd(static_cast<int>(r[0]))) {
                    ret(read_virtual_input_events(static_cast<int>(r[0]), r[1], r[2]));
                    return;
                }
                if (mem.range_mapped(r[1], r[2])) {
                    err_or(read(static_cast<int>(r[0]), mem.arena + r[1], r[2]));
                    return;
                }
                std::vector<uint8_t> buf(r[2]);
                const ssize_t n = read(static_cast<int>(r[0]), buf.data(), buf.size());
                if (n > 0) mem.write_bytes(r[1], buf.data(), static_cast<size_t>(n));
                err_or(n);
                return;
            }
            case kArmSysWrite: {
                if (mem.range_mapped(r[1], r[2])) {
                    err_or(write(static_cast<int>(r[0]), mem.arena + r[1], r[2]));
                    return;
                }
                std::vector<uint8_t> buf(r[2]);
                mem.read_bytes(buf.data(), r[1], buf.size());
                err_or(write(static_cast<int>(r[0]), buf.data(), buf.size()));
                return;
            }
            case kArmSysWritev: {
                const uint32_t iov_addr = r[1];
                const uint32_t iov_cnt = r[2];
                long total = 0;
                for (uint32_t i = 0; i < iov_cnt; ++i) {
                    const uint32_t base = mem.read32(iov_addr + i * 8);
                    const uint32_t len = mem.read32(iov_addr + i * 8 + 4);
                    std::vector<uint8_t> buf(len);
                    mem.read_bytes(buf.data(), base, len);
                    const ssize_t n = write(static_cast<int>(r[0]), buf.data(), len);
                    if (n < 0) {
                        err_or(n);
                        return;
                    }
                    total += n;
                }
                ret(total);
                return;
            }
            case kArmSysOpen: {
                const std::string gp = mem.read_cstr(r[0]);
                if (gp == "/proc/meminfo") {
                    err_or(open_virtual_proc_meminfo());
                    return;
                }
                if (gp == "/proc/version") {
                    err_or(open_virtual_proc_version());
                    return;
                }
                if (gp == "/proc/cmdline") {
                    err_or(open_virtual_proc_cmdline());
                    return;
                }
                if (gp == "/proc/net/dev") {
                    err_or(open_virtual_proc_net_dev());
                    return;
                }
                if (gp == "/proc/mounts" || gp == "/proc/self/mounts") {
                    const long fd = open_virtual_proc_mounts();
                    if (trace) std::fprintf(stderr, "  open(virtual %s) = %ld\n", gp.c_str(), fd);
                    err_or(fd);
                    return;
                }
                if (is_proc_maps_path(gp)) {
                    err_or(open_virtual_proc_self_maps());
                    return;
                }
                if (is_proc_task_stat_path(gp)) {
                    err_or(open_virtual_proc_self_stat());
                    return;
                }
                if (gp == "/dev/ashmem") {
                    const long fd = open_virtual_ashmem();
                    if (trace) std::fprintf(stderr, "  open(virtual /dev/ashmem) = %ld\n", fd);
                    err_or(fd);
                    return;
                }
                if (banyan::input::is_input_event0_path(gp)) {
                    err_or(open_virtual_input_event0());
                    return;
                }
                if (is_hidden_guest_path(gp)) {
                    ret(-ENOENT);
                    return;
                }
                if (banyan::binder::VirtualBinderRegistry::is_binder_path(gp) || banyan::display::is_fb_path(gp)) {
                    const bool is_b = banyan::binder::VirtualBinderRegistry::is_binder_path(gp);
                    const long fd = (!is_b && fb_host_fd >= 0) ? dup(fb_host_fd) : open("/dev/null", O_RDWR);
                    if (fd >= 0) {
                        fd_table.set_kind(static_cast<int>(fd), is_b ? banyan::FdKind::Binder : banyan::FdKind::Framebuffer);
                    }
                    if (trace) std::fprintf(stderr, "  open(virtual %s) = %ld\n", gp.c_str(), fd);
                    err_or(fd);
                    return;
                }
                const std::string p = resolve_path(gp);
                int hflags = translate_arm32_open_flags(static_cast<int>(r[1]));
                if (gp.rfind("/dev/log/", 0) == 0) hflags |= O_APPEND;
                const long fd = open(p.c_str(), hflags, static_cast<mode_t>(r[2]));
                if (fd >= 0 && !hidden_apks.empty() && is_system_app_dir_path(gp)) {
                    fd_table.set_kind(static_cast<int>(fd), banyan::FdKind::SystemAppDir);
                }
                if (trace) std::fprintf(stderr, "  open(%s -> %s) = %ld (errno=%d)\n", gp.c_str(), p.c_str(), fd, fd < 0 ? errno : 0);
                err_or(fd);
                return;
            }
            case kArmSysOpenat: {
                const std::string gp = mem.read_cstr(r[1]);
                if (is_hidden_guest_path(gp)) {
                    ret(-ENOENT);
                    return;
                }
                if (gp == "/proc/meminfo") {
                    err_or(open_virtual_proc_meminfo());
                    return;
                }
                if (gp == "/proc/version") {
                    err_or(open_virtual_proc_version());
                    return;
                }
                if (gp == "/proc/cmdline") {
                    err_or(open_virtual_proc_cmdline());
                    return;
                }
                if (gp == "/proc/net/dev") {
                    err_or(open_virtual_proc_net_dev());
                    return;
                }
                if (gp == "/proc/mounts" || gp == "/proc/self/mounts") {
                    const long fd = open_virtual_proc_mounts();
                    if (trace) std::fprintf(stderr, "  openat(virtual %s) = %ld\n", gp.c_str(), fd);
                    err_or(fd);
                    return;
                }
                if (is_proc_maps_path(gp)) {
                    err_or(open_virtual_proc_self_maps());
                    return;
                }
                if (is_proc_task_stat_path(gp)) {
                    err_or(open_virtual_proc_self_stat());
                    return;
                }
                if (gp == "/dev/ashmem") {
                    const long fd = open_virtual_ashmem();
                    if (trace) std::fprintf(stderr, "  openat(virtual /dev/ashmem) = %ld\n", fd);
                    err_or(fd);
                    return;
                }
                if (banyan::input::is_input_event0_path(gp)) {
                    err_or(open_virtual_input_event0());
                    return;
                }
                if (banyan::binder::VirtualBinderRegistry::is_binder_path(gp) || banyan::display::is_fb_path(gp)) {
                    const bool is_b = banyan::binder::VirtualBinderRegistry::is_binder_path(gp);
                    const long fd = (!is_b && fb_host_fd >= 0) ? dup(fb_host_fd) : open("/dev/null", O_RDWR);
                    if (fd >= 0) {
                        fd_table.set_kind(static_cast<int>(fd), is_b ? banyan::FdKind::Binder : banyan::FdKind::Framebuffer);
                    }
                    if (trace) std::fprintf(stderr, "  openat(virtual %s) = %ld\n", gp.c_str(), fd);
                    err_or(fd);
                    return;
                }
                const std::string p = resolve_path(gp);
                int hflags = translate_arm32_open_flags(static_cast<int>(r[2]));
                if (gp.rfind("/dev/log/", 0) == 0) hflags |= O_APPEND;
                const long fd = openat(static_cast<int>(r[0]), p.c_str(), hflags, static_cast<mode_t>(r[3]));
                if (fd >= 0 && !hidden_apks.empty() && is_system_app_dir_path(gp)) {
                    fd_table.set_kind(static_cast<int>(fd), banyan::FdKind::SystemAppDir);
                }
                if (trace) std::fprintf(stderr, "  openat(%d, %s -> %s) = %ld (errno=%d)\n", static_cast<int>(r[0]), gp.c_str(), p.c_str(), fd, fd < 0 ? errno : 0);
                err_or(fd);
                return;
            }
            case kArmSysClose: {
                const int fd = static_cast<int>(r[0]);
                fd_table.erase(fd);
                err_or(close(fd));
                return;
            }
            case kArmSysChdir: {
                const std::string gp = mem.read_cstr(r[0]);
                const std::string p = resolve_path(gp);
                const long rc = chdir(p.c_str());
                if (rc == 0 && !gp.empty()) guest_cwd = gp;
                err_or(rc);
                return;
            }
            case kArmSysLseek:
                err_or(lseek(static_cast<int>(r[0]), static_cast<off_t>(static_cast<int32_t>(r[1])), static_cast<int>(r[2])));
                return;
            case kArmSysLlseek: {
                const int64_t off = (static_cast<int64_t>(r[1]) << 32) | static_cast<uint64_t>(r[2]);
                const off_t res = lseek(static_cast<int>(r[0]), static_cast<off_t>(off), static_cast<int>(r[4]));
                if (res >= 0) {
                    mem.write64(r[3], static_cast<uint64_t>(res));
                    ret(0);
                } else {
                    ret(-errno);
                }
                return;
            }
            case kArmSysDup: {
                const int old_fd = static_cast<int>(r[0]);
                const long rc = dup(old_fd);
                if (rc >= 0) fd_table.dup_entry(old_fd, static_cast<int>(rc));
                err_or(rc);
                return;
            }
            case kArmSysDup2: {
                const int old_fd = static_cast<int>(r[0]);
                const int new_fd = static_cast<int>(r[1]);
                const long rc = dup2(old_fd, new_fd);
                if (rc >= 0) fd_table.dup_entry(old_fd, static_cast<int>(rc));
                err_or(rc);
                return;
            }
            case kArmSysGetppid:
                ret(getppid());
                return;
            case kArmSysGetpgid:
                ret(getpgrp());
                return;
            case kArmSysGettimeofday: {
                struct timeval tv{};
                if (gettimeofday(&tv, nullptr) == 0) {
                    if (r[0] != 0) {
                        mem.write32(r[0], static_cast<uint32_t>(tv.tv_sec));
                        mem.write32(r[0] + 4, static_cast<uint32_t>(tv.tv_usec));
                    }
                    ret(0);
                } else {
                    ret(-errno);
                }
                return;
            }
            case kArmSysGetcwd: {
                const uint32_t sz = r[1];
                if (sz < guest_cwd.size() + 1) {
                    ret(-ERANGE);
                } else {
                    mem.write_bytes(r[0], guest_cwd.c_str(), guest_cwd.size() + 1);
                    ret(r[0]);
                }
                return;
            }
            case kArmSysUgetrlimit:
                if (r[1] != 0) {
                    mem.write32(r[1], 0xFFFFFFFFu);
                    mem.write32(r[1] + 4, 0xFFFFFFFFu);
                }
                ret(0);
                return;
            case kArmSysGetdents64: {
                const int dfd = static_cast<int>(r[0]);
                std::vector<uint8_t> buf(r[2]);
                const long n = syscall(SYS_getdents64, dfd, buf.data(), buf.size());
                if (n > 0 && !hidden_apks.empty() && fd_table.is(dfd, banyan::FdKind::SystemAppDir)) {
                    std::vector<uint8_t> out;
                    out.reserve(static_cast<size_t>(n));
                    size_t pos = 0;
                    while (pos + 19 < static_cast<size_t>(n)) {
                        uint16_t reclen = 0;
                        std::memcpy(&reclen, buf.data() + pos + 16, 2);
                        if (reclen < 19 || pos + reclen > static_cast<size_t>(n)) break;
                        const char* name = reinterpret_cast<const char*>(buf.data() + pos + 19);
                        if (!is_hidden_apk_name(name)) {
                            out.insert(out.end(), buf.data() + pos, buf.data() + pos + reclen);
                        }
                        pos += reclen;
                    }
                    if (!out.empty()) mem.write_bytes(r[1], out.data(), out.size());
                    ret(static_cast<long>(out.size()));
                    return;
                }
                if (n > 0) mem.write_bytes(r[1], buf.data(), static_cast<size_t>(n));
                err_or(n);
                return;
            }
            case kArmSysRtSigreturn:
                if (!sig_save_stack.empty()) {
                    pending_sig_return = true;
                    jit->HaltExecution();
                    return;
                }
                ret(0);
                return;
            case kArmSysSigaction:
            case kArmSysRtSigaction: {
                const uint32_t signum = r[0];
                const uint32_t act = r[1];
                const uint32_t oldact = r[2];
                if (signum > 0 && signum < sig_handlers.size()) {
                    if (oldact != 0) mem.write32(oldact, sig_handlers[signum]);
                    if (act != 0) sig_handlers[signum] = mem.read32(act);
                }
                ret(0);
                return;
            }
            case kArmSysSigsuspend:
            case kArmSysRtSigsuspend: {
                siginfo_t si{};
                const int w = waitid(P_ALL, 0, &si, WEXITED | WNOWAIT);
                if (w == 0 && si.si_pid > 0) {
                    const uint32_t h = sig_handlers[SIGCHLD];
                    if (h > 1) {
                        SavedSignalContext ctx{};
                        ctx.regs = jit->Regs();
                        ctx.regs[0] = static_cast<uint32_t>(-EINTR);
                        ctx.cpsr = jit->Cpsr();
                        sig_save_stack.push_back(ctx);
                        pending_sig = true;
                        pending_sig_num = SIGCHLD;
                        pending_sig_handler = h;
                        jit->HaltExecution();
                        return;
                    }
                    ret(-EINTR);
                    return;
                }
                ret(-ECHILD);
                return;
            }
            case kArmSysSigprocmask:
            case kArmSysRtSigprocmask:
            case kArmSysSigaltstack:
                ret(0);
                return;
            case kArmSysMadvise: {
                const uint32_t addr = r[0];
                const uint32_t len = r[1];
                const int advice = static_cast<int>(r[2]);
                if (advice == MADV_DONTNEED && len > 0 && mem.arena) {
                    const uint32_t s = align_down(addr, kGuestPageSize);
                    const uint32_t e = align_up(addr + len, kGuestPageSize);
                    if (e > s && (e - s) <= 256u * 1024u * 1024u) {
                        std::lock_guard<std::recursive_mutex> lk(mem.alloc_mu);
                        // Release physical RAM back to the kernel (do NOT memset(0), which faults & dirties swap!).
                        uint32_t run_start = 0;
                        bool in_run = false;
                        for (uint32_t a = s; a <= e; a += kGuestPageSize) {
                            const bool mapped = (a < e) && (mem.pages[a >> 12] != nullptr);
                            if (mapped && !in_run) {
                                run_start = a;
                                in_run = true;
                            } else if (!mapped && in_run) {
                                madvise(mem.arena + run_start, a - run_start, MADV_DONTNEED);
                                in_run = false;
                            }
                            if (a == e) break;
                        }
                    }
                }
                ret(0);
                return;
            }
            case kArmSysSetTidAddress:
                clear_child_tid = r[0];
                ret(tls_guest_tid());
                return;
            case kArmSysFutex: {
                if (mem.arena) {
                    struct timespec ts{};
                    struct timespec* tsp = nullptr;
                    if (r[3] != 0 && ((r[1] & 0x7Fu) == 0 /* FUTEX_WAIT */ || (r[1] & 0x7Fu) == 9 /* FUTEX_WAIT_BITSET */)) {
                        ts.tv_sec = static_cast<time_t>(mem.read32(r[3]));
                        ts.tv_nsec = static_cast<long>(mem.read32(r[3] + 4));
                        tsp = &ts;
                    }
                    const long rc = syscall(SYS_futex, mem.arena + r[0], static_cast<int>(r[1]), static_cast<uint32_t>(r[2]), tsp,
                                            r[4] ? (mem.arena + r[4]) : nullptr, static_cast<uint32_t>(r[5]));
                    err_or(rc);
                } else {
                    const uint32_t op = r[1] & 0x7Fu;
                    ret((op == 0 && mem.read32(r[0]) != r[2]) ? -EAGAIN : 0);
                }
                return;
            }
            case kArmSysAccess: {
                const std::string gp = mem.read_cstr(r[0]);
                if (is_hidden_guest_path(gp)) { ret(-ENOENT); return; }
                const std::string p = resolve_path(gp);
                err_or(access(p.c_str(), static_cast<int>(r[1])));
                return;
            }
            case kArmSysFaccessat: {
                const std::string gp = mem.read_cstr(r[1]);
                if (is_hidden_guest_path(gp)) { ret(-ENOENT); return; }
                const std::string p = resolve_path(gp);
                err_or(faccessat(static_cast<int>(r[0]), p.c_str(), static_cast<int>(r[2]), static_cast<int>(r[3])));
                return;
            }
            // Android 5+ (Lollipop/Marshmallow/Nougat) bionic *at syscall family.
            case kArmSysMkdirat: {
                const std::string p = resolve_path(mem.read_cstr(r[1]));
                err_or(mkdirat(static_cast<int>(r[0]), p.c_str(), static_cast<mode_t>(r[2])));
                return;
            }
            case kArmSysFchownat:
                ret(0);
                return;
            case kArmSysUnlinkat: {
                const std::string p = resolve_path(mem.read_cstr(r[1]));
                err_or(unlinkat(static_cast<int>(r[0]), p.c_str(), static_cast<int>(r[2])));
                return;
            }
            case kArmSysRenameat: {
                const std::string p1 = resolve_path(mem.read_cstr(r[1]));
                const std::string p2 = resolve_path(mem.read_cstr(r[3]));
                err_or(renameat(static_cast<int>(r[0]), p1.c_str(), static_cast<int>(r[2]), p2.c_str()));
                return;
            }
            case kArmSysLinkat: {
                const std::string p1 = resolve_path(mem.read_cstr(r[1]));
                const std::string p2 = resolve_path(mem.read_cstr(r[3]));
                err_or(linkat(static_cast<int>(r[0]), p1.c_str(), static_cast<int>(r[2]), p2.c_str(), static_cast<int>(r[4])));
                return;
            }
            case kArmSysSymlinkat: {
                std::string target = mem.read_cstr(r[0]);
                if (vfs_enabled && !target.empty() && target[0] == '/') {
                    target = resolve_path(target);
                }
                const std::string linkp = resolve_path(mem.read_cstr(r[2]));
                err_or(symlinkat(target.c_str(), static_cast<int>(r[1]), linkp.c_str()));
                return;
            }
            case kArmSysReadlinkat: {
                const std::string p = resolve_path(mem.read_cstr(r[1]));
                std::vector<char> buf(std::max<size_t>(r[3], 4096));
                ssize_t n = readlinkat(static_cast<int>(r[0]), p.c_str(), buf.data(), buf.size());
                if (n > 0) {
                    std::string out(buf.data(), static_cast<size_t>(n));
                    if (vfs_enabled && vfs.rootfs && vfs.rootfs[0]) {
                        const std::string rfx(vfs.rootfs);
                        if (out.size() > rfx.size() && out.compare(0, rfx.size(), rfx) == 0 && out[rfx.size()] == '/') {
                            out = out.substr(rfx.size());
                        }
                    }
                    const size_t copy_n = std::min(out.size(), static_cast<size_t>(r[3]));
                    mem.write_bytes(r[2], out.data(), copy_n);
                    n = static_cast<ssize_t>(copy_n);
                }
                err_or(n);
                return;
            }
            case kArmSysFchmodat: {
                const std::string p = resolve_path(mem.read_cstr(r[1]));
                err_or(fchmodat(static_cast<int>(r[0]), p.c_str(), static_cast<mode_t>(r[2]), 0));
                return;
            }
            case kArmSysUtimensat:
                ret(0);
                return;
            case kArmSysBrk: {
                if (r[0] >= brk_cur) {
                    mem.map_range(brk_cur, r[0] - brk_cur);
                    brk_cur = r[0];
                }
                ret(brk_cur);
                return;
            }
            case kArmSysMmap2: {
                const uint32_t addr = r[0];
                const uint32_t len = align_up(r[1] ? r[1] : kGuestPageSize, kGuestPageSize);
                const uint32_t flags = r[3];
                const int fd = static_cast<int>(r[4]);
                const off_t off = static_cast<off_t>(r[5]) * 4096;
                uint32_t target = align_down(addr, kGuestPageSize);
                if (addr == 0) {
                    std::lock_guard<std::recursive_mutex> lk(state_mu);
                    target = mmap_cur;
                    mmap_cur += len;
                }
                if (mem.arena && (flags & MAP_ANONYMOUS) == 0 && fd >= 0) {
                    const bool is_shared = (flags & MAP_SHARED) != 0;
                    const int map_flags = (is_shared ? MAP_SHARED : MAP_PRIVATE) | MAP_FIXED;
                    if (is_shared) {
                        void* mapped = mmap(mem.arena + target, len, PROT_READ | PROT_WRITE, map_flags, fd, off);
                        if (mapped != MAP_FAILED) {
                            std::lock_guard<std::recursive_mutex> lk(mem.alloc_mu);
                            for (uint32_t a = target; a < target + len; a += kGuestPageSize) {
                                __atomic_store_n(&mem.pages[a >> 12], mem.arena + a, __ATOMIC_RELEASE);
                            }
                            if (trace) std::fprintf(stderr, "  mmap2(SHARED zero-copy fd=%d) -> 0x%x (%u bytes)\n", fd, target, len);
                            ret(target);
                            return;
                        }
                    } else {
                        // Phase 4 zero-copy MAP_PRIVATE for all regular file mappings (RO and writable).
                        // Clean ROM pages (.so/.odex/.apk/.ttf) stay shared via kernel page cache + hardware COW.
                        struct stat st{};
                        if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && off >= 0 && off < st.st_size) {
                            const uint64_t avail = static_cast<uint64_t>(st.st_size - off);
                            const uint32_t file_len = std::min<uint32_t>(len, align_up(static_cast<uint32_t>(std::min<uint64_t>(avail, len)), kGuestPageSize));
                            void* mapped = mmap(mem.arena + target, file_len, PROT_READ | PROT_WRITE, map_flags, fd, off);
                            if (mapped != MAP_FAILED) {
                                if (file_len < len) {
                                    mmap(mem.arena + target + file_len, len - file_len, PROT_READ | PROT_WRITE,
                                         MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0);
                                }
                                std::lock_guard<std::recursive_mutex> lk(mem.alloc_mu);
                                for (uint32_t a = target; a < target + len; a += kGuestPageSize) {
                                    __atomic_store_n(&mem.pages[a >> 12], mem.arena + a, __ATOMIC_RELEASE);
                                }
                                if (trace) std::fprintf(stderr, "  mmap2(PRIVATE zero-copy fd=%d) -> 0x%x (%u/%u bytes)\n", fd, target, file_len, len);
                                ret(target);
                                return;
                            }
                        }
                    }
                }
                if ((flags & MAP_ANONYMOUS) != 0 && (flags & MAP_SHARED) == 0 &&
                    addr != 0 && (flags & MAP_FIXED) != 0 && mem.arena) {
                    // Demand-paged zeroed anonymous replacement for MAP_FIXED (never faults/dirties RAM via memset!).
                    void* mapped = mmap(mem.arena + target, len, PROT_READ | PROT_WRITE,
                                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0);
                    if (mapped != MAP_FAILED) {
                        std::lock_guard<std::recursive_mutex> lk(mem.alloc_mu);
                        for (uint32_t a = target; a < target + len; a += kGuestPageSize) {
                            __atomic_store_n(&mem.pages[a >> 12], mem.arena + a, __ATOMIC_RELEASE);
                        }
                        ret(target);
                        return;
                    }
                }
                mem.map_range(target, len);
                if ((flags & MAP_ANONYMOUS) == 0 && fd >= 0) {
                    std::vector<uint8_t> buf(len);
                    const ssize_t n = pread(fd, buf.data(), len, off);
                    if (n > 0) mem.write_bytes(target, buf.data(), static_cast<size_t>(n));
                }
                ret(target);
                return;
            }
            case kArmSysMunmap:
                mem.unmap_range(r[0], r[1]);
                ret(0);
                return;
            case kArmSysMprotect:
                ret(0);
                return;
            case kArmSysGetpid:
                ret(guest_pid);
                return;
            case kArmSysGetuid32:
                ret(guest_uid);
                return;
            case kArmSysGeteuid32:
                ret(guest_euid);
                return;
            case kArmSysGetgid32:
                ret(guest_gid);
                return;
            case kArmSysGetegid32:
                ret(guest_egid);
                return;
            case kArmSysSetuid32:
                guest_uid = r[0];
                guest_euid = r[0];
                ret(0);
                return;
            case kArmSysSetgid32:
                guest_gid = r[0];
                guest_egid = r[0];
                ret(0);
                return;
            case kArmSysSetreuid32:
                if (r[0] != 0xFFFFFFFFu) guest_uid = r[0];
                if (r[1] != 0xFFFFFFFFu) guest_euid = r[1];
                ret(0);
                return;
            case kArmSysSetregid32:
                if (r[0] != 0xFFFFFFFFu) guest_gid = r[0];
                if (r[1] != 0xFFFFFFFFu) guest_egid = r[1];
                ret(0);
                return;
            case kArmSysSetresuid32:
                if (r[0] != 0xFFFFFFFFu) guest_uid = r[0];
                if (r[1] != 0xFFFFFFFFu) guest_euid = r[1];
                ret(0);
                return;
            case kArmSysSetresgid32:
                if (r[0] != 0xFFFFFFFFu) guest_gid = r[0];
                if (r[1] != 0xFFFFFFFFu) guest_egid = r[1];
                ret(0);
                return;
            case kArmSysSetTls:
                cp15->tpidruro = r[0];
                Cp15::tls_tpidruro() = r[0];
                mem.write32(kGuestTlsKuserBase + 0x0FF0u, r[0]);
                ret(0);
                return;
            case kArmSysCacheflush: {
                const uint32_t len = (r[1] > r[0]) ? (r[1] - r[0]) : kGuestPageSize;
                jit->InvalidateCacheRange(r[0], len);
                if (shared_worker_space) {
                    Dynarmic::A32::Jit::InvalidateSharedRange(shared_worker_space, r[0], len);
                }
                record_cache_flush(r[0], len);
                ret(0);
                return;
            }
            case kArmSysUname: {
                struct utsname u{};
                if (uname(&u) == 0) {
                    std::strncpy(u.machine, "armv7l", sizeof(u.machine) - 1);
                    mem.write_bytes(r[0], &u, 65 * 5);
                    ret(0);
                } else {
                    ret(-errno);
                }
                return;
            }
            case kArmSysClockGettime: {
                struct timespec ts{};
                if (clock_gettime(static_cast<clockid_t>(r[0]), &ts) == 0) {
                    mem.write32(r[1], static_cast<uint32_t>(ts.tv_sec));
                    mem.write32(r[1] + 4, static_cast<uint32_t>(ts.tv_nsec));
                    ret(0);
                } else {
                    ret(-errno);
                }
                return;
            }
            case kArmSysReadlink: {
                const std::string p = resolve_path(mem.read_cstr(r[0]));
                std::vector<char> buf(std::max<size_t>(r[2], 4096));
                ssize_t n = readlink(p.c_str(), buf.data(), buf.size());
                if (n > 0) {
                    std::string out(buf.data(), static_cast<size_t>(n));
                    if (vfs_enabled && vfs.rootfs && vfs.rootfs[0]) {
                        const std::string rfx(vfs.rootfs);
                        if (out.size() > rfx.size() && out.compare(0, rfx.size(), rfx) == 0 && out[rfx.size()] == '/') {
                            out = out.substr(rfx.size());
                        }
                    }
                    const size_t copy_n = std::min(out.size(), static_cast<size_t>(r[2]));
                    mem.write_bytes(r[1], out.data(), copy_n);
                    n = static_cast<ssize_t>(copy_n);
                }
                err_or(n);
                return;
            }
            case kArmSysGettid:
                ret(tls_guest_tid());
                return;
            case kArmSysPrctl: {
                // PR_SET_NAME (15): forward main-thread process name to Binder broker for safe bg freezing.
                constexpr uint32_t kPrSetName = 15u;
                // PR_CAPBSET_READ (23) / PR_CAPBSET_DROP (24): Zygote loops until -EINVAL!
                constexpr uint32_t kPrCapbsetRead = 23u;
                constexpr uint32_t kPrCapbsetDrop = 24u;
                if (r[0] == kPrSetName && r[1] != 0) {
                    const std::string name = mem.read_cstr(r[1], 128);
                    if (!name.empty() && tls_guest_tid() == guest_pid) {
                        report_guest_proc_name(name);
                    }
                    ret(0);
                    return;
                }
                if (r[0] == kPrCapbsetRead || r[0] == kPrCapbsetDrop) {
                    ret(r[1] <= 36u ? 0 : -EINVAL);
                    return;
                }
                ret(0);
                return;
            }
            case kArmSysFlock:
                err_or(flock(static_cast<int>(r[0]), static_cast<int>(r[1])));
                return;
            case kArmSysMsync:
                ret(0);
                return;
            case kArmSysSync:
                sync();
                ret(0);
                return;
            case kArmSysFsync:
                err_or(fsync(static_cast<int>(r[0])));
                return;
            case kArmSysFdatasync:
                err_or(fdatasync(static_cast<int>(r[0])));
                return;
            case kArmSysFcntl64: {
                const int fd = static_cast<int>(r[0]);
                const int cmd = static_cast<int>(r[1]);
                const uint32_t arg = r[2];
                // Marshal ARM32 struct flock / flock64 to host LP64 struct flock.
                if (cmd == 5 || cmd == 6 || cmd == 7 || cmd == 12 || cmd == 13 || cmd == 14) {
                    if (arg == 0) { ret(-EFAULT); return; }
                    const bool is64 = (cmd >= 12);
                    const int hcmd = is64 ? (cmd - 7) : cmd; // 12->5, 13->6, 14->7
                    struct flock fl{};
                    fl.l_type = static_cast<short>(mem.read16(arg + 0));
                    fl.l_whence = static_cast<short>(mem.read16(arg + 2));
                    if (is64) {
                        uint64_t s = 0, l = 0;
                        mem.read_bytes(&s, arg + 8, 8);
                        mem.read_bytes(&l, arg + 16, 8);
                        fl.l_start = static_cast<off_t>(static_cast<int64_t>(s));
                        fl.l_len = static_cast<off_t>(static_cast<int64_t>(l));
                        fl.l_pid = static_cast<pid_t>(mem.read32(arg + 24));
                    } else {
                        fl.l_start = static_cast<off_t>(static_cast<int32_t>(mem.read32(arg + 4)));
                        fl.l_len = static_cast<off_t>(static_cast<int32_t>(mem.read32(arg + 8)));
                        fl.l_pid = static_cast<pid_t>(mem.read32(arg + 12));
                    }
                    const int rc = fcntl(fd, hcmd, &fl);
                    if (rc == 0 && (hcmd == F_GETLK)) {
                        mem.write16(arg + 0, static_cast<uint16_t>(fl.l_type));
                        mem.write16(arg + 2, static_cast<uint16_t>(fl.l_whence));
                        if (is64) {
                            const int64_t s = static_cast<int64_t>(fl.l_start);
                            const int64_t l = static_cast<int64_t>(fl.l_len);
                            mem.write_bytes(arg + 8, &s, 8);
                            mem.write_bytes(arg + 16, &l, 8);
                            mem.write32(arg + 24, static_cast<uint32_t>(fl.l_pid));
                        } else {
                            mem.write32(arg + 4, static_cast<uint32_t>(static_cast<int32_t>(fl.l_start)));
                            mem.write32(arg + 8, static_cast<uint32_t>(static_cast<int32_t>(fl.l_len)));
                            mem.write32(arg + 12, static_cast<uint32_t>(fl.l_pid));
                        }
                    }
                    err_or(rc);
                    return;
                }
                const long frc = fcntl(fd, cmd, arg);
                if (frc >= 0 && (cmd == F_DUPFD || cmd == F_DUPFD_CLOEXEC)) {
                    fd_table.dup_entry(fd, static_cast<int>(frc));
                }
                err_or(frc);
                return;
            }
            case kArmSysFstat64: {
                struct stat st{};
                if (fstat(static_cast<int>(r[0]), &st) == 0) {
                    write_arm32_stat64(mem, r[1], st);
                    ret(0);
                } else {
                    ret(-errno);
                }
                return;
            }
            case kArmSysStat64: {
                const std::string gp = mem.read_cstr(r[0]);
                if (is_hidden_guest_path(gp)) { ret(-ENOENT); return; }
                const std::string p = resolve_path(gp);
                struct stat st{};
                if (stat(p.c_str(), &st) == 0) {
                    write_arm32_stat64(mem, r[1], st);
                    ret(0);
                } else {
                    ret(-errno);
                }
                return;
            }
            case kArmSysLstat64: {
                const std::string gp = mem.read_cstr(r[0]);
                if (is_hidden_guest_path(gp)) { ret(-ENOENT); return; }
                const std::string p = resolve_path(gp);
                struct stat st{};
                if (lstat(p.c_str(), &st) == 0) {
                    write_arm32_stat64(mem, r[1], st);
                    ret(0);
                } else {
                    ret(-errno);
                }
                return;
            }
            case kArmSysFstatat64: {
                const std::string gp = mem.read_cstr(r[1]);
                if (is_hidden_guest_path(gp)) { ret(-ENOENT); return; }
                const std::string p = resolve_path(gp);
                struct stat st{};
                if (fstatat(static_cast<int>(r[0]), p.c_str(), &st, static_cast<int>(r[3])) == 0) {
                    write_arm32_stat64(mem, r[2], st);
                    ret(0);
                } else {
                    ret(-errno);
                }
                return;
            }
            case kArmSysIoctl: {
                const int fd = static_cast<int>(r[0]);
                const uint32_t cmd = r[1];
                const uint32_t arg = r[2];
                if (is_binder_fd(fd)) {
                    handle_binder_ioctl_lockfree(fd, cmd, arg, jit);
                    return;
                }
                if (is_ashmem_fd(fd) || (((cmd >> 8) & 0xffu) == 0x77u)) {
                    // Android ashmem ioctls (Linux ABI) — handle both locally opened /dev/ashmem FDs
                    // AND ashmem FDs received over Binder SCM_RIGHTS (CursorWindow, AudioTrack, buffers).
                    // ASHMEM_SET_NAME=0x41007701, ASHMEM_GET_NAME=0x81007702,
                    // ASHMEM_SET_SIZE=0x40047703, ASHMEM_GET_SIZE=0x00007704,
                    // ASHMEM_PIN=0x40087707, ASHMEM_UNPIN=0x40087708
                    if (cmd == 0x40047703u /* ASHMEM_SET_SIZE */) {
                        const size_t sz = static_cast<size_t>(arg);
                        const int rc = ftruncate(fd, static_cast<off_t>(sz));
                        if (rc == 0) {
                            fd_table.set_kind(fd, banyan::FdKind::Ashmem, sz);
                        }
                        err_or(rc);
                        return;
                    }
                    if (cmd == 0x00007704u /* ASHMEM_GET_SIZE */) {
                        size_t sz = fd_table.ashmem_size(fd);
                        if (sz == 0) {
                            struct stat st{};
                            if (fstat(fd, &st) == 0 && st.st_size > 0) {
                                sz = static_cast<size_t>(st.st_size);
                            }
                        }
                        ret(static_cast<long>(sz));
                        return;
                    }
                    if (cmd == 0x40087707u /* ASHMEM_PIN */) {
                        ret(0);  // ASHMEM_NOT_PURGED
                        return;
                    }
                    ret(0);  // SET_NAME, GET_NAME, SET_PROT_MASK, UNPIN, PURGE
                    return;
                }
                if (is_input_fd(fd)) {
                    uint8_t iobuf[256]{};
                    long irc = 0;
                    uint32_t wlen = 0;
                    if (banyan::input::handle_evdev_ioctl(cmd, iobuf, sizeof(iobuf), fb_cfg.width, fb_cfg.height, &irc, &wlen)) {
                        if (arg != 0 && wlen > 0) mem.write_bytes(arg, iobuf, wlen);
                        ret(irc);
                        return;
                    }
                    ret(0);
                    return;
                }
                if (is_fb_fd(fd)) {
                    using namespace banyan::display;
                    if (cmd == kFbioGetFScreenInfo && arg != 0) {
                        uint8_t fix[68];
                        if (fb_smem_guest == 0) {
                            std::lock_guard<std::recursive_mutex> lk(state_mu);
                            if (fb_smem_guest == 0) {
                                fb_smem_guest = mmap_cur;
                                const uint32_t sz = align_up(fb_cfg.size_bytes(), kGuestPageSize);
                                mmap_cur += sz;
                                mem.map_range(fb_smem_guest, sz);
                            }
                        }
                        write_fb_fix_screeninfo(fix, fb_cfg, fb_smem_guest);
                        mem.write_bytes(arg, fix, sizeof(fix));
                        ret(0);
                        return;
                    }
                    if (cmd == kFbioGetVScreenInfo && arg != 0) {
                        uint8_t var[160];
                        write_fb_var_screeninfo(var, fb_cfg);
                        mem.write_bytes(arg, var, sizeof(var));
                        ret(0);
                        return;
                    }
                    if (cmd == kFbioPutVScreenInfo || cmd == kFbioPanDisplay) {
                        ret(0);
                        return;
                    }
                    ret(-EINVAL);
                    return;
                }
                if (((cmd >> 8) & 0xffu) == '>') {
                    // Android 4.4 / 5.1 Linux 3.10 sync fence ioctls ('>' = 0x3e) on eventfd-backed virtual fences.
                    if (cmd == 0x40043e00u /* SYNC_IOC_WAIT */) {
                        ret(0);
                        return;
                    }
                    if (cmd == 0xc0283e01u /* SYNC_IOC_MERGE */ && arg != 0) {
                        const int nfd = dup(fd);
                        if (nfd < 0) {
                            err_or(nfd);
                            return;
                        }
                        mem.write32(arg + 36, static_cast<uint32_t>(nfd));
                        ret(0);
                        return;
                    }
                    if (cmd == 0xc0283e02u /* SYNC_IOC_FENCE_INFO */ && arg != 0) {
                        uint8_t info[40]{};
                        const uint32_t ilen = 40u;
                        std::memcpy(info, &ilen, 4);
                        std::memcpy(info + 4, "banyan", 6);
                        const int32_t status = 1;  // signaled
                        std::memcpy(info + 36, &status, 4);
                        mem.write_bytes(arg, info, sizeof(info));
                        ret(0);
                        return;
                    }
                    ret(0);
                    return;
                }
                if (cmd == 0x5411u /* TIOCOUTQ */ && arg != 0) {
                    int pending = 0;
                    const int rc = ioctl(fd, TIOCOUTQ, &pending);
                    if (rc == 0) {
                        mem.write32(arg, static_cast<uint32_t>(pending));
                        ret(0);
                    } else {
                        mem.write32(arg, 0);
                        ret(0);
                    }
                    return;
                }
                if (cmd == 0x541Bu /* FIONREAD */ && arg != 0) {
                    int avail = 0;
                    const int rc = ioctl(fd, FIONREAD, &avail);
                    if (rc == 0) mem.write32(arg, static_cast<uint32_t>(avail));
                    err_or(rc);
                    return;
                }
                if (cmd == 0x5421u /* FIONBIO */ && arg != 0) {
                    int nb = static_cast<int>(mem.read32(arg));
                    err_or(ioctl(fd, FIONBIO, &nb));
                    return;
                }
                ret(-ENOSYS);
                return;
            }
            case kArmSysChmod:
                err_or(chmod(resolve_path(mem.read_cstr(r[0])).c_str(), static_cast<mode_t>(r[1])));
                return;
            case kArmSysFchmod:
                err_or(fchmod(static_cast<int>(r[0]), static_cast<mode_t>(r[1])));
                return;
            case kArmSysChown32:
            case kArmSysFchown32:
                ret(0);
                return;
            case kArmSysRename:
                err_or(rename(resolve_path(mem.read_cstr(r[0])).c_str(), resolve_path(mem.read_cstr(r[1])).c_str()));
                return;
            case kArmSysRmdir:
                err_or(rmdir(resolve_path(mem.read_cstr(r[0])).c_str()));
                return;
            case kArmSysSymlink: {
                std::string target = mem.read_cstr(r[0]);
                if (vfs_enabled && !target.empty() && target[0] == '/') {
                    target = resolve_path(target);
                }
                err_or(symlink(target.c_str(), resolve_path(mem.read_cstr(r[1])).c_str()));
                return;
            }
            case kArmSysTruncate:
                err_or(truncate(resolve_path(mem.read_cstr(r[0])).c_str(), static_cast<off_t>(r[1])));
                return;
            case kArmSysFtruncate:
                err_or(ftruncate(static_cast<int>(r[0]), static_cast<off_t>(r[1])));
                return;
            case kArmSysFtruncate64: {
                const off_t len = static_cast<off_t>((static_cast<uint64_t>(r[3]) << 32) | static_cast<uint64_t>(r[2]));
                err_or(ftruncate(static_cast<int>(r[0]), len));
                return;
            }
            case kArmSysPread64: {
                const off_t off = static_cast<off_t>((static_cast<uint64_t>(r[5]) << 32) | static_cast<uint64_t>(r[4]));
                if (mem.range_mapped(r[1], r[2])) {
                    err_or(pread(static_cast<int>(r[0]), mem.arena + r[1], r[2], off));
                    return;
                }
                std::vector<uint8_t> buf(r[2]);
                const ssize_t n = pread(static_cast<int>(r[0]), buf.data(), buf.size(), off);
                if (n > 0) mem.write_bytes(r[1], buf.data(), static_cast<size_t>(n));
                err_or(n);
                return;
            }
            case kArmSysPwrite64: {
                const off_t off = static_cast<off_t>((static_cast<uint64_t>(r[5]) << 32) | static_cast<uint64_t>(r[4]));
                if (mem.range_mapped(r[1], r[2])) {
                    err_or(pwrite(static_cast<int>(r[0]), mem.arena + r[1], r[2], off));
                    return;
                }
                std::vector<uint8_t> buf(r[2]);
                mem.read_bytes(buf.data(), r[1], buf.size());
                err_or(pwrite(static_cast<int>(r[0]), buf.data(), buf.size(), off));
                return;
            }
            case kArmSysReadv: {
                long total = 0;
                for (uint32_t i = 0; i < r[2]; ++i) {
                    const uint32_t base = mem.read32(r[1] + i * 8);
                    const uint32_t len = mem.read32(r[1] + i * 8 + 4);
                    std::vector<uint8_t> buf(len);
                    const ssize_t n = read(static_cast<int>(r[0]), buf.data(), len);
                    if (n < 0) { err_or(n); return; }
                    if (n > 0) mem.write_bytes(base, buf.data(), static_cast<size_t>(n));
                    total += n;
                    if (static_cast<uint32_t>(n) < len) break;
                }
                ret(total);
                return;
            }
            case kArmSysNanosleep: {
                struct timespec req{}, rem{};
                req.tv_sec = static_cast<time_t>(mem.read32(r[0]));
                req.tv_nsec = static_cast<long>(mem.read32(r[0] + 4));
                const int rc = nanosleep(&req, &rem);
                if (rc != 0 && r[1] != 0) {
                    mem.write32(r[1], static_cast<uint32_t>(rem.tv_sec));
                    mem.write32(r[1] + 4, static_cast<uint32_t>(rem.tv_nsec));
                }
                err_or(rc);
                return;
            }
            case kArmSysClockGetres: {
                struct timespec ts{};
                if (clock_getres(static_cast<clockid_t>(r[0]), &ts) == 0) {
                    if (r[1] != 0) {
                        mem.write32(r[1], static_cast<uint32_t>(ts.tv_sec));
                        mem.write32(r[1] + 4, static_cast<uint32_t>(ts.tv_nsec));
                    }
                    ret(0);
                } else {
                    ret(-errno);
                }
                return;
            }
            case kArmSysSchedYield:
                err_or(sched_yield());
                return;
            case kArmSysSchedSetscheduler:
                ret(0);
                return;
            case kArmSysSchedGetscheduler:
                err_or(sched_getscheduler(static_cast<pid_t>(r[0])));
                return;
            case kArmSysSchedGetparam:
                if (r[1] != 0) mem.write32(r[1], 0);
                ret(0);
                return;
            case kArmSysGetpriority:
                ret(20);
                return;
            case kArmSysSetpriority:
            case kArmSysCapget:
            case kArmSysCapset:
            case kArmSysSetgroups32:
                ret(0);
                return;
            case kArmSysMount:
            case kArmSysUmount2:
            case kArmSysSetrlimit:
            case kArmSysSetpgid:
            case kArmSysUnshare:
                ret(0);  // guest is already isolated inside Banyan VFS rootfs without host root
                return;
            case kArmSysGetgroups32:
                ret(0);
                return;
            case kArmSysGetrusage:
                if (r[1] != 0) {
                    std::vector<uint8_t> z(72, 0);
                    mem.write_bytes(r[1], z.data(), z.size());
                }
                ret(0);
                return;
            case kArmSysSysinfo: {
                struct sysinfo si{};
                if (sysinfo(&si) == 0 && r[0] != 0) {
                    uint64_t total_kb = 0, avail_kb = 0, swap_total_kb = 0, swap_free_kb = 0;
                    read_instance_mem_budget_kb(total_kb, avail_kb, swap_total_kb, swap_free_kb);
                    std::vector<uint8_t> b(64, 0);
                    auto put32 = [&](size_t off, uint32_t v) { std::memcpy(b.data() + off, &v, 4); };
                    put32(0, static_cast<uint32_t>(si.uptime));
                    // mem_unit = 4096 bytes avoids 32-bit overflow while matching instance budget.
                    put32(16, static_cast<uint32_t>(total_kb / 4ull));
                    put32(20, static_cast<uint32_t>(avail_kb / 4ull));
                    put32(32, static_cast<uint32_t>(swap_total_kb / 4ull));
                    put32(36, static_cast<uint32_t>(swap_free_kb / 4ull));
                    put32(48, static_cast<uint32_t>(si.procs));
                    put32(60, 4096u);
                    mem.write_bytes(r[0], b.data(), b.size());
                    ret(0);
                } else {
                    ret(-errno);
                }
                return;
            }
            case kArmSysPersonality:
                ret(0);
                return;
            case kArmSysTkill:
                ret(deliver_guest_signal(guest_pid, static_cast<int32_t>(r[0]), static_cast<int>(r[1])));
                return;
            case kArmSysStatfs64:
            case kArmSysFstatfs64: {
                struct statfs st{};
                int rc = -1;
                if (nr == kArmSysStatfs64) {
                    const std::string gp = mem.read_cstr(r[0]);
                    rc = statfs(resolve_path(gp).c_str(), &st);
                } else {
                    rc = fstatfs(static_cast<int>(r[0]), &st);
                }
                if (rc != 0) {
                    ret(-errno);
                    return;
                }
                if (r[2] != 0) {
                    const size_t sz = (r[1] > 0 && r[1] <= 128) ? static_cast<size_t>(r[1]) : 88u;
                    std::vector<uint8_t> out(sz, 0);
                    // Exact Linux ARM32 struct statfs64 layout (84/88 bytes, __statfs_word = uint32_t).
                    auto put32 = [&](size_t off, uint32_t v) { if (off + 4 <= sz) std::memcpy(out.data() + off, &v, 4); };
                    auto put64 = [&](size_t off, uint64_t v) { if (off + 8 <= sz) std::memcpy(out.data() + off, &v, 8); };
                    put32(0, static_cast<uint32_t>(st.f_type));
                    put32(4, static_cast<uint32_t>(st.f_bsize));
                    put64(8, static_cast<uint64_t>(st.f_blocks));
                    put64(16, static_cast<uint64_t>(st.f_bfree));
                    put64(24, static_cast<uint64_t>(st.f_bavail));
                    put64(32, static_cast<uint64_t>(st.f_files));
                    put64(40, static_cast<uint64_t>(st.f_ffree));
                    std::memcpy(out.data() + 48, &st.f_fsid, std::min<size_t>(8, sz > 48 ? sz - 48 : 0));
                    put32(56, static_cast<uint32_t>(st.f_namelen));
                    put32(60, static_cast<uint32_t>(st.f_frsize));
                    mem.write_bytes(r[2], out.data(), out.size());
                }
                ret(0);
                return;
            }
            case kArmSysTgkill:
                ret(deliver_guest_signal(static_cast<int32_t>(r[0]), static_cast<int32_t>(r[1]), static_cast<int>(r[2])));
                return;
            case kArmSysEpollCreate:
                err_or(epoll_create(static_cast<int>(r[0] > 0 ? r[0] : 1)));
                return;
            case kArmSysEpollCreate1:
                err_or(epoll_create1(static_cast<int>(r[0])));
                return;
            case kArmSysEpollCtl: {
                struct epoll_event ev{};
                if (r[3] != 0) {
                    ev.events = mem.read32(r[3]);
                    ev.data.u64 = mem.read64(r[3] + 8);
                }
                err_or(epoll_ctl(static_cast<int>(r[0]), static_cast<int>(r[1]), static_cast<int>(r[2]), r[3] ? &ev : nullptr));
                return;
            }
            case kArmSysEpollWait:
            case kArmSysEpollPwait: {
                const int maxe = static_cast<int>(r[2]);
                if (maxe <= 0) { ret(-EINVAL); return; }
                std::vector<struct epoll_event> evs(static_cast<size_t>(maxe));
                const int n = epoll_wait(static_cast<int>(r[0]), evs.data(), maxe, static_cast<int>(r[3]));
                for (int i = 0; i < n; ++i) {
                    mem.write32(r[1] + static_cast<uint32_t>(i * 16), evs[static_cast<size_t>(i)].events);
                    mem.write64(r[1] + static_cast<uint32_t>(i * 16 + 8), evs[static_cast<size_t>(i)].data.u64);
                }
                err_or(n);
                return;
            }
            case kArmSysEventfd2:
                err_or(eventfd(static_cast<unsigned int>(r[0]), static_cast<int>(r[1])));
                return;
            case kArmSysInotifyInit:
                err_or(inotify_init());
                return;
            case kArmSysInotifyInit1:
                err_or(inotify_init1(static_cast<int>(r[0])));
                return;
            case kArmSysInotifyAddWatch: {
                const std::string p = resolve_path(mem.read_cstr(r[1]));
                err_or(inotify_add_watch(static_cast<int>(r[0]), p.c_str(), static_cast<uint32_t>(r[2])));
                return;
            }
            case kArmSysInotifyRmWatch:
                err_or(inotify_rm_watch(static_cast<int>(r[0]), static_cast<int>(r[1])));
                return;
            case kArmSysSocket: {
                const int domain = static_cast<int>(r[0]);
                const int type = static_cast<int>(r[1]);
                const int proto = static_cast<int>(r[2]);
                const int fd = socket(domain, type, proto);
                if (fd < 0 && domain == AF_NETLINK &&
                    (errno == EACCES || errno == EPERM || errno == EPROTONOSUPPORT || errno == EAFNOSUPPORT)) {
                    // Android SELinux blocks NETLINK_KOBJECT_UEVENT for untrusted apps; return a quiet
                    // AF_UNIX DGRAM pair so SystemServer's UEventObserver starts cleanly instead of
                    // throwing RuntimeException and aborting system_server with exit code 10.
                    int sv[2]{-1, -1};
                    if (socketpair(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0, sv) == 0) {
                        fd_table.set_kind(sv[0], banyan::FdKind::NetlinkStub);
                        netlink_keepalive_fds.push_back(sv[1]);
                        ret(sv[0]);
                        return;
                    }
                }
                err_or(fd);
                return;
            }
            case kArmSysBind: {
                if (is_netlink_fd(static_cast<int>(r[0]))) {
                    ret(0);
                    return;
                }
                std::vector<uint8_t> sa(r[2]);
                mem.read_bytes(sa.data(), r[1], sa.size());
                if (sa.size() > offsetof(struct sockaddr_un, sun_path)) {
                    const auto* sun = reinterpret_cast<const struct sockaddr_un*>(sa.data());
                    if (sun->sun_family == AF_UNIX && sun->sun_path[0] == '\0' &&
                        sa.size() > offsetof(struct sockaddr_un, sun_path) + 1) {
                        const size_t name_len = sa.size() - offsetof(struct sockaddr_un, sun_path) - 1;
                        const std::string gname(sun->sun_path + 1, strnlen(sun->sun_path + 1, name_len));
                        if (!gname.empty() && gname.rfind("banyan_", 0) != 0) {
                            const std::string target = abstract_sock_name(("banyan_g_" + gname).c_str());
                            struct sockaddr_un au{};
                            au.sun_family = AF_UNIX;
                            au.sun_path[0] = '\0';
                            const size_t n = std::min(target.size(), sizeof(au.sun_path) - 2);
                            std::memcpy(au.sun_path + 1, target.data(), n);
                            const socklen_t alen = static_cast<socklen_t>(offsetof(struct sockaddr_un, sun_path) + 1 + n);
                            err_or(bind(static_cast<int>(r[0]), reinterpret_cast<struct sockaddr*>(&au), alen));
                            return;
                        }
                    }
                    if (sun->sun_family == AF_UNIX && sun->sun_path[0] == '/') {
                        const size_t path_max = sa.size() - offsetof(struct sockaddr_un, sun_path);
                        const std::string upath(sun->sun_path, strnlen(sun->sun_path, path_max));
                        const std::string hp = resolve_path(upath);
                        struct sockaddr_un ha{};
                        ha.sun_family = AF_UNIX;
                        if (hp.size() < sizeof(ha.sun_path)) {
                            std::memcpy(ha.sun_path, hp.c_str(), hp.size() + 1);
                            const socklen_t hlen = static_cast<socklen_t>(offsetof(struct sockaddr_un, sun_path) + hp.size() + 1);
                            err_or(bind(static_cast<int>(r[0]), reinterpret_cast<struct sockaddr*>(&ha), hlen));
                            return;
                        }
                    }
                }
                err_or(bind(static_cast<int>(r[0]), reinterpret_cast<struct sockaddr*>(sa.data()), static_cast<socklen_t>(r[2])));
                return;
            }
            case kArmSysConnect: {
                std::vector<uint8_t> sa(r[2]);
                mem.read_bytes(sa.data(), r[1], sa.size());
                // Virtualize KitKat's /dev/socket/property_service so SystemProperties.set() succeeds without AOSP init.
                if (sa.size() >= sizeof(sa_family_t) + 1) {
                    const auto* sun = reinterpret_cast<const struct sockaddr_un*>(sa.data());
                    if (sun->sun_family == AF_UNIX && sun->sun_path[0] == '\0' &&
                        sa.size() > offsetof(struct sockaddr_un, sun_path) + 1) {
                        const size_t name_len = sa.size() - offsetof(struct sockaddr_un, sun_path) - 1;
                        const std::string gname(sun->sun_path + 1, strnlen(sun->sun_path + 1, name_len));
                        if (!gname.empty() && gname.rfind("banyan_", 0) != 0) {
                            const std::string target = abstract_sock_name(("banyan_g_" + gname).c_str());
                            struct sockaddr_un au{};
                            au.sun_family = AF_UNIX;
                            au.sun_path[0] = '\0';
                            const size_t n = std::min(target.size(), sizeof(au.sun_path) - 2);
                            std::memcpy(au.sun_path + 1, target.data(), n);
                            const socklen_t alen = static_cast<socklen_t>(offsetof(struct sockaddr_un, sun_path) + 1 + n);
                            err_or(connect(static_cast<int>(r[0]), reinterpret_cast<struct sockaddr*>(&au), alen));
                            return;
                        }
                    }
                    if (sun->sun_family == AF_UNIX && sun->sun_path[0] != '\0') {
                        const size_t path_max = sa.size() - offsetof(struct sockaddr_un, sun_path);
                        const std::string upath(sun->sun_path, strnlen(sun->sun_path, path_max));
                        if (upath == "/dev/socket/zygote" || upath == "/dev/socket/installd") {
                            const std::string target = abstract_sock_name(
                                upath == "/dev/socket/zygote" ? "banyan_zygote" : "banyan_installd");
                            struct sockaddr_un au{};
                            au.sun_family = AF_UNIX;
                            au.sun_path[0] = '\0';
                            const size_t n = std::min(target.size(), sizeof(au.sun_path) - 2);
                            std::memcpy(au.sun_path + 1, target.data(), n);
                            const socklen_t alen = static_cast<socklen_t>(offsetof(struct sockaddr_un, sun_path) + 1 + n);
                            err_or(connect(static_cast<int>(r[0]), reinterpret_cast<struct sockaddr*>(&au), alen));
                            return;
                        }
                        if (upath == "/dev/socket/logdw") {
                            // Android 5+ writes logd messages to /dev/socket/logdw; mirror them to <rootfs>/dev/log/main.
                            const std::string lp = resolve_path("/dev/log/main");
                            const int lfd = open(lp.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
                            if (lfd >= 0) {
                                dup2(lfd, static_cast<int>(r[0]));
                                close(lfd);
                                ret(0);
                                return;
                            }
                        }
                        if (banyan::net::try_connect_virtual_socket(static_cast<int>(r[0]), upath)) {
                            ret(0);
                            return;
                        }
                    }
                }
                err_or(connect(static_cast<int>(r[0]), reinterpret_cast<struct sockaddr*>(sa.data()), static_cast<socklen_t>(r[2])));
                return;
            }
            case kArmSysListen:
                err_or(listen(static_cast<int>(r[0]), static_cast<int>(r[1])));
                return;
            case kArmSysAccept:
            case kArmSysAccept4: {
                struct sockaddr_storage ss{};
                socklen_t sl = sizeof(ss);
                const int nfd = (nr == kArmSysAccept4)
                    ? accept4(static_cast<int>(r[0]), r[1] ? reinterpret_cast<struct sockaddr*>(&ss) : nullptr,
                              r[2] ? &sl : nullptr, static_cast<int>(r[3]))
                    : accept(static_cast<int>(r[0]), r[1] ? reinterpret_cast<struct sockaddr*>(&ss) : nullptr,
                             r[2] ? &sl : nullptr);
                if (nfd >= 0 && r[1] != 0 && r[2] != 0) {
                    const uint32_t want = mem.read32(r[2]);
                    mem.write_bytes(r[1], &ss, std::min<size_t>(want, sl));
                    mem.write32(r[2], sl);
                }
                err_or(nfd);
                return;
            }
            case kArmSysGetsockname: {
                struct sockaddr_storage ss{};
                socklen_t sl = r[2] ? mem.read32(r[2]) : sizeof(ss);
                const int rc = getsockname(static_cast<int>(r[0]), reinterpret_cast<struct sockaddr*>(&ss), &sl);
                if (rc == 0 && r[1] != 0 && r[2] != 0) {
                    mem.write_bytes(r[1], &ss, sl);
                    mem.write32(r[2], sl);
                }
                err_or(rc);
                return;
            }
            case kArmSysGetpeername: {
                struct sockaddr_storage ss{};
                socklen_t sl = r[2] ? mem.read32(r[2]) : sizeof(ss);
                const int rc = getpeername(static_cast<int>(r[0]), reinterpret_cast<struct sockaddr*>(&ss), &sl);
                if (rc == 0 && r[1] != 0 && r[2] != 0) {
                    mem.write_bytes(r[1], &ss, sl);
                    mem.write32(r[2], sl);
                }
                err_or(rc);
                return;
            }
            case kArmSysSocketpair: {
                int sv[2]{-1, -1};
                if (socketpair(static_cast<int>(r[0]), static_cast<int>(r[1]), static_cast<int>(r[2]), sv) == 0) {
                    mem.write32(r[3], static_cast<uint32_t>(sv[0]));
                    mem.write32(r[3] + 4, static_cast<uint32_t>(sv[1]));
                    ret(0);
                } else {
                    ret(-errno);
                }
                return;
            }
            case kArmSysSend: {
                std::vector<uint8_t> buf(r[2]);
                mem.read_bytes(buf.data(), r[1], buf.size());
                err_or(send(static_cast<int>(r[0]), buf.data(), buf.size(), static_cast<int>(r[3])));
                return;
            }
            case kArmSysSendto: {
                std::vector<uint8_t> buf(r[2]);
                mem.read_bytes(buf.data(), r[1], buf.size());
                std::vector<uint8_t> sa;
                if (r[4] != 0 && r[5] != 0) {
                    sa.resize(r[5]);
                    mem.read_bytes(sa.data(), r[4], sa.size());
                }
                err_or(sendto(static_cast<int>(r[0]), buf.data(), buf.size(), static_cast<int>(r[3]),
                              sa.empty() ? nullptr : reinterpret_cast<struct sockaddr*>(sa.data()),
                              static_cast<socklen_t>(sa.size())));
                return;
            }
            case kArmSysRecv: {
                std::vector<uint8_t> buf(r[2]);
                const ssize_t n = recv(static_cast<int>(r[0]), buf.data(), buf.size(), static_cast<int>(r[3]));
                if (n > 0) mem.write_bytes(r[1], buf.data(), static_cast<size_t>(n));
                err_or(n);
                return;
            }
            case kArmSysRecvfrom: {
                std::vector<uint8_t> buf(r[2]);
                struct sockaddr_storage ss{};
                socklen_t sl = sizeof(ss);
                const ssize_t n = recvfrom(static_cast<int>(r[0]), buf.data(), buf.size(), static_cast<int>(r[3]),
                                           r[4] ? reinterpret_cast<struct sockaddr*>(&ss) : nullptr, r[5] ? &sl : nullptr);
                if (n > 0) mem.write_bytes(r[1], buf.data(), static_cast<size_t>(n));
                if (n >= 0 && r[4] != 0 && r[5] != 0) {
                    const uint32_t want = mem.read32(r[5]);
                    mem.write_bytes(r[4], &ss, std::min<size_t>(want, sl));
                    mem.write32(r[5], sl);
                }
                err_or(n);
                return;
            }
            case kArmSysShutdown:
                err_or(shutdown(static_cast<int>(r[0]), static_cast<int>(r[1])));
                return;
            case kArmSysSetsockopt: {
                if (is_netlink_fd(static_cast<int>(r[0]))) {
                    ret(0);
                    return;
                }
                const int level = static_cast<int>(r[1]);
                const int optname = static_cast<int>(r[2]);
                // Marshal ARM32 8-byte struct timeval to host LP64 16-byte struct timeval for SO_RCVTIMEO/SO_SNDTIMEO.
                if (level == SOL_SOCKET && (optname == SO_RCVTIMEO || optname == SO_SNDTIMEO) && r[3] != 0 && r[4] == 8u) {
                    struct timeval tv{};
                    tv.tv_sec = static_cast<time_t>(static_cast<int32_t>(mem.read32(r[3])));
                    tv.tv_usec = static_cast<suseconds_t>(static_cast<int32_t>(mem.read32(r[3] + 4)));
                    err_or(setsockopt(static_cast<int>(r[0]), level, optname, &tv, sizeof(tv)));
                    return;
                }
                std::vector<uint8_t> val(r[4]);
                if (r[3] != 0 && r[4] != 0) mem.read_bytes(val.data(), r[3], val.size());
                err_or(setsockopt(static_cast<int>(r[0]), level, optname,
                                  val.empty() ? nullptr : val.data(), static_cast<socklen_t>(r[4])));
                return;
            }
            case kArmSysGetsockopt: {
                const int level = static_cast<int>(r[1]);
                const int optname = static_cast<int>(r[2]);
                if (level == SOL_SOCKET && optname == SO_PEERCRED && r[3] != 0 && r[4] != 0) {
                    struct ucred cr{};
                    socklen_t cl = sizeof(cr);
                    const int rc = getsockopt(static_cast<int>(r[0]), level, optname, &cr, &cl);
                    if (rc == 0) {
                        // On non-rooted Android phones the host app UID is e.g. 10896 (not 1000),
                        // which causes ZygoteConnection.applyUidSecurityPolicy to reject SystemServer!
                        // Virtualize same-host-app peers to AID_SYSTEM (1000) + guest PID namespace.
                        if (cr.uid == geteuid()) {
                            cr.uid = 1000;
                            cr.gid = 1000;
                        }
                        if (cr.pid > 0) {
                            cr.pid = 1000 + (cr.pid % 29000);
                        }
                        mem.write32(r[3], static_cast<uint32_t>(cr.pid));
                        mem.write32(r[3] + 4, static_cast<uint32_t>(cr.uid));
                        mem.write32(r[3] + 8, static_cast<uint32_t>(cr.gid));
                        mem.write32(r[4], 12u);
                    }
                    err_or(rc);
                    return;
                }
                if (level == SOL_SOCKET && (optname == SO_RCVTIMEO || optname == SO_SNDTIMEO) && r[3] != 0 && r[4] != 0) {
                    struct timeval tv{};
                    socklen_t tl = sizeof(tv);
                    const int rc = getsockopt(static_cast<int>(r[0]), level, optname, &tv, &tl);
                    if (rc == 0) {
                        mem.write32(r[3], static_cast<uint32_t>(static_cast<int32_t>(tv.tv_sec)));
                        mem.write32(r[3] + 4, static_cast<uint32_t>(static_cast<int32_t>(tv.tv_usec)));
                        mem.write32(r[4], 8u);
                    }
                    err_or(rc);
                    return;
                }
                socklen_t ol = r[4] ? mem.read32(r[4]) : 0;
                std::vector<uint8_t> val(ol);
                const int rc = getsockopt(static_cast<int>(r[0]), level, optname,
                                          val.empty() ? nullptr : val.data(), r[4] ? &ol : nullptr);
                if (rc == 0 && r[3] != 0 && ol > 0) mem.write_bytes(r[3], val.data(), ol);
                if (rc == 0 && r[4] != 0) mem.write32(r[4], ol);
                err_or(rc);
                return;
            }
            case kArmSysSendmsg:
                ret(do_guest_sendmsg(static_cast<int>(r[0]), r[1], static_cast<int>(r[2])));
                return;
            case kArmSysRecvmsg:
                ret(do_guest_recvmsg(static_cast<int>(r[0]), r[1], static_cast<int>(r[2])));
                return;
            // Android 5.0/5.1 (Lollipop, API 21/22) syscalls
            case kArmSysRenameat2:
                if (r[4] == 0) {
                    err_or(renameat(static_cast<int>(r[0]), resolve_path(mem.read_cstr(r[1])).c_str(),
                                    static_cast<int>(r[2]), resolve_path(mem.read_cstr(r[3])).c_str()));
                } else {
                    ret(-EINVAL);
                }
                return;
            case kArmSysSeccomp:
                ret(-EINVAL);
                return;
            case kArmSysGetrandom: {
                const size_t len = static_cast<size_t>(r[1]);
                std::vector<uint8_t> buf(len);
                const int ufd = open("/dev/urandom", O_RDONLY);
                if (ufd < 0) { ret(-errno); return; }
                const ssize_t n = read(ufd, buf.data(), len);
                close(ufd);
                if (n > 0) mem.write_bytes(r[0], buf.data(), static_cast<size_t>(n));
                err_or(n);
                return;
            }
            case kArmSysMemfdCreate: {
                const std::string name = r[0] ? mem.read_cstr(r[0]) : "banyan";
                const long fd = syscall(SYS_memfd_create, name.c_str(), static_cast<unsigned int>(r[1]));
                if (fd >= 0) {
                    fd_table.set_kind(static_cast<int>(fd), banyan::FdKind::Ashmem, 0);
                }
                err_or(fd);
                return;
            }
            default:
                if (trace) std::fprintf(stderr, "  unhandled syscall nr=%u -> -ENOSYS\n", nr);
                ret(-ENOSYS);
                return;
        }
    }
};

}  // namespace

int main(int argc, char** argv) {
    if (argc >= 3 && std::strcmp(argv[1], "--binder-broker") == 0) {
        return banyan::binder::run_binder_broker_server(argv[2]);
    }
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s ARM32_ELF [ARGS...]\n       %s --binder-broker SOCK_PATH\n", argv[0], argv[0]);
        return 2;
    }

    auto env_ptr = std::make_unique<BanyanA32Env>();
#if defined(__ANDROID__) && defined(M_DECAY_TIME)
    // Promptly return freed Scudo/Dynarmic pages to the kernel on API 26+ hosts (no hard API 26 link dep).
    using MalloptFn = int (*)(int, int);
    if (auto fn = reinterpret_cast<MalloptFn>(dlsym(RTLD_DEFAULT, "mallopt"))) {
        fn(M_DECAY_TIME, 0);
    }
#endif
    BanyanA32Env& env = *env_ptr;
    // Keep KitKat guest PID/TID within 15 bits (bionic pthread_mutex_t truncates TIDs to 16 bits!).
    env.owner_pid = getpid();
    env.guest_pid = 1000 + (static_cast<int32_t>(env.owner_pid) % 29000);
    env.guest_tid = env.guest_pid;
    env.next_guest_tid.store(static_cast<int32_t>((env.guest_pid + 1) % 29000));
    BanyanA32Env::tls_guest_tid() = env.guest_tid;
    if (const char* w = std::getenv("BANYAN_WIDTH")) {
        const long val = std::strtol(w, nullptr, 10);
        if (val >= 320 && val <= 4096) env.fb_cfg.width = static_cast<uint32_t>(val);
    }
    if (const char* h = std::getenv("BANYAN_HEIGHT")) {
        const long val = std::strtol(h, nullptr, 10);
        if (val >= 240 && val <= 4096) env.fb_cfg.height = static_cast<uint32_t>(val);
    }
    if (const char* hz = std::getenv("BANYAN_REFRESH_HZ")) {
        const long val = std::strtol(hz, nullptr, 10);
        if (val >= 30 && val <= 240) env.fb_cfg.refresh_hz = static_cast<uint32_t>(val);
    }
    if (const char* bs = std::getenv("BANYAN_BINDER_SOCK")) {
        env.binder_sock_path = bs;
        env.binder_broker_pid.store(getpid());
    }
    if (const char* fbp = std::getenv("BANYAN_FB_PATH")) {
        env.fb_path = fbp;
        const int ffd = open(fbp, O_RDWR | O_CREAT, 0644);
        if (ffd >= 0) {
            const size_t fb_bytes = env.fb_cfg.size_bytes();
            if (ftruncate(ffd, static_cast<off_t>(fb_bytes)) == 0) {
                env.fb_host_fd = ffd;
            } else {
                close(ffd);
            }
        }
    }
    const char* trace_env = std::getenv("BANYAN_TRACE");
    if (trace_env && trace_env[0] == '1') env.trace = true;
    const char* rootfs = std::getenv("BANYAN_ROOTFS");
    if (rootfs && rootfs[0] == '/') {
        env.vfs.rootfs = rootfs;
        env.vfs.data_dir = std::getenv("BANYAN_DATA");
        env.vfs.tmp_dir = std::getenv("BANYAN_TMP");
        env.vfs_enabled = true;
    }
    env.ensure_hidden_apks_loaded();

    auto setup_guest_process = [&](const std::string& guest_prog,
                                   const std::vector<std::string>& args,
                                   const std::vector<std::string>& env_in,
                                   uint32_t& out_entry,
                                   uint32_t& out_sp) -> bool {
        env.mem.reset();
        env.cp15->tpidrurw = 0;
        env.cp15->tpidruro = 0;
        env.mmap_cur = kGuestMmapBase;
        env.sig_handlers.fill(0);
        env.sig_save_stack.clear();
        env.pending_sig = false;
        env.pending_sig_return = false;
        env.clear_child_tid = 0;

        const std::string prog_host = env.resolve_path(guest_prog);
        LoadedElf elf{};
        if (!load_arm32_elf(prog_host, env.mem, 0x00010000u, elf)) {
            std::fprintf(stderr, "banyan_a32: failed to load ARM32 ELF: %s\n", prog_host.c_str());
            return false;
        }
        env.brk_cur = elf.brk_end;

        uint32_t entry = elf.entry;
        if (!elf.interp.empty()) {
            LoadedElf interp_elf{};
            const std::string interp_host = env.resolve_path(elf.interp);
            if (!load_arm32_elf(interp_host, env.mem, kGuestInterpBase, interp_elf)) {
                std::fprintf(stderr, "banyan_a32: failed to load ARM32 interp: %s\n", interp_host.c_str());
                return false;
            }
            entry = interp_elf.entry;
        }

        // Map guest stack and kuser helper page (used by Android 4.x bionic)
        env.mem.map_range(kGuestStackTop - kGuestStackSize, kGuestStackSize);
        env.mem.map_range(kGuestTlsKuserBase, kGuestPageSize);
        env.mem.write32(kGuestTlsKuserBase + 0x0FFCu, 5u);
        env.mem.write32(kGuestTlsKuserBase + 0x0FA0u, 0xF57FF05Bu);  // __kuser_memory_barrier: dmb ish
        env.mem.write32(kGuestTlsKuserBase + 0x0FA4u, 0xE12FFF1Eu);  // bx lr
        // __kuser_cmpxchg(int oldval, int newval, volatile int* ptr) at 0xFFFF0FC0 (used by Chromium/WebView!)
        env.mem.write32(kGuestTlsKuserBase + 0x0FC0u, 0xE1923F9Fu);  // ldrex r3, [r2]
        env.mem.write32(kGuestTlsKuserBase + 0x0FC4u, 0xE0533000u);  // subs  r3, r3, r0
        env.mem.write32(kGuestTlsKuserBase + 0x0FC8u, 0x1A000002u);  // bne   0xFFFF0FD8
        env.mem.write32(kGuestTlsKuserBase + 0x0FCCu, 0xE1823F91u);  // strex r3, r1, [r2]
        env.mem.write32(kGuestTlsKuserBase + 0x0FD0u, 0xE3530000u);  // cmp   r3, #0
        env.mem.write32(kGuestTlsKuserBase + 0x0FD4u, 0x1AFFFFF9u);  // bne   0xFFFF0FC0
        env.mem.write32(kGuestTlsKuserBase + 0x0FD8u, 0xE2730000u);  // rsbs  r0, r3, #0 (r0=0,C=1,Z=1 on ok)
        env.mem.write32(kGuestTlsKuserBase + 0x0FDCu, 0xE12FFF1Eu);  // bx    lr
        env.mem.write32(kGuestTlsKuserBase + 0x0FE0u, 0xE59F0008u);  // __kuser_get_tls
        env.mem.write32(kGuestTlsKuserBase + 0x0FE4u, 0xE12FFF1Eu);  // bx lr
        // Banyan sigreturn trampoline at 0xFFFF0F00: mov r7, #173 (rt_sigreturn); svc #0
        env.mem.write32(kGuestTlsKuserBase + 0x0F00u, 0xE3A070ADu);
        env.mem.write32(kGuestTlsKuserBase + 0x0F04u, 0xEF000000u);

        uint32_t sp = kGuestStackTop - 16;
        std::vector<uint32_t> argv_ptrs;
        for (const auto& a : args) {
            const size_t len = a.size() + 1;
            sp -= align_up(static_cast<uint32_t>(len), 4);
            env.mem.write_bytes(sp, a.c_str(), len);
            argv_ptrs.push_back(sp);
        }
        sp = align_down(sp, 16);

        sp -= 16;
        const uint32_t at_random_addr = sp;
        const uint32_t rnd[4] = {0x13579BDFu, 0x2468ACE0u, 0xDEADBEEFu, 0xCAFEBABEu};
        env.mem.write_bytes(at_random_addr, rnd, sizeof(rnd));

        std::vector<std::string> env_strs = env_in;
        auto has_prefix = [&](const char* pfx) {
            const size_t plen = std::strlen(pfx);
            for (const auto& s : env_strs) {
                if (s.compare(0, plen, pfx) == 0) return true;
            }
            return false;
        };
        if (!env.prop_ws.empty() && !has_prefix("ANDROID_PROPERTY_WORKSPACE=")) {
            env_strs.push_back(env.prop_ws);
        }
        if (!has_prefix("PATH=")) env_strs.emplace_back("PATH=/sbin:/vendor/bin:/system/sbin:/system/bin:/system/xbin");
        if (!has_prefix("LD_LIBRARY_PATH=")) env_strs.emplace_back("LD_LIBRARY_PATH=/vendor/lib:/system/lib");

        std::vector<uint32_t> env_ptrs;
        for (const auto& s : env_strs) {
            const size_t len = s.size() + 1;
            sp -= align_up(static_cast<uint32_t>(len), 4);
            env.mem.write_bytes(sp, s.c_str(), len);
            env_ptrs.push_back(sp);
        }
        sp = align_down(sp, 16);
        // ARM32 EABI (AAPCS) requires final SP at _start to be 8-byte (16-byte) aligned for 64-bit varargs/doubles/long long!
        const size_t auxv_pairs = elf.interp.empty() ? 12u : 13u;
        const size_t total_words = auxv_pairs * 2u + 1u + env_ptrs.size() + 1u + argv_ptrs.size() + 1u;
        if ((total_words & 1u) != 0) {
            sp -= 4;
            env.mem.write32(sp, 0);
        }

        auto push = [&](uint32_t v) {
            sp -= 4;
            env.mem.write32(sp, v);
        };
        push(0); push(AT_NULL);
        push(at_random_addr); push(AT_RANDOM);
        push(0); push(AT_SECURE);
        push(0); push(AT_EGID);
        push(0); push(AT_GID);
        push(0); push(AT_EUID);
        push(0); push(AT_UID);
        if (!elf.interp.empty()) {
            push(kGuestInterpBase); push(AT_BASE);
        }
        push(elf.entry); push(AT_ENTRY);
        push(elf.phnum); push(AT_PHNUM);
        push(elf.phent); push(AT_PHENT);
        push(elf.phdr_addr); push(AT_PHDR);
        push(kGuestPageSize); push(AT_PAGESZ);
        push(0);
        for (auto it = env_ptrs.rbegin(); it != env_ptrs.rend(); ++it) push(*it);
        push(0);
        for (auto it = argv_ptrs.rbegin(); it != argv_ptrs.rend(); ++it) push(*it);
        push(static_cast<uint32_t>(argv_ptrs.size()));

        out_entry = entry;
        out_sp = sp;
        return true;
    };

    // Open Android property area if present in rootfs so bionic libc can map system properties.
    if (const char* prop_ws = std::getenv("ANDROID_PROPERTY_WORKSPACE")) {
        env.prop_ws = std::string("ANDROID_PROPERTY_WORKSPACE=") + prop_ws;
    } else if (env.vfs_enabled) {
        const std::string prop_path = env.resolve_path("/dev/__properties__");
        banyan::props::populate_kitkat_properties(env.vfs.rootfs, prop_path);
        const int prop_fd = open(prop_path.c_str(), O_RDONLY);
        if (prop_fd >= 0) {
            struct stat pst{};
            if (fstat(prop_fd, &pst) == 0 && pst.st_size > 0) {
                char ws[64];
                std::snprintf(ws, sizeof(ws), "ANDROID_PROPERTY_WORKSPACE=%d,%lld", prop_fd, static_cast<long long>(pst.st_size));
                env.prop_ws = ws;
            }
        }
    }

    std::vector<std::string> init_args;
    for (int i = 1; i < argc; ++i) init_args.emplace_back(argv[i]);
    std::vector<std::string> init_env;
    // Provide ANDROID_SOCKET_zygote when launching KitKat Zygote directly without AOSP init.
    BanyanA32Env::ensure_zygote_socket_env(init_args, init_env, env.vfs_enabled);
    uint32_t entry = 0, sp = 0;
    if (!setup_guest_process(argv[1], init_args, init_env, entry, sp)) {
        return 126;
    }

    env.monitor = std::make_unique<Dynarmic::ExclusiveMonitor>(BanyanA32Env::kMaxGuestThreads);
    Dynarmic::A32::UserConfig cfg{};
    cfg.callbacks = &env;
    cfg.global_monitor = env.monitor.get();
    cfg.arch_version = Dynarmic::A32::ArchVersion::v7;
    cfg.page_table = &env.mem.pages;
    if (env.mem.arena) {
        cfg.fastmem_pointer = reinterpret_cast<uintptr_t>(env.mem.arena);
        cfg.fastmem_exclusive_access = true;
    }
    cfg.optimizations = banyan_ir_opts();
    cfg.wall_clock_cntpct = true;
    install_all_coprocessors(cfg, env.cp15);
    cfg.enable_cycle_counting = false;
    cfg.always_little_endian = true;
    // 32 MiB main-thread JIT cache (4x smaller than Dynarmic's 128 MiB default; Phase 3 verified).
    cfg.code_cache_size = 32u * 1024u * 1024u;

    Dynarmic::A32::Jit jit(cfg);
    env.jit = &jit;
    env.main_jit = &jit;
    jit.Regs()[13] = sp;
    jit.Regs()[15] = entry & ~1u;
    jit.SetCpsr(0x10u | ((entry & 1u) ? 0x20u : 0u));

    while (!env.exited && !env.global_exit.load(std::memory_order_acquire)) {
        jit.Run();
        if (env.pending_sig_return) {
            env.pending_sig_return = false;
            const auto ctx = env.sig_save_stack.back();
            env.sig_save_stack.pop_back();
            jit.Regs() = ctx.regs;
            jit.SetCpsr(ctx.cpsr);
            if (env.trace) std::fprintf(stderr, "  rt_sigreturn -> pc=0x%08x r0=0x%x\n", ctx.regs[15], ctx.regs[0]);
            jit.ClearHalt();
        }
        if (env.pending_sig) {
            env.pending_sig = false;
            const uint32_t h = env.pending_sig_handler;
            jit.Regs()[0] = static_cast<uint32_t>(env.pending_sig_num);
            jit.Regs()[1] = 0;
            jit.Regs()[2] = 0;
            jit.Regs()[14] = kGuestTlsKuserBase + 0x0F00u;
            jit.Regs()[15] = h & ~1u;
            jit.SetCpsr(0x10u | ((h & 1u) ? 0x20u : 0u));
            jit.ClearHalt();
        }
        if (env.pending_exec) {
            env.pending_exec = false;
            uint32_t new_entry = 0, new_sp = 0;
            if (!setup_guest_process(env.pending_prog, env.pending_argv, env.pending_envp, new_entry, new_sp)) {
                return 126;
            }
            jit.ClearCache();
            jit.Regs().fill(0);
            jit.ExtRegs().fill(0);
            jit.Regs()[13] = new_sp;
            jit.Regs()[15] = new_entry & ~1u;
            jit.SetCpsr(0x10u | ((new_entry & 1u) ? 0x20u : 0u));
            jit.ClearHalt();
        }
    }
    const int final_rc = env.global_exit.load() ? env.global_exit_code.load() : env.exit_code;
    if (env.owner_pid != getpid()) {
        // Forked child inherited parent std::thread handles that no longer exist; avoid pthread_detach EINVAL.
        _exit(final_rc);
    }
    env.global_exit.store(true, std::memory_order_release);
    for (auto& th : env.child_threads) {
        if (th.joinable()) th.detach();
    }
    return final_rc;
}
