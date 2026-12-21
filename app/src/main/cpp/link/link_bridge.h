#pragma once

// Host side of VineLink: reads guest screen updates from a connected stream socket and applies them to the vinefb file.

#include "vinelink_proto.h"
#include "../display/vinefb.h"
#include "../display/vinefb_damage.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace vine::link {

struct LinkOptions {
    uint32_t max_width = VL_MAX_DIMENSION;
    uint32_t max_height = VL_MAX_DIMENSION;
    int handshake_timeout_ms = 10000;
    int stall_timeout_ms = 10000;
};

struct LinkInfo {
    bool connected = false;
    uint32_t width = 0;
    uint32_t height = 0;
    uint64_t frames = 0;
    uint64_t bytes_in = 0;
    uint32_t fps_times10 = 0;
    std::string error;
};

class LinkBridge {
public:
    LinkBridge();
    ~LinkBridge();
    LinkBridge(const LinkBridge&) = delete;
    LinkBridge& operator=(const LinkBridge&) = delete;

    // Takes ownership of fd, also when it fails. The fd must be a connected stream socket.
    bool start(int fd, const std::string& vinefb_path, const LinkOptions& options, std::string* error);
    void stop();
    bool finished() const { return finished_.load(); }
    LinkInfo info() const;
    void set_fps(uint32_t fps);
    void request_keyframe();

private:
    enum class Rx { Ok, Stopped, Closed, Failed };

    void run();
    bool handshake();
    void session();
    Rx read_full(uint8_t* dst, size_t n, int idle_ms, int stall_ms, bool service, size_t* got);
    bool read_message(vl_header* h, int idle_ms, bool service);
    bool dispatch(const vl_header& h, const uint8_t* p, size_t len);
    bool on_display(const uint8_t* p, size_t len);
    bool on_frame(const uint8_t* p, size_t len);
    void on_log(const uint8_t* p, size_t len);
    bool setup_framebuffer(const vl_display& d);
    bool check_frame(const uint8_t* p, size_t len, const vl_frame& f);
    bool apply_tile(const vl_tile& t, const uint8_t* data);
    uint32_t begin_write();
    void end_write(uint32_t base, const display::DamageRect& r);
    bool send_message(uint8_t type, const uint8_t* payload, size_t len, bool best_effort);
    bool service_pending();
    void update_fps(int64_t now_ms);
    bool fail(const std::string& message);
    display::VineFbHeader* hdr() const { return reinterpret_cast<display::VineFbHeader*>(fb_base_); }

    int fd_ = -1;
    std::string path_;
    LinkOptions options_;
    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> finished_{false};
    std::atomic<bool> connected_{false};
    std::atomic<int64_t> pending_fps_{-1};
    std::atomic<bool> pending_keyframe_{false};
    std::atomic<uint32_t> width_{0};
    std::atomic<uint32_t> height_{0};
    std::atomic<uint64_t> frames_{0};
    std::atomic<uint64_t> bytes_in_{0};
    std::atomic<uint32_t> fps10_{0};
    mutable std::mutex error_mutex_;
    std::string error_;

    uint32_t negotiated_features_ = 0;
    uint32_t tx_seq_ = 0;
    std::vector<uint8_t> rx_;
    std::vector<uint8_t> scratch_;
    int64_t fps_start_ms_ = 0;
    uint64_t fps_start_frames_ = 0;

    int fb_fd_ = -1;
    uint8_t* fb_base_ = nullptr;
    size_t fb_size_ = 0;
    bool have_display_ = false;
    uint32_t format_ = 0;
    uint32_t bpp_ = 4;
    uint32_t stride_ = 0;
};

}
