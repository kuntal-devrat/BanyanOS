#pragma once
#include <atomic>
#include <memory>
#include <utility>
#include <vector>

#include "thunk.h"
#include "vx_common.h"

namespace vx {

class Process;
struct GuestThread;

enum class StopReason { None, StopPc, StepLimit, ThreadExit, ProcessExit, Fault, Illegal };

struct StopInfo {
    StopReason reason = StopReason::None;
    uint64_t pc = 0;
    uint64_t addr = 0;
    int code = 0;
};

constexpr uint32_t kAttnFlush = 1;
constexpr uint32_t kAttnSignal = 2;
constexpr uint32_t kAttnExit = 4;
constexpr uint32_t kAttnStop = 8;

struct CpuContext {
    virtual ~CpuContext() = default;
    Process* proc = nullptr;
    GuestThread* thread = nullptr;
    std::atomic<uint32_t> attn{0};
    StopReason stopReq = StopReason::None;
    int stopCode = 0;
    uint64_t insnCount = 0;

    virtual int regCount() const = 0;
    virtual uint64_t reg(int i) const = 0;
    virtual void setReg(int i, uint64_t v) = 0;
    virtual uint64_t pc() const = 0;
    virtual void setPc(uint64_t v) = 0;
    virtual uint64_t sp() const = 0;
    virtual void setSp(uint64_t v) = 0;
};

struct SignalInfo {
    int sig = 0;
    int code = 0;
    uint64_t addr = 0;
    int32_t pid = 0;
    int32_t uid = 0;
};

class Cpu {
public:
    virtual ~Cpu() = default;
    virtual Isa isa() const = 0;
    virtual const char* regName(int i) const = 0;

    virtual std::unique_ptr<CpuContext> createContext(Process& proc) = 0;
    virtual std::unique_ptr<CpuContext> cloneContext(const CpuContext& src) = 0;

    // Runs until pc reaches stopAtPc (0 means never), the thread or process ends, or a fault or illegal instruction stops it
    virtual StopInfo run(CpuContext& ctx, uint64_t stopAtPc, uint64_t maxInsns = 0) = 0;

    // Host to guest call, the guest context is saved and restored around it
    virtual bool callFunction(CpuContext& ctx, uint64_t fn, const char* sig, const uint64_t* args, uint64_t* ret) = 0;

    virtual void setEntry(CpuContext& ctx, uint64_t entry, uint64_t sp) = 0;
    virtual void setThreadResult(CpuContext& ctx, uint64_t value) = 0;
    virtual void setTls(CpuContext& ctx, uint64_t tls) = 0;
    virtual uint64_t tls(const CpuContext& ctx) const = 0;

    // Thunk ABI: read the arguments of the guest call into out, and return to the guest caller
    virtual void thunkArgs(CpuContext& ctx, const ThunkSig& sig, uint64_t* out) = 0;
    virtual void thunkReturn(CpuContext& ctx, const ThunkSig& sig, uint64_t ret) = 0;

    virtual void auxv(std::vector<std::pair<uint64_t, uint64_t>>& out) const { (void)out; }
    virtual const char* platformString() const { return ""; }
    virtual bool deliverSignal(CpuContext& ctx, const SignalInfo& info, uint64_t handler, uint64_t flags, uint64_t restorer) {
        (void)ctx; (void)info; (void)handler; (void)flags; (void)restorer;
        return false;
    }
    virtual uint64_t unknownEncodings() const { return 0; }
    virtual std::string coverageReport() const { return std::string(); }
};

}  // namespace vx
