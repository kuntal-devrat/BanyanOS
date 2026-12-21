#pragma once
#include <cstdlib>
#include <memory>
#include <vector>

#include "vx_common.h"

namespace vx {

class DecodeCache {
public:
    static constexpr size_t kSlots = 1 << 14;
    static constexpr size_t kChunk = 1 << 20;
    static constexpr size_t kMaxBytes = 96u << 20;

    DecodeCache() : table_(kSlots) {}
    DecodeCache(const DecodeCache&) = delete;
    DecodeCache& operator=(const DecodeCache&) = delete;
    ~DecodeCache() { release(); }

    void* find(uint64_t key) const {
        const Slot& s = table_[hash(key)];
        return s.key == key ? s.block : nullptr;
    }

    void insert(uint64_t key, void* block) {
        Slot& s = table_[hash(key)];
        s.key = key;
        s.block = block;
        ++inserts_;
    }

    // Returns zeroed memory valid until the next flush, or nullptr when the cache must be flushed first
    void* alloc(size_t bytes) {
        bytes = (bytes + 15) & ~size_t(15);
        if (bytes > kChunk) return nullptr;
        if (chunks_.empty() || used_ + bytes > kChunk) {
            if (total_ + kChunk > kMaxBytes) return nullptr;
            void* p = std::calloc(1, kChunk);
            if (!p) return nullptr;
            chunks_.push_back(p);
            total_ += kChunk;
            used_ = 0;
        }
        void* r = static_cast<char*>(chunks_.back()) + used_;
        used_ += bytes;
        return r;
    }

    void flush() {
        for (auto& s : table_) s = Slot();
        for (size_t i = 1; i < chunks_.size(); ++i) std::free(chunks_[i]);
        if (!chunks_.empty()) {
            chunks_.resize(1);
            std::memset(chunks_[0], 0, kChunk);
        }
        total_ = chunks_.empty() ? 0 : kChunk;
        used_ = 0;
        ++flushes_;
    }

    uint64_t epoch = 0;
    uint64_t inserts() const { return inserts_; }
    uint64_t flushes() const { return flushes_; }

private:
    struct Slot {
        uint64_t key = ~0ull;
        void* block = nullptr;
    };
    static size_t hash(uint64_t k) { return static_cast<size_t>((k ^ (k >> 14) ^ (k >> 5)) & (kSlots - 1)); }
    void release() {
        for (void* c : chunks_) std::free(c);
        chunks_.clear();
    }

    std::vector<Slot> table_;
    std::vector<void*> chunks_;
    size_t used_ = 0;
    size_t total_ = 0;
    uint64_t inserts_ = 0;
    uint64_t flushes_ = 0;
};

}  // namespace vx
