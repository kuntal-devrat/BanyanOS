#include "guest_mem.h"

#include <algorithm>
#include <cerrno>
#include <sys/mman.h>

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif

namespace vx {

namespace {
uint64_t roundPage(uint64_t v) { return alignUp(v, kPage); }
int hostProt(int prot) { return prot & (PROT_READ | PROT_WRITE); }
}  // namespace

GuestMem::GuestMem(bool low32, LowStrategy strategy) : low32_(low32), strategy_(strategy) {}

GuestMem::~GuestMem() {
    std::lock_guard<std::mutex> lk(mu_);
    for (auto& kv : regs_) munmap(reinterpret_cast<void*>(kv.first), kv.second.len);
    regs_.clear();
}

void GuestMem::setInvalidateHook(std::function<void(uint64_t, uint64_t)> hook) {
    std::lock_guard<std::mutex> lk(mu_);
    hook_ = std::move(hook);
}

void GuestMem::invalidate(uint64_t addr, uint64_t len) {
    if (hook_) hook_(addr, len);
}

std::vector<MemRegion> GuestMem::regions() const {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<MemRegion> out;
    for (auto& kv : regs_) out.push_back({kv.first, kv.second.len, kv.second.prot, kv.second.name});
    return out;
}

bool GuestMem::freeInTracking(uint64_t addr, uint64_t len) const {
    auto it = regs_.upper_bound(addr);
    if (it != regs_.begin()) {
        auto p = std::prev(it);
        if (p->first + p->second.len > addr) return false;
    }
    return it == regs_.end() || it->first >= addr + len;
}

void GuestMem::splitAt(uint64_t addr) {
    auto it = regs_.upper_bound(addr);
    if (it == regs_.begin()) return;
    auto p = std::prev(it);
    if (p->first == addr || p->first + p->second.len <= addr) return;
    Region tail = p->second;
    tail.len = p->first + p->second.len - addr;
    p->second.len = addr - p->first;
    regs_[addr] = tail;
}

void GuestMem::forgetRange(uint64_t addr, uint64_t len) {
    splitAt(addr);
    splitAt(addr + len);
    auto it = regs_.lower_bound(addr);
    while (it != regs_.end() && it->first < addr + len) it = regs_.erase(it);
}

int64_t GuestMem::rawLow(uint64_t addr, uint64_t len, int prot, int extraFlags, int fd, uint64_t off) {
    int flags = ((extraFlags & MAP_SHARED) ? 0 : MAP_PRIVATE) | extraFlags | (fd < 0 ? MAP_ANONYMOUS : 0);
    void* p = ::mmap(reinterpret_cast<void*>(addr), len, hostProt(prot), flags, fd, static_cast<off_t>(off));
    if (p == MAP_FAILED) return -errno;
    return static_cast<int64_t>(reinterpret_cast<uintptr_t>(p));
}

int64_t GuestMem::findGap(uint64_t len) {
    const uint64_t lo = low32_ ? kLowBase : 0x100000000ull;
    const uint64_t hi = limit();
    if (len > hi - lo) return -ENOMEM;
    for (int pass = 0; pass < 2; ++pass) {
        uint64_t cand = pass == 0 ? alignUp(cursor_, 0x10000) : lo;
        auto it = regs_.upper_bound(cand);
        if (it != regs_.begin()) {
            auto p = std::prev(it);
            if (p->first + p->second.len > cand) cand = alignUp(p->first + p->second.len, 0x10000);
            it = regs_.lower_bound(cand);
        }
        while (cand + len <= hi) {
            if (it == regs_.end() || it->first >= cand + len) return static_cast<int64_t>(cand);
            cand = alignUp(it->first + it->second.len, 0x10000);
            ++it;
        }
    }
    return -ENOMEM;
}

int64_t GuestMem::allocNear(uint64_t hint, uint64_t len, int prot, int extraFlags, int fd, uint64_t off) {
    if (!low32_) return rawLow(hint, len, prot, extraFlags, fd, off);
    if (hint >= kLowMin && !addOverflows(hint, len) && hint + len <= kLowLimit && freeInTracking(hint, len)) {
        int64_t r = rawLow(hint, len, prot, extraFlags | MAP_FIXED_NOREPLACE, fd, off);
        if (r >= 0) {
            if (static_cast<uint64_t>(r) == hint) return r;
            ::munmap(reinterpret_cast<void*>(r), len);
        }
    }
#ifdef MAP_32BIT
    if (strategy_ != LowStrategy::HintScan) {
        int64_t r = rawLow(0, len, prot, extraFlags | MAP_32BIT, fd, off);
        if (r >= 0) {
            uint64_t a = static_cast<uint64_t>(r);
            if (a >= kLowMin && a + len <= kLowLimit && freeInTracking(a, len)) {
                ++map32s_;
                return r;
            }
            ::munmap(reinterpret_cast<void*>(r), len);
        }
        if (strategy_ == LowStrategy::Map32Bit) return r < 0 ? r : -ENOMEM;
    }
#else
    if (strategy_ == LowStrategy::Map32Bit) return -ENOMEM;
#endif
    for (int attempts = 0; attempts < 4096; ++attempts) {
        int64_t gap = findGap(len);
        if (gap < 0) return gap;
        uint64_t cand = static_cast<uint64_t>(gap);
        int64_t r = rawLow(cand, len, prot, extraFlags | MAP_FIXED_NOREPLACE, fd, off);
        if (r >= 0 && static_cast<uint64_t>(r) == cand) {
            ++hintScans_;
            cursor_ = cand + alignUp(len, 0x10000);
            if (cursor_ >= kLowLimit) cursor_ = kLowBase;
            return r;
        }
        if (r >= 0) ::munmap(reinterpret_cast<void*>(r), len);
        cursor_ = cand + 0x10000;
        if (cursor_ + len > kLowLimit) cursor_ = kLowBase;
    }
    return -ENOMEM;
}

int64_t GuestMem::map(uint64_t addr, uint64_t len, int prot, bool fixed, const char* name) {
    if (len == 0) return -EINVAL;
    len = roundPage(len);
    std::lock_guard<std::mutex> lk(mu_);
    int64_t r;
    if (fixed) {
        if ((addr & (kPage - 1)) || addr < (low32_ ? kLowMin : 0x10000) || addOverflows(addr, len) || addr + len > limit()) return -EINVAL;
        unmapLocked(addr, len);
        r = rawLow(addr, len, prot, MAP_FIXED_NOREPLACE, -1, 0);
        if (r >= 0 && static_cast<uint64_t>(r) != addr) {
            ::munmap(reinterpret_cast<void*>(r), len);
            r = -ENOMEM;
        }
    } else {
        r = allocNear(alignDown(addr, kPage), len, prot, 0, -1, 0);
    }
    if (r < 0) return r;
    regs_[static_cast<uint64_t>(r)] = Region{len, prot, name ? name : ""};
    invalidate(static_cast<uint64_t>(r), len);
    return r;
}

int64_t GuestMem::mapFd(uint64_t addr, uint64_t len, int prot, int mflags, int fd, uint64_t off, bool fixed) {
    if (len == 0 || (off & (kPage - 1))) return -EINVAL;
    len = roundPage(len);
    std::lock_guard<std::mutex> lk(mu_);
    int64_t r;
    int extra = ((mflags & MAP_SHARED) ? MAP_SHARED : 0) | (mflags & (MAP_NORESERVE | MAP_POPULATE));
    if (fixed) {
        if ((addr & (kPage - 1)) || addr < (low32_ ? kLowMin : 0x10000) || addOverflows(addr, len) || addr + len > limit()) return -EINVAL;
        unmapLocked(addr, len);
        r = rawLow(addr, len, prot, extra | MAP_FIXED_NOREPLACE, fd, off);
        if (r >= 0 && static_cast<uint64_t>(r) != addr) {
            ::munmap(reinterpret_cast<void*>(r), len);
            r = -ENOMEM;
        }
    } else {
        r = allocNear(alignDown(addr, kPage), len, prot, extra, fd, off);
    }
    if (r < 0) return r;
    regs_[static_cast<uint64_t>(r)] = Region{len, prot, "file"};
    invalidate(static_cast<uint64_t>(r), len);
    return r;
}

int64_t GuestMem::reserve(uint64_t len, const char* name) { return map(0, len, PROT_NONE, false, name); }

int GuestMem::unmapLocked(uint64_t addr, uint64_t len) {
    uint64_t end = addr + len;
    std::vector<std::pair<uint64_t, uint64_t>> parts;
    auto it = regs_.upper_bound(addr);
    if (it != regs_.begin()) --it;
    for (; it != regs_.end() && it->first < end; ++it) {
        uint64_t s = std::max(it->first, addr), e = std::min(it->first + it->second.len, end);
        if (s < e) parts.push_back({s, e});
    }
    for (auto& p : parts) {
        ::munmap(reinterpret_cast<void*>(p.first), p.second - p.first);
        forgetRange(p.first, p.second - p.first);
    }
    return 0;
}

int GuestMem::unmap(uint64_t addr, uint64_t len) {
    if ((addr & (kPage - 1)) || len == 0 || addOverflows(addr, len)) return -EINVAL;
    len = roundPage(len);
    std::lock_guard<std::mutex> lk(mu_);
    unmapLocked(addr, len);
    invalidate(addr, len);
    return 0;
}

bool GuestMem::mappedLocked(uint64_t addr, uint64_t len, int needProt) const {
    if (len == 0) return true;
    if (addOverflows(addr, len)) return false;
    uint64_t pos = addr, end = addr + len;
    auto it = regs_.upper_bound(pos);
    if (it == regs_.begin()) return false;
    --it;
    while (pos < end) {
        if (it == regs_.end() || it->first > pos || it->first + it->second.len <= pos) return false;
        if ((it->second.prot & needProt) != needProt) return false;
        pos = it->first + it->second.len;
        ++it;
    }
    return true;
}

bool GuestMem::isMapped(uint64_t addr, uint64_t len, int needProt) const {
    std::lock_guard<std::mutex> lk(mu_);
    return mappedLocked(addr, len, needProt);
}

int GuestMem::protectLocked(uint64_t addr, uint64_t len, int prot) {
    if (!mappedLocked(addr, len, 0)) return -ENOMEM;
    splitAt(addr);
    splitAt(addr + len);
    if (::mprotect(reinterpret_cast<void*>(addr), len, hostProt(prot)) != 0) return -errno;
    for (auto it = regs_.lower_bound(addr); it != regs_.end() && it->first < addr + len; ++it) it->second.prot = prot;
    return 0;
}

int GuestMem::protect(uint64_t addr, uint64_t len, int prot) {
    if ((addr & (kPage - 1)) || addOverflows(addr, len)) return -EINVAL;
    len = roundPage(len);
    std::lock_guard<std::mutex> lk(mu_);
    int r = protectLocked(addr, len, prot);
    if (r == 0) invalidate(addr, len);
    return r;
}

int64_t GuestMem::remap(uint64_t oldAddr, uint64_t oldLen, uint64_t newLen, bool mayMove) {
    if ((oldAddr & (kPage - 1)) || newLen == 0 || oldLen == 0) return -EINVAL;
    oldLen = roundPage(oldLen);
    newLen = roundPage(newLen);
    std::lock_guard<std::mutex> lk(mu_);
    if (!mappedLocked(oldAddr, oldLen, 0)) return -EFAULT;
    if (newLen <= oldLen) {
        if (newLen < oldLen) {
            unmapLocked(oldAddr + newLen, oldLen - newLen);
            invalidate(oldAddr + newLen, oldLen - newLen);
        }
        return static_cast<int64_t>(oldAddr);
    }
    auto it = regs_.upper_bound(oldAddr);
    --it;
    int prot = it->second.prot;
    std::string name = it->second.name;
    if (oldAddr + newLen <= limit() && freeInTracking(oldAddr + oldLen, newLen - oldLen)) {
        int64_t r = rawLow(oldAddr + oldLen, newLen - oldLen, prot, MAP_FIXED_NOREPLACE, -1, 0);
        if (r >= 0 && static_cast<uint64_t>(r) == oldAddr + oldLen) {
            regs_[oldAddr + oldLen] = Region{newLen - oldLen, prot, name};
            return static_cast<int64_t>(oldAddr);
        }
        if (r >= 0) ::munmap(reinterpret_cast<void*>(r), newLen - oldLen);
    }
    if (!mayMove) return -ENOMEM;
    int rw = PROT_READ | PROT_WRITE;
    int64_t na = allocNear(0, newLen, rw, 0, -1, 0);
    if (na < 0) return na;
    std::memcpy(reinterpret_cast<void*>(na), reinterpret_cast<void*>(oldAddr), oldLen);
    if (hostProt(prot) != rw) ::mprotect(reinterpret_cast<void*>(na), newLen, hostProt(prot));
    regs_[static_cast<uint64_t>(na)] = Region{newLen, prot, name};
    unmapLocked(oldAddr, oldLen);
    invalidate(oldAddr, oldLen);
    return na;
}

int64_t GuestMem::brk(uint64_t req) {
    std::lock_guard<std::mutex> lk(mu_);
    if (brkBase_ == 0) {
        int64_t r = allocNear(0, kBrkReserve, PROT_NONE, MAP_NORESERVE, -1, 0);
        if (r < 0) return static_cast<int64_t>(brkCur_);
        brkBase_ = brkCur_ = static_cast<uint64_t>(r);
        regs_[brkBase_] = Region{kBrkReserve, PROT_NONE, "brk"};
    }
    if (req < brkBase_ || req > brkBase_ + kBrkReserve) return static_cast<int64_t>(brkCur_);
    uint64_t oldEnd = roundPage(brkCur_), newEnd = roundPage(req);
    if (newEnd > oldEnd) {
        if (protectLocked(oldEnd, newEnd - oldEnd, PROT_READ | PROT_WRITE) != 0) return static_cast<int64_t>(brkCur_);
    } else if (newEnd < oldEnd) {
        protectLocked(newEnd, oldEnd - newEnd, PROT_NONE);
        ::madvise(reinterpret_cast<void*>(newEnd), oldEnd - newEnd, MADV_DONTNEED);
    }
    brkCur_ = req;
    return static_cast<int64_t>(brkCur_);
}

bool GuestMem::write(uint64_t addr, const void* src, uint64_t n) const {
    std::lock_guard<std::mutex> lk(mu_);
    if (!mappedLocked(addr, n, PROT_WRITE)) return false;
    std::memcpy(reinterpret_cast<void*>(addr), src, n);
    return true;
}

bool GuestMem::read(uint64_t addr, void* dst, uint64_t n) const {
    std::lock_guard<std::mutex> lk(mu_);
    if (!mappedLocked(addr, n, PROT_READ)) return false;
    std::memcpy(dst, reinterpret_cast<void*>(addr), n);
    return true;
}

bool GuestMem::readCString(uint64_t addr, std::string& out, size_t maxLen) const {
    out.clear();
    std::lock_guard<std::mutex> lk(mu_);
    while (out.size() < maxLen) {
        uint64_t pageEnd = alignDown(addr, kPage) + kPage;
        if (!mappedLocked(addr, pageEnd - addr, PROT_READ)) return false;
        const char* p = reinterpret_cast<const char*>(addr);
        for (uint64_t i = 0; i < pageEnd - addr; ++i) {
            if (p[i] == 0) return true;
            out.push_back(p[i]);
            if (out.size() >= maxLen) return false;
        }
        addr = pageEnd;
    }
    return false;
}

}  // namespace vx
