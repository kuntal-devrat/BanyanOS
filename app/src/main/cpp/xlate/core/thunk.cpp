#include "thunk.h"

namespace vx {

ThunkSig ThunkSig::parse(const char* text) {
    ThunkSig s;
    if (!text || !text[0] || text[1] != ':') return s;
    auto okType = [](char c) { return c == 'i' || c == 'l' || c == 'p' || c == 'z' || c == 'f' || c == 'd'; };
    if (text[0] != 'v' && !okType(text[0])) return s;
    s.ret = text[0];
    int n = 0;
    for (const char* p = text + 2; *p; ++p) {
        if (!okType(*p) || n >= kMaxThunkArgs) return s;
        s.args[n++] = *p;
    }
    s.nargs = n;
    s.valid = true;
    return s;
}

float ThunkCall::f32(int i) const {
    uint32_t b = static_cast<uint32_t>(a[i]);
    float f;
    std::memcpy(&f, &b, 4);
    return f;
}

double ThunkCall::f64(int i) const {
    double d;
    std::memcpy(&d, &a[i], 8);
    return d;
}

void ThunkCall::setF32(float v) {
    uint32_t b;
    std::memcpy(&b, &v, 4);
    ret = b;
}

void ThunkCall::setF64(double v) { std::memcpy(&ret, &v, 8); }

bool ThunkRegistry::init(GuestMem& mem) {
    if (base_) return true;
    int64_t r = mem.reserve(static_cast<uint64_t>(kMaxSlots) * kSlot, "thunks");
    if (r < 0) return false;
    base_ = static_cast<uint64_t>(r);
    std::lock_guard<std::mutex> lk(mu_);
    chunks_[0].reset(new ThunkEntry[kChunk]);
    chunks_[0][0].name = "<return>";
    count_.store(1, std::memory_order_release);
    return true;
}

uint64_t ThunkRegistry::add(const std::string& name, const char* sig, ThunkFn fn) {
    if (!base_) return 0;
    std::lock_guard<std::mutex> lk(mu_);
    auto it = byName_.find(name);
    if (it != byName_.end()) return base_ + static_cast<uint64_t>(it->second) * kSlot;
    ThunkSig s = ThunkSig::parse(sig);
    if (!s.valid) return 0;
    uint32_t idx = count_.load(std::memory_order_relaxed);
    if (idx >= kMaxSlots) return 0;
    if (!chunks_[idx / kChunk]) chunks_[idx / kChunk].reset(new ThunkEntry[kChunk]);
    ThunkEntry& e = chunks_[idx / kChunk][idx % kChunk];
    e.name = name;
    e.sig = s;
    e.fn = std::move(fn);
    byName_[name] = idx;
    count_.store(idx + 1, std::memory_order_release);
    return base_ + static_cast<uint64_t>(idx) * kSlot;
}

uint64_t ThunkRegistry::find(const std::string& name) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = byName_.find(name);
    return it == byName_.end() ? 0 : base_ + static_cast<uint64_t>(it->second) * kSlot;
}

const ThunkEntry* ThunkRegistry::at(uint64_t addr) const {
    if (!contains(addr)) return nullptr;
    uint64_t idx = (addr - base_) / kSlot;
    if (idx >= count_.load(std::memory_order_acquire)) return nullptr;
    return &chunks_[idx / kChunk][idx % kChunk];
}

}  // namespace vx
