#pragma once
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

#include "guest_mem.h"

namespace vx {

class Cpu;
class Process;
struct CpuContext;

constexpr int kMaxThunkArgs = 12;

// Signature text is "<ret>:<args>" with v void, i int32, l int64, p pointer, z word, f float, d double
struct ThunkSig {
    char ret = 'v';
    char args[kMaxThunkArgs + 1] = {0};
    int nargs = 0;
    bool valid = false;
    static ThunkSig parse(const char* text);
};

struct ThunkCall {
    Process* proc = nullptr;
    Cpu* cpu = nullptr;
    CpuContext* ctx = nullptr;
    const ThunkSig* sig = nullptr;
    uint64_t a[kMaxThunkArgs] = {};
    uint64_t ret = 0;

    int32_t i32(int i) const { return static_cast<int32_t>(a[i]); }
    uint32_t u32(int i) const { return static_cast<uint32_t>(a[i]); }
    int64_t i64(int i) const { return static_cast<int64_t>(a[i]); }
    uint64_t word(int i) const { return a[i]; }
    void* ptr(int i) const { return reinterpret_cast<void*>(static_cast<uintptr_t>(a[i])); }
    float f32(int i) const;
    double f64(int i) const;
    void setI32(int32_t v) { ret = static_cast<uint32_t>(v); }
    void setI64(int64_t v) { ret = static_cast<uint64_t>(v); }
    void setWord(uint64_t v) { ret = v; }
    void setF32(float v);
    void setF64(double v);
};

using ThunkFn = std::function<void(ThunkCall&)>;

struct ThunkEntry {
    std::string name;
    ThunkSig sig;
    ThunkFn fn;
};

class ThunkRegistry {
public:
    static constexpr uint64_t kSlot = 8;
    static constexpr uint32_t kChunk = 1024;
    static constexpr uint32_t kMaxSlots = 32768;

    ThunkRegistry() = default;
    ThunkRegistry(const ThunkRegistry&) = delete;
    ThunkRegistry& operator=(const ThunkRegistry&) = delete;

    bool init(GuestMem& mem);
    bool ready() const { return base_ != 0; }
    uint64_t base() const { return base_; }
    uint64_t end() const { return base_ + static_cast<uint64_t>(kMaxSlots) * kSlot; }
    bool contains(uint64_t addr) const { return addr - base_ < static_cast<uint64_t>(kMaxSlots) * kSlot; }

    // Returns the guest address of the slot (4 byte aligned), or 0 when the registry is full or not ready
    uint64_t add(const std::string& name, const char* sig, ThunkFn fn);
    uint64_t find(const std::string& name) const;
    const ThunkEntry* at(uint64_t addr) const;
    uint64_t returnTrap() const { return base_; }
    uint32_t count() const { return count_.load(std::memory_order_acquire); }

private:
    uint64_t base_ = 0;
    std::atomic<uint32_t> count_{0};
    std::unique_ptr<ThunkEntry[]> chunks_[kMaxSlots / kChunk];
    mutable std::mutex mu_;
    std::unordered_map<std::string, uint32_t> byName_;
};

}  // namespace vx
