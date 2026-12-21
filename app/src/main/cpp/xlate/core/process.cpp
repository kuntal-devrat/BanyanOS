#include "process.h"

#include <errno.h>
#include <linux/futex.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>

#include "elf_loader.h"

namespace vx {

namespace {

constexpr uint64_t kCloneVm = 0x100, kCloneFs = 0x200, kCloneFiles = 0x400, kCloneSighand = 0x800;
constexpr uint64_t kCloneThread = 0x10000, kCloneSysvsem = 0x40000, kCloneSettls = 0x80000;
constexpr uint64_t kCloneParentSettid = 0x100000, kCloneChildCleartid = 0x200000, kCloneDetached = 0x400000;
constexpr uint64_t kCloneChildSettid = 0x1000000;
constexpr uint64_t kCloneRequired = kCloneVm | kCloneSighand | kCloneThread;
constexpr uint64_t kCloneAllowed = kCloneRequired | kCloneFs | kCloneFiles | kCloneSysvsem | kCloneSettls |
                                   kCloneParentSettid | kCloneChildCleartid | kCloneDetached | kCloneChildSettid;

constexpr uint32_t kSaNodefer = 0x40000000u;
constexpr uint32_t kSaResethand = 0x80000000u;
constexpr uint64_t kHostThreadStack = 1ull << 20;
constexpr size_t kMaxStartStrings = 1u << 16;
constexpr size_t kMaxUnknownKinds = 256;

enum AuxType : uint64_t {
    AT_NULL_ = 0, AT_PHDR_ = 3, AT_PHENT_ = 4, AT_PHNUM_ = 5, AT_PAGESZ_ = 6, AT_BASE_ = 7, AT_FLAGS_ = 8,
    AT_ENTRY_ = 9, AT_UID_ = 11, AT_EUID_ = 12, AT_GID_ = 13, AT_EGID_ = 14, AT_PLATFORM_ = 15,
    AT_CLKTCK_ = 17, AT_SECURE_ = 23, AT_RANDOM_ = 25, AT_EXECFN_ = 31
};

bool setErr(std::string* err, const char* msg) {
    if (err) *err = msg;
    return false;
}

bool ignoredByDefault(int sig) { return sig == SIGCHLD || sig == SIGURG || sig == SIGWINCH || sig == SIGCONT; }

void wakeFutex(uint64_t addr) {
    ::syscall(SYS_futex, static_cast<uintptr_t>(addr), FUTEX_WAKE, INT32_MAX, nullptr, nullptr, 0);
    ::syscall(SYS_futex, static_cast<uintptr_t>(addr), FUTEX_WAKE | FUTEX_PRIVATE_FLAG, INT32_MAX, nullptr, nullptr, 0);
}

}  // namespace

Process::Process(const ProcessConfig& cfg) : mem(cfg.low32, cfg.strategy), cfg_(cfg) {
    for (auto& w : codeBits_) w.store(0);
    pid_ = static_cast<int32_t>(::getpid());
    nextTid_.store(pid_);
    thunks.init(mem);
    mem.setInvalidateHook([this](uint64_t addr, uint64_t len) { invalidateCode(addr, len); });
}

Process::~Process() {
    mem.setInvalidateHook(nullptr);
    requestExit(0);
    std::vector<pthread_t> joinable;
    {
        std::unique_lock<std::mutex> lk(threadsMu_);
        threadsCv_.wait(lk, [this] { return live_ == 0; });
        for (auto& t : threads_) {
            if (t->started && !t->isMain) joinable.push_back(t->host);
        }
    }
    for (pthread_t h : joinable) pthread_join(h, nullptr);
}

void Process::setBackend(std::unique_ptr<Cpu> cpu, std::unique_ptr<SyscallAbi> abi) {
    cpu_ = std::move(cpu);
    abi_ = std::move(abi);
    if (abi_) abi_->attach(&mem);
}

GuestThread* Process::newMainThread() {
    if (!cpu_ || !abi_) return nullptr;
    auto t = std::make_unique<GuestThread>();
    t->proc = this;
    t->isMain = true;
    t->tid = pid_;
    t->ctx = cpu_->createContext(*this);
    if (!t->ctx) return nullptr;
    t->ctx->proc = this;
    t->ctx->thread = t.get();
    GuestThread* raw = t.get();
    std::lock_guard<std::mutex> lk(threadsMu_);
    threads_.push_back(std::move(t));
    return raw;
}

bool Process::prepareStart(GuestThread& t, const ElfModule& exe, const std::vector<std::string>& argv,
                           const std::vector<std::string>& envp, std::string* err) {
    if (!cpu_ || !abi_ || !t.ctx) return setErr(err, "no CPU backend is attached to this process");
    if (!exe.interp.empty()) return setErr(err, "dynamic executables with an interpreter are not supported, link the program statically");
    if (exe.entry == 0) return setErr(err, "the executable has no entry point");
    if (argv.size() > kMaxStartStrings || envp.size() > kMaxStartStrings) return setErr(err, "too many arguments");
    const unsigned ws = abi_->wordSize();
    if (ws != 4 && ws != 8) return setErr(err, "unsupported guest word size");
    if (ws == 4 && !cfg_.low32) return setErr(err, "a 32 bit guest needs low 32 bit mappings");
    if (cfg_.stackSize < (64u << 10) || cfg_.stackSize > (1ull << 30)) return setErr(err, "bad stack size");

    uint64_t strBytes = exe.name.size() + 1;
    for (const auto& s : argv) strBytes += s.size() + 1;
    for (const auto& s : envp) strBytes += s.size() + 1;
    if (strBytes > cfg_.stackSize / 4) return setErr(err, "arguments and environment are too large");

    int64_t base = mem.map(0, cfg_.stackSize, PROT_READ | PROT_WRITE, false, "stack");
    if (base < 0) return setErr(err, "cannot map the guest stack");
    uint64_t top = static_cast<uint64_t>(base) + cfg_.stackSize;
    if (ws == 4 && top > (1ull << 32)) return setErr(err, "the guest stack is above 4 GiB");

    bool ok = true;
    auto pushBytes = [&](const void* d, size_t n) -> uint64_t {
        top -= n;
        if (!mem.write(top, d, n)) ok = false;
        return top;
    };
    auto pushString = [&](const std::string& s) { return pushBytes(s.c_str(), s.size() + 1); };

    uint64_t execfn = pushString(exe.name);
    std::vector<uint64_t> envAddr, argAddr;
    for (size_t i = envp.size(); i-- > 0;) envAddr.push_back(pushString(envp[i]));
    std::reverse(envAddr.begin(), envAddr.end());
    for (size_t i = argv.size(); i-- > 0;) argAddr.push_back(pushString(argv[i]));
    std::reverse(argAddr.begin(), argAddr.end());
    std::string platform = cpu_->platformString();
    uint64_t platAddr = platform.empty() ? 0 : pushString(platform);
    uint8_t rnd[16];
    if (::getrandom(rnd, sizeof rnd, 0) != static_cast<ssize_t>(sizeof rnd)) memset(rnd, 0x5a, sizeof rnd);
    uint64_t rndAddr = pushBytes(rnd, sizeof rnd);
    top = alignDown(top, 16);
    if (!ok) return setErr(err, "cannot write the guest stack");

    std::vector<std::pair<uint64_t, uint64_t>> aux;
    aux.emplace_back(AT_PHDR_, exe.phdr);
    aux.emplace_back(AT_PHENT_, exe.phentsize);
    aux.emplace_back(AT_PHNUM_, exe.phnum);
    aux.emplace_back(AT_PAGESZ_, kPage);
    aux.emplace_back(AT_BASE_, 0);
    aux.emplace_back(AT_FLAGS_, 0);
    aux.emplace_back(AT_ENTRY_, exe.entry);
    aux.emplace_back(AT_UID_, ::getuid());
    aux.emplace_back(AT_EUID_, ::geteuid());
    aux.emplace_back(AT_GID_, ::getgid());
    aux.emplace_back(AT_EGID_, ::getegid());
    if (platAddr) aux.emplace_back(AT_PLATFORM_, platAddr);
    aux.emplace_back(AT_CLKTCK_, 100);
    aux.emplace_back(AT_SECURE_, 0);
    aux.emplace_back(AT_RANDOM_, rndAddr);
    aux.emplace_back(AT_EXECFN_, execfn);
    cpu_->auxv(aux);
    aux.emplace_back(AT_NULL_, 0);

    uint64_t words = 1 + (argv.size() + 1) + (envp.size() + 1) + 2 * aux.size();
    uint64_t bytes = words * ws;
    if (bytes >= top - static_cast<uint64_t>(base)) return setErr(err, "the guest stack is too small");
    uint64_t sp = alignDown(top - bytes, 16);

    std::vector<uint8_t> img(bytes);
    size_t pos = 0;
    auto word = [&](uint64_t v) {
        if (ws == 4) st32(&img[pos], static_cast<uint32_t>(v));
        else st64(&img[pos], v);
        pos += ws;
    };
    word(argv.size());
    for (uint64_t a : argAddr) word(a);
    word(0);
    for (uint64_t a : envAddr) word(a);
    word(0);
    for (const auto& kv : aux) {
        word(kv.first);
        word(kv.second);
    }
    if (!mem.write(sp, img.data(), img.size())) return setErr(err, "cannot write the start frame");
    cpu_->setEntry(*t.ctx, exe.entry, sp);
    return true;
}

StopInfo Process::runThread(GuestThread& t, uint64_t stopAtPc, uint64_t maxInsns) {
    for (;;) {
        StopInfo si = cpu_->run(*t.ctx, stopAtPc, maxInsns);
        if (si.reason != StopReason::Fault && si.reason != StopReason::Illegal) return si;
        SignalInfo info;
        info.pid = pid_;
        if (si.reason == StopReason::Fault) {
            info.sig = SIGSEGV;
            info.code = 1;
            info.addr = si.addr;
        } else {
            info.sig = SIGILL;
            info.code = 1;
            info.addr = si.pc;
        }
        if (deliverSync(t, info)) continue;
        t.exitCode = 128 + info.sig;
        requestExit(t.exitCode);
        return si;
    }
}

int Process::runMain(GuestThread& t) {
    {
        std::lock_guard<std::mutex> lk(threadsMu_);
        live_++;
        t.started = true;
    }
    runThread(t, 0);
    finishThread(&t);
    {
        std::unique_lock<std::mutex> lk(threadsMu_);
        threadsCv_.wait(lk, [this] { return live_ == 0; });
    }
    return exiting() ? exitCode() : t.exitCode;
}

int64_t Process::syscall(GuestThread& t, uint64_t nr, const uint64_t in[6]) {
    sysCount_.fetch_add(1, std::memory_order_relaxed);
    uint64_t a[6];
    memcpy(a, in, sizeof a);
    int64_t r = 0;
    if (abi_->archSyscall(t, nr, a, &r)) return r;
    Sys id = abi_->lookup(nr);
    if (id == Sys::Invalid) {
        noteUnknown(nr);
        return -ENOSYS;
    }
    abi_->canonicalize(id, a);
    r = sysCore(t, id, a);
    if (r == kSysNotImplemented) {
        noteUnknown(nr);
        return -ENOSYS;
    }
    return r;
}

int64_t Process::cloneThread(GuestThread& parent, const CloneArgs& a) {
    if ((a.flags & kCloneRequired) != kCloneRequired) return -EINVAL;
    if (a.flags & ~kCloneAllowed) return -EINVAL;
    if (exiting()) return -EAGAIN;

    auto child = std::make_unique<GuestThread>();
    child->proc = this;
    child->tid = nextTid_.fetch_add(1) + 1;
    child->sigMask = parent.sigMask;
    child->ctx = cpu_->cloneContext(*parent.ctx);
    if (!child->ctx) return -ENOMEM;
    child->ctx->proc = this;
    child->ctx->thread = child.get();
    child->ctx->attn.store(0);
    child->ctx->stopReq = StopReason::None;
    cpu_->setThreadResult(*child->ctx, 0);
    if (a.stack) child->ctx->setSp(a.stack);
    if (a.flags & kCloneSettls) cpu_->setTls(*child->ctx, a.tls);

    uint32_t tid32 = static_cast<uint32_t>(child->tid);
    if ((a.flags & kCloneParentSettid) && !mem.write(a.ptid, &tid32, 4)) return -EFAULT;
    if ((a.flags & kCloneChildSettid) && !mem.write(a.ctid, &tid32, 4)) return -EFAULT;
    if (a.flags & kCloneChildCleartid) child->clearChildTid = a.ctid;

    GuestThread* raw = child.get();
    int32_t tid = child->tid;
    {
        std::lock_guard<std::mutex> lk(threadsMu_);
        threads_.push_back(std::move(child));
        live_++;
        raw->started = true;
    }
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, kHostThreadStack);
    int rc = pthread_create(&raw->host, &attr, &Process::threadTrampoline, raw);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        std::lock_guard<std::mutex> lk(threadsMu_);
        raw->started = false;
        raw->finished.store(true);
        live_--;
        threadsCv_.notify_all();
        return -EAGAIN;
    }
    return tid;
}

void* Process::threadTrampoline(void* arg) {
    GuestThread* t = static_cast<GuestThread*>(arg);
    t->proc->threadMain(t);
    return nullptr;
}

void Process::threadMain(GuestThread* t) {
    runThread(*t, 0);
    finishThread(t);
}

void Process::finishThread(GuestThread* t) {
    if (t->clearChildTid) {
        uint32_t zero = 0;
        if (mem.write(t->clearChildTid, &zero, 4)) wakeFutex(t->clearChildTid);
    }
    t->finished.store(true);
    std::lock_guard<std::mutex> lk(threadsMu_);
    live_--;
    threadsCv_.notify_all();
}

void Process::invokeThunk(GuestThread& t, const ThunkEntry& e) {
    ThunkCall call;
    call.proc = this;
    call.cpu = cpu_.get();
    call.ctx = t.ctx.get();
    call.sig = &e.sig;
    cpu_->thunkArgs(*t.ctx, e.sig, call.a);
    if (e.fn) e.fn(call);
    cpu_->thunkReturn(*t.ctx, e.sig, call.ret);
}

void Process::invalidateCode(uint64_t addr, uint64_t len) {
    if (len == 0) return;
    uint64_t first = addr >> 12;
    uint64_t last = (addr + len - 1) >> 12;
    bool hit = last - first >= 4096;
    for (uint64_t pg = first; !hit && pg <= last; ++pg) {
        uint64_t idx = pg & 4095;
        hit = (codeBits_[idx >> 6].load(std::memory_order_relaxed) >> (idx & 63)) & 1;
    }
    if (!hit) return;
    for (auto& w : codeBits_) w.store(0, std::memory_order_relaxed);
    epoch_.fetch_add(1, std::memory_order_release);
    std::lock_guard<std::mutex> lk(threadsMu_);
    for (auto& t : threads_) {
        if (t->ctx && !t->finished.load()) t->ctx->attn.fetch_or(kAttnFlush);
    }
}

void Process::noteDecoded(uint64_t addr) {
    uint64_t idx = (addr >> 12) & 4095;
    codeBits_[idx >> 6].fetch_or(1ull << (idx & 63), std::memory_order_relaxed);
}

void Process::requestExit(int status) {
    bool expected = false;
    if (exiting_.compare_exchange_strong(expected, true)) {
        exitCode_.store(status);
        {
            std::lock_guard<std::mutex> lk(threadsMu_);
            for (auto& t : threads_) {
                if (t->ctx && !t->finished.load()) t->ctx->attn.fetch_or(kAttnExit);
            }
        }
        if (onExitGroup) onExitGroup(status);
    }
}

bool Process::queueSignal(GuestThread& t, const SignalInfo& info) {
    if (info.sig < 1 || info.sig > 64) return false;
    GuestSigAction act;
    {
        std::lock_guard<std::mutex> lk(sigMu);
        act = sigActions[info.sig];
        if (act.handler == 1) return true;
        if (act.handler != 0) {
            t.pendingInfo[info.sig] = info;
            t.sigPending.fetch_or(1ull << (info.sig - 1));
            if (t.ctx) t.ctx->attn.fetch_or(kAttnSignal);
            return true;
        }
    }
    if (ignoredByDefault(info.sig)) return true;
    t.exitCode = 128 + info.sig;
    requestExit(128 + info.sig);
    return true;
}

bool Process::deliverSync(GuestThread& t, const SignalInfo& info) {
    GuestSigAction act;
    uint64_t oldMask;
    {
        std::lock_guard<std::mutex> lk(sigMu);
        act = sigActions[info.sig];
        oldMask = t.sigMask;
    }
    if (act.handler <= 1 || (oldMask >> (info.sig - 1)) & 1) return false;
    if (!cpu_->deliverSignal(*t.ctx, info, act.handler, act.flags, act.restorer)) return false;
    std::lock_guard<std::mutex> lk(sigMu);
    t.sigMask |= act.mask;
    if (!(act.flags & kSaNodefer)) t.sigMask |= 1ull << (info.sig - 1);
    if (act.flags & kSaResethand) sigActions[info.sig] = GuestSigAction();
    return true;
}

bool Process::deliverPending(GuestThread& t) {
    t.ctx->attn.fetch_and(~kAttnSignal);
    bool any = false;
    for (;;) {
        SignalInfo info;
        GuestSigAction act;
        {
            std::lock_guard<std::mutex> lk(sigMu);
            uint64_t ready = t.sigPending.load() & ~t.sigMask;
            if (!ready) break;
            int sig = __builtin_ctzll(ready) + 1;
            t.sigPending.fetch_and(~(1ull << (sig - 1)));
            info = t.pendingInfo[sig];
            act = sigActions[sig];
        }
        if (act.handler <= 1) continue;
        if (!cpu_->deliverSignal(*t.ctx, info, act.handler, act.flags, act.restorer)) continue;
        std::lock_guard<std::mutex> lk(sigMu);
        t.sigMask |= act.mask;
        if (!(act.flags & kSaNodefer)) t.sigMask |= 1ull << (info.sig - 1);
        if (act.flags & kSaResethand) sigActions[info.sig] = GuestSigAction();
        any = true;
        break;
    }
    if (t.sigPending.load() & ~t.sigMask) t.ctx->attn.fetch_or(kAttnSignal);
    return any;
}

std::vector<GuestThread*> Process::threads() {
    std::lock_guard<std::mutex> lk(threadsMu_);
    std::vector<GuestThread*> out;
    for (auto& t : threads_) out.push_back(t.get());
    return out;
}

GuestThread* Process::findThread(int32_t tid) {
    std::lock_guard<std::mutex> lk(threadsMu_);
    for (auto& t : threads_) {
        if (t->tid == tid && !t->finished.load()) return t.get();
    }
    return nullptr;
}

void Process::noteUnknown(uint64_t nr) {
    unknownSys_.fetch_add(1);
    std::lock_guard<std::mutex> lk(unknownMu_);
    for (auto& e : unknownSeen_) {
        if (e.first == nr) {
            e.second++;
            return;
        }
    }
    if (unknownSeen_.size() < kMaxUnknownKinds) unknownSeen_.emplace_back(nr, 1);
}

std::vector<std::pair<uint64_t, uint64_t>> Process::unknownSyscallList() {
    std::lock_guard<std::mutex> lk(unknownMu_);
    return unknownSeen_;
}

}  // namespace vx
