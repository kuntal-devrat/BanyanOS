#include "../utils/vine_log.h"
#include "presenter.h"

namespace vine::display {

namespace {

constexpr int kWindowFormatRgba8888 = 1;

// Converts straight into the window buffer, so there is no staging copy. Slowest to scale but works on every device.
class SoftwarePresenter final : public Presenter {
public:
    ~SoftwarePresenter() override { detach(); }

    PresenterKind kind() const override { return PresenterKind::Software; }

    bool attach(ANativeWindow* window, std::string*) override {
        detach();
        window_ = window;
        ANativeWindow_acquire(window_);
        return true;
    }

    void detach() override {
        if (window_) ANativeWindow_release(window_);
        window_ = nullptr;
        width_ = height_ = 0;
    }

    Result present(VineFbReader& reader, const FrameInfo& hdr, FrameInfo* got) override {
        if (!window_) return Result::Failed;
        if (static_cast<int>(hdr.width) != width_ || static_cast<int>(hdr.height) != height_) {
            // The compositor scales a buffer of the guest size to the view, so the guest size is what gets requested
            if (ANativeWindow_setBuffersGeometry(window_, static_cast<int32_t>(hdr.width), static_cast<int32_t>(hdr.height),
                                                 kWindowFormatRgba8888) != 0) {
                VINE_LOGW("display: cannot set %ux%u on the surface", hdr.width, hdr.height);
                return Result::NoFrame;
            }
            width_ = static_cast<int>(hdr.width);
            height_ = static_cast<int>(hdr.height);
        }

        ANativeWindow_Buffer buf{};
        if (ANativeWindow_lock(window_, &buf, nullptr) != 0) return Result::NoFrame;
        const bool ok = reader.copy_frame(static_cast<uint8_t*>(buf.bits), static_cast<size_t>(buf.stride) * 4,
                                          static_cast<uint32_t>(buf.height), got);
        ANativeWindow_unlockAndPost(window_);
        return ok ? Result::Shown : Result::NoFrame;
    }

private:
    ANativeWindow* window_ = nullptr;
    int width_ = 0;
    int height_ = 0;
};

}  // namespace

std::unique_ptr<Presenter> make_software_presenter() { return std::make_unique<SoftwarePresenter>(); }

}  // namespace vine::display
