#include "display_bridge.h"
#include "../utils/vine_log.h"

#include <android/choreographer.h>
#include <chrono>

namespace vine::display {

namespace {

// With no new guest frame for this many vsyncs the callback stops and the thread only polls (saves battery)
constexpr int kIdleAfterFrames = 45;
constexpr int kIdlePollMs = 40;

// A presenter that fails this many frames in a row is dropped for the next one in the chain
constexpr int kMaxConsecutiveFailures = 3;

// How long set_surface waits for the render thread to release the old window
constexpr int kSurfaceHandshakeMs = 300;

}  // namespace

DisplayBridge::~DisplayBridge() { close(); }

bool DisplayBridge::open(const std::string& vinefb_path, std::string* error) { return reader_.open(vinefb_path, error); }

void DisplayBridge::close() {
    stop();
    set_surface(nullptr);
    reader_.close();
}

void DisplayBridge::set_surface(ANativeWindow* window) {
    std::unique_lock<std::mutex> lock(window_mutex_);
    if (window_) ANativeWindow_release(window_);
    window_ = window;
    if (window_) ANativeWindow_acquire(window_);
    surface_generation_.fetch_add(1, std::memory_order_relaxed);
    build_failed_ = false;
    force_redraw_.store(true);

    if (!running_.load() || !looper_) return;
    ALooper_wake(looper_);
    const uint64_t wanted = surface_generation_.load(std::memory_order_relaxed);
    surface_cv_.wait_for(lock, std::chrono::milliseconds(kSurfaceHandshakeMs),
                         [&] { return applied_generation_ >= wanted || !running_.load(); });}

void DisplayBridge::set_presenter(PresenterKind kind) {
    std::lock_guard<std::mutex> lock(window_mutex_);
    if (kind == requested_ && broken_mask_ == 0) return;
    requested_ = kind;
    broken_mask_ = 0;
    build_failed_ = false;
    surface_generation_.fetch_add(1, std::memory_order_relaxed);
    force_redraw_.store(true);
    if (running_.load() && looper_) ALooper_wake(looper_);
}

void DisplayBridge::set_frame_rate_limit(int fps) { limiter_.set_fps(fps); }

DisplayBridge::Info DisplayBridge::info() const {
    Info i;
    i.open = reader_.is_open();
    i.rendering = running_.load();
    i.frames_drawn = frames_drawn_.load();
    i.presenter = active_kind_.load();
    {
        std::lock_guard<std::mutex> lock(window_mutex_);
        i.requested = static_cast<int>(requested_);
    }
    FrameInfo fi;
    if (reader_.header(&fi)) {
        i.width = fi.width;
        i.height = fi.height;
        i.guest_frames = fi.frame_count;
    }
    return i;
}

std::string DisplayBridge::presenter_note() const {
    std::lock_guard<std::mutex> lock(window_mutex_);
    return note_;
}

bool DisplayBridge::start() {
    if (running_.load()) return true;
    if (!reader_.is_open()) return false;
    running_.store(true);
    thread_ = std::thread([this] { loop(); });
    return true;
}

void DisplayBridge::stop() {
    if (!running_.exchange(false)) return;
    if (thread_.joinable()) thread_.join();
}

void DisplayBridge::loop() {
    {
        std::lock_guard<std::mutex> lock(window_mutex_);
        looper_ = ALooper_prepare(0);
    }
    armed_ = false;
    idle_frames_ = 0;
    while (running_.load()) {
        {
            std::lock_guard<std::mutex> lock(window_mutex_);
            apply_surface_locked();
        }
        if (!armed_) {
            if (idle_frames_ < kIdleAfterFrames || reader_.sequence() != last_seq_ || force_redraw_.load()) {
                idle_frames_ = 0;
                armed_ = true;
                AChoreographer_postFrameCallback(AChoreographer_getInstance(), &DisplayBridge::on_vsync, this);
            }
        }
        ALooper_pollOnce(armed_ ? 16 : kIdlePollMs, nullptr, nullptr, nullptr);
    }

    // EGL/Vulkan objects are bound to this thread; tear down here
    std::lock_guard<std::mutex> lock(window_mutex_);
    drop_presenter_locked(false);
    looper_ = nullptr;
    surface_cv_.notify_all();
}

void DisplayBridge::on_vsync(long frame_time_nanos, void* data) {
    auto* self = static_cast<DisplayBridge*>(data);
    self->armed_ = false;
    if (!self->running_.load()) return;
    self->capped_ = false;
    if (self->draw_if_changed(static_cast<int64_t>(frame_time_nanos))) {
        self->idle_frames_ = 0;
    } else if (!self->capped_) {
        ++self->idle_frames_;
    }
    if (self->idle_frames_ < kIdleAfterFrames) {
        self->armed_ = true;
        AChoreographer_postFrameCallback(AChoreographer_getInstance(), &DisplayBridge::on_vsync, data);
    }
}

void DisplayBridge::apply_surface_locked() {
    const bool stale   = applied_generation_ != surface_generation_.load(std::memory_order_relaxed);
    const bool missing = window_ != nullptr && !presenter_ && !build_failed_;
    if (!stale && !missing) return;

    drop_presenter_locked(false);
    applied_generation_ = surface_generation_.load(std::memory_order_relaxed);
    if (window_) build_presenter_locked();
    surface_cv_.notify_all();
}

void DisplayBridge::build_presenter_locked() {
    const FallbackChain chain = fallback_chain(requested_, broken_mask_);
    note_.clear();
    for (std::size_t i = 0; i < chain.count; ++i) {
        const PresenterKind kind = chain.kinds[i];
        auto candidate = make_presenter(kind);
        std::string error;
        if (candidate->attach(window_, &error)) {
            presenter_ = std::move(candidate);
            active_kind_.store(static_cast<int>(kind));
            failures_ = 0;
            if (kind != requested_)
                note_ = std::string("using ") + presenter_name(kind) + " instead of " + presenter_name(requested_);
            else
                note_ = std::string("using ") + presenter_name(kind);
            VINE_LOGI("display: %s", note_.c_str());
            return;
        }
        VINE_LOGW("display: %s presenter unavailable: %s", presenter_name(kind), error.c_str());
        note_ += std::string(presenter_name(kind)) + " unavailable (" + error + "); ";
    }
    build_failed_ = true;
    active_kind_.store(-1);
}

void DisplayBridge::drop_presenter_locked(bool broken) {
    if (!presenter_) return;
    if (broken && presenter_->kind() != PresenterKind::Software)
        broken_mask_ |= 1u << static_cast<int>(presenter_->kind());
    presenter_->detach();
    presenter_.reset();
    active_kind_.store(-1);
}

bool DisplayBridge::draw_if_changed(int64_t now_ns) {
    // Hold the lock across present(): set_surface() destroys the presenter and the
    // ANativeWindow as soon as it gets the lock, so the presenter must not be used
    // without it. set_surface() already waits for the render thread to finish.
    std::lock_guard<std::mutex> lock(window_mutex_);
    apply_surface_locked();
    if (!window_ || !presenter_) return false;

    const uint32_t seq = reader_.sequence();
    if (!force_redraw_.load() && seq == last_seq_) return false;
    if ((seq & 1u) != 0) return false;  // guest mid-write
    if (!force_redraw_.load() && !limiter_.allow(now_ns)) {
        capped_ = true;
        return false;
    }

    FrameInfo hdr;
    if (!reader_.header(&hdr)) return false;

    FrameInfo got;
    switch (presenter_->present(reader_, hdr, &got)) {
        case Presenter::Result::Shown:
            last_seq_ = got.frame_seq;
            force_redraw_.store(false);
            frames_drawn_.fetch_add(1);
            failures_ = 0;
            if (lost_rebuilds_ > 0 && ++frames_since_loss_ >= kFramesToForgiveLoss) {
                lost_rebuilds_ = 0;
                frames_since_loss_ = 0;
            }
            return true;

        case Presenter::Result::NoFrame:
            force_redraw_.store(true);
            return false;

        case Presenter::Result::Lost: {
            force_redraw_.store(true);
            frames_since_loss_ = 0;
            const PresenterKind kind = presenter_->kind();
            const bool rebuild = lost_action(lost_rebuilds_) == LostAction::Rebuild;
            VINE_LOGW("display: %s presenter lost, %s", presenter_name(kind),
                      rebuild ? "rebuilding" : "switching");
            ++lost_rebuilds_;
            drop_presenter_locked(!rebuild);
            if (!rebuild) lost_rebuilds_ = 0;
            build_presenter_locked();
            failures_ = 0;
            return false;
        }

        case Presenter::Result::Failed:
            force_redraw_.store(true);
            if (++failures_ >= kMaxConsecutiveFailures) {
                VINE_LOGW("display: %s keeps failing, switching", presenter_name(presenter_->kind()));
                drop_presenter_locked(true);
                build_presenter_locked();
                failures_ = 0;
            }
            return false;
    }
    return false;
}

}  // namespace vine::display
