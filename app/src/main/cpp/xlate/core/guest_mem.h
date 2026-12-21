#pragma once
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "vx_common.h"

namespace vx {

enum class LowStrategy { Auto, Map32Bit, HintScan };

struct MemRegion {
    uint64_t start = 0;
    uint64_t len = 0;
    int prot = 0;
    std::string name;
};

class GuestMem {
public:
    static constexpr uint64_t kLowMin = 0x10000;
    static constexpr uint64_t kLowBase = 0x10000000;
    static constexpr uint64_t kLowLimit = 0xffff0000ull;
    static constexpr uint64_t kBrkReserve = 128ull << 20;

    explicit GuestMem(bool low32, LowStrategy strategy = LowStrategy::Auto);
    ~GuestMem();
    GuestMem(const GuestMem&) = delete;
    GuestMem& operator=(const GuestMem&) = delete;

    bool low32() const { return low32_; }
    uint64_t limit() const { return low32_ ? kLowLimit : (1ull << 47); }
    uint64_t hintScanCount() const { return hintScans_; }
    uint64_t map32Count() const { return map32s_; }

    // These return an address or a negative errno
    int64_t map(uint64_t addr, uint64_t len, int prot, bool fixed, const char* name);
    int64_t mapFd(uint64_t addr, uint64_t len, int prot, int mflags, int fd, uint64_t off, bool fixed);
    int64_t reserve(uint64_t len, const char* name);
    int64_t remap(uint64_t oldAddr, uint64_t oldLen, uint64_t newLen, bool mayMove);
    int64_t brk(uint64_t req);

    int unmap(uint64_t addr, uint64_t len);
    int protect(uint64_t addr, uint64_t len, int prot);

    bool isMapped(uint64_t addr, uint64_t len, int needProt = 0) const;
    bool write(uint64_t addr, const void* src, uint64_t n) const;
    bool read(uint64_t addr, void* dst, uint64_t n) const;
    bool readCString(uint64_t addr, std::string& out, size_t maxLen) const;

    void setInvalidateHook(std::function<void(uint64_t, uint64_t)> hook);
    std::vector<MemRegion> regions() const;

private:
    struct Region {
        uint64_t len;
        int prot;
        std::string name;
    };
    using Map = std::map<uint64_t, Region>;

    int64_t findGap(uint64_t len);
    int64_t allocNear(uint64_t hint, uint64_t len, int prot, int extraFlags, int fd, uint64_t off);
    int64_t rawLow(uint64_t addr, uint64_t len, int prot, int extraFlags, int fd, uint64_t off);
    bool freeInTracking(uint64_t addr, uint64_t len) const;
    void splitAt(uint64_t addr);
    void forgetRange(uint64_t addr, uint64_t len);
    int unmapLocked(uint64_t addr, uint64_t len);
    int protectLocked(uint64_t addr, uint64_t len, int prot);
    bool mappedLocked(uint64_t addr, uint64_t len, int needProt) const;
    void invalidate(uint64_t addr, uint64_t len);

    bool low32_;
    LowStrategy strategy_;
    mutable std::mutex mu_;
    Map regs_;
    uint64_t cursor_ = kLowBase;
    uint64_t hintScans_ = 0;
    uint64_t map32s_ = 0;
    uint64_t brkBase_ = 0;
    uint64_t brkCur_ = 0;
    std::function<void(uint64_t, uint64_t)> hook_;
};

}  // namespace vx
