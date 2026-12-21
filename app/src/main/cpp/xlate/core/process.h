#pragma once
#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <string>
#include <vector>

#include "cpu.h"
#include "guest_mem.h"
#include "syscall.h"
#include "thunk.h"

namespace vx {

struct ElfModule;

struct ProcessConfig {
    bool low32 = true;
    LowStrategy strategy = LowStrategy::Auto;
    uint64_t stackSize = 8ull << 20;
};

struct GuestThread {
    Process* proc = nullptr;
    std::unique_ptr<CpuContext> ctx;
    int32_t tid = 0;
    bool isMain = false;
    std::atomic<bool> finished{false};
    uint64_t clearChildTid = 0;
    uint64_t sigMask = 0;
    std::atomic<uint64_t> sigPending{0};
    uint64_t altStackSp = 0;
    uint64_t altStackSize = 0;
    int altStackFlags = 2;
    SignalInfo pendingInfo[65];
    pthread_t host = 0;
    uint64_t startFlags = 0;
    uint64_t startPtid = 0;
    uint64_t startCtid = 0;
    bool started = false;
    int exitCode = 0;
};

class Process {
public:
    explicit Process(const ProcessConfig& cfg = ProcessConfig());
    ~Process();
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;

    GuestMem mem;
    ThunkRegistry thunks;

    void setBackend(std::unique_ptr<Cpu> cpu, std::unique_ptr<SyscallAbi> abi);
    Cpu& cpu() { return *cpu_; }
    SyscallAbi& abi() { return *abi_; }
    const ProcessConfig& config() const { return cfg_; }

    GuestThread* newMainThread();
    // Builds the initial stack (argv, envp, auxv) for exe and points the thread at its entry
    bool prepareStart(GuestThread& t, const ElfModule& exe, const std::vector<std::string>& argv,
                      const std::vector<std::string>& envp, std::string* err);
    // Runs the main thread to its end and returns the exit status (128 + signal when killed)
    int runMain(GuestThread& t);
    StopInfo runThread(GuestThread& t, uint64_t stopAtPc, uint64_t maxInsns = 0);

    int64_t syscall(GuestThread& t, uint64_t nr, const uint64_t in[6]);
    int64_t cloneThread(GuestThread& parent, const CloneArgs& a);
    void invokeThunk(GuestThread& t, const ThunkEntry& e);

    void invalidateCode(uint64_t addr, uint64_t len);
    void noteDecoded(uint64_t addr);
    uint64_t codeEpoch() const { return epoch_.load(std::memory_order_acquire); }

    bool exiting() const { return exiting_.load(std::memory_order_acquire); }
    int exitCode() const { return exitCode_.load(std::memory_order_acquire); }
    void requestExit(int status);
    std::function<void(int)> onExitGroup;

    GuestSigAction sigActions[65];
    std::mutex sigMu;
    bool queueSignal(GuestThread& t, const SignalInfo& info);
    bool deliverPending(GuestThread& t);
    int32_t pid() const { return pid_; }

    std::vector<GuestThread*> threads();
    GuestThread* findThread(int32_t tid);
    uint64_t unknownSyscalls() const { return unknownSys_.load(); }
    uint64_t syscallCount() const { return sysCount_.load(); }
    std::vector<std::pair<uint64_t, uint64_t>> unknownSyscallList();

private:
    void threadMain(GuestThread* t);
    static void* threadTrampoline(void* arg);
    void finishThread(GuestThread* t);
    bool deliverSync(GuestThread& t, const SignalInfo& info);
    void noteUnknown(uint64_t nr);

    ProcessConfig cfg_;
    std::unique_ptr<Cpu> cpu_;
    std::unique_ptr<SyscallAbi> abi_;
    std::atomic<uint64_t> epoch_{1};
    std::atomic<uint64_t> codeBits_[64];
    std::atomic<bool> exiting_{false};
    std::atomic<int> exitCode_{0};
    std::atomic<uint64_t> unknownSys_{0};
    std::atomic<uint64_t> sysCount_{0};
    std::atomic<int32_t> nextTid_{0};
    std::mutex threadsMu_;
    std::condition_variable threadsCv_;
    int live_ = 0;
    std::vector<std::unique_ptr<GuestThread>> threads_;
    std::mutex unknownMu_;
    std::vector<std::pair<uint64_t, uint64_t>> unknownSeen_;
    int32_t pid_ = 0;
};

int64_t sysCore(GuestThread& t, Sys id, uint64_t a[6]);

}  // namespace vx
