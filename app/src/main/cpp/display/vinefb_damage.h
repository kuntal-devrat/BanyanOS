#pragma once

// Dirty rectangle ring that lives in the vinefb header page at offset 64, so presenters can upload only what changed.

#include <cstdint>

namespace vine::display {

constexpr uint32_t kDamageOffset = 64;
constexpr uint32_t kDamageMagic = 0x4d414444;
constexpr uint32_t kDamageSlots = 32;

struct DamageRect {
    uint32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;

    bool empty() const { return x1 <= x0 || y1 <= y0; }

    void unite(const DamageRect& o) {
        if (o.empty()) return;
        if (empty()) {
            *this = o;
            return;
        }
        x0 = o.x0 < x0 ? o.x0 : x0;
        y0 = o.y0 < y0 ? o.y0 : y0;
        x1 = o.x1 > x1 ? o.x1 : x1;
        y1 = o.y1 > y1 ? o.y1 : y1;
    }
};

struct DamageSlot {
    uint32_t seq;
    uint16_t x0, y0, x1, y1;
};

struct DamageRing {
    uint32_t magic;
    uint32_t reserved;
    DamageSlot slots[kDamageSlots];
};

static_assert(sizeof(DamageSlot) == 12, "DamageSlot is shared between processes");
static_assert(kDamageOffset + sizeof(DamageRing) <= 4096, "the ring must fit in the header page");

inline DamageRing* damage_ring(void* base) {
    return reinterpret_cast<DamageRing*>(static_cast<uint8_t*>(base) + kDamageOffset);
}

// Writer side. Call with the new frame_seq before the header's frame_seq is published.
inline void damage_publish(void* base, uint32_t seq, const DamageRect& r) {
    DamageRing* ring = damage_ring(base);
    if (ring->magic != kDamageMagic) ring->magic = kDamageMagic;
    DamageSlot& s = ring->slots[seq % kDamageSlots];
    __atomic_store_n(&s.seq, 0u, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    s.x0 = static_cast<uint16_t>(r.x0);
    s.y0 = static_cast<uint16_t>(r.y0);
    s.x1 = static_cast<uint16_t>(r.x1);
    s.y1 = static_cast<uint16_t>(r.y1);
    __atomic_store_n(&s.seq, seq, __ATOMIC_RELEASE);
}

// Reader side: true with the union for frames after from_seq up to to_seq, false means upload the whole frame.
inline bool damage_since(void* base, uint32_t from_seq, uint32_t to_seq, DamageRect* out) {
    DamageRing* ring = damage_ring(base);
    if (__atomic_load_n(&ring->magic, __ATOMIC_RELAXED) != kDamageMagic) return false;
    const uint32_t count = to_seq - from_seq;
    if (count == 0 || count > kDamageSlots) return false;
    DamageRect total;
    for (uint32_t seq = from_seq + 1; seq != to_seq + 1; seq++) {
        const DamageSlot& s = ring->slots[seq % kDamageSlots];
        if (__atomic_load_n(&s.seq, __ATOMIC_ACQUIRE) != seq) return false;
        DamageRect r;
        r.x0 = s.x0;
        r.y0 = s.y0;
        r.x1 = s.x1;
        r.y1 = s.y1;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&s.seq, __ATOMIC_RELAXED) != seq) return false;
        total.unite(r);
    }
    *out = total;
    return true;
}

}
