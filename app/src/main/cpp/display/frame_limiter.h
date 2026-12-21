#pragma once

#include <atomic>
#include <cstdint>

namespace vine::display {

class FrameLimiter {
public:
    void set_fps(int fps) { interval_ns_.store(fps > 0 ? 1000000000LL / fps : 0); }

    int64_t interval_ns() const { return interval_ns_.load(); }

    void reset() { has_due_ = false; }

    bool allow(int64_t now_ns) {
        const int64_t interval = interval_ns_.load();
        if (interval <= 0) {
            has_due_ = false;
            return true;
        }
        if (!has_due_ || now_ns + interval < due_ns_) {
            due_ns_ = now_ns + interval;
            has_due_ = true;
            return true;
        }
        const int64_t tolerance = interval / 10;
        if (now_ns + tolerance < due_ns_) return false;
        due_ns_ += interval;
        if (due_ns_ < now_ns) due_ns_ = now_ns + interval;
        return true;
    }

private:
    std::atomic<int64_t> interval_ns_{0};
    int64_t due_ns_ = 0;
    bool has_due_ = false;
};

}
