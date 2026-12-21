#pragma once

#include "frame_limiter.h"
#include "presenter.h"
#include "vinefb_reader.h"

#include <android/looper.h>
#include <android/native_window.h>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace vine::display {

// Shows the guest framebuffer (see vinefb.h) on a Surface, one render thread, with a presenter fallback chain.
class DisplayBridge {
public:
    struct Info {
        bool open = false;
        bool rendering = false;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t guest_frames = 0;
        uint64_t frames_drawn = 0;
        int presenter = -1;       // PresenterKind in use, -1 while none is attached
        int requested = 1;        // PresenterKind that was asked for
    };

    DisplayBridge() = default;
    ~DisplayBridge();

    DisplayBridge(const DisplayBridge&) = delete;
    DisplayBridge& operator=(const DisplayBridge&) = delete;

    bool open(const std::string& vinefb_path, std::string* error);
    void close();

    /** Replaces the window. While rendering this waits (briefly) until the render thread let go of the old one. */
    void set_surface(ANativeWindow* window);
    void set_frame_rate_limit(int fps);

    /** Chooses how frames are presented. Takes effect on the next frame, falls back by itself when it cannot start. */
    void set_presenter(PresenterKind kind);

    bool start();
    void stop();

    Info info() const;

    /** One line about the current presenter, including why a fallback happened. For the log. */
    std::string presenter_note() const;

private:
    void loop();
    bool draw_if_changed(int64_t now_ns);
    static void on_vsync(long frame_time_nanos, void* data);

    // The three below run on the render thread with window_mutex_ held
    void apply_surface_locked();
    void build_presenter_locked();
    void drop_presenter_locked(bool broken);

    VineFbReader reader_;

    mutable std::mutex window_mutex_;
    std::condition_variable surface_cv_;
    ANativeWindow* window_ = nullptr;
    ALooper* looper_ = nullptr;           // the render thread's looper, used to wake it when the surface changes
    std::atomic<uint64_t> surface_generation_{0};  // bumped by every set_surface and set_presenter
    uint64_t applied_generation_ = 0;             // the generation the presenter was built for
    bool build_failed_ = false;
    unsigned broken_mask_ = 0;            // presenter kinds that failed on this device, skipped until set_presenter
    PresenterKind requested_ = PresenterKind::Gles;
    std::unique_ptr<Presenter> presenter_;
    std::string note_;
    int failures_ = 0;
    int lost_rebuilds_ = 0;
    int frames_since_loss_ = 0;

    std::atomic<bool> force_redraw_{true};
    std::atomic<int> active_kind_{-1};
    uint32_t last_seq_ = 0;

    std::atomic<bool> running_{false};
    std::atomic<uint64_t> frames_drawn_{0};
    std::thread thread_;

    FrameLimiter limiter_;
    bool capped_ = false;
    bool armed_ = false;
    int idle_frames_ = 0;
};

}  // namespace vine::display
