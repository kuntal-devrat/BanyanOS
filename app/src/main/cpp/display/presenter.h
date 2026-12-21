#pragma once

#include "presenter_policy.h"
#include "vinefb_reader.h"

#include <android/native_window.h>
#include <memory>
#include <string>

namespace vine::display {

/** Puts guest frames on a window, one implementation per PresenterKind, called only from the DisplayBridge render thread. */
class Presenter {
public:
    enum class Result {
        Shown,    // a frame reached the screen
        NoFrame,  // nothing usable yet (guest mid write, geometry changed), try again next vsync
        Failed,   // this presenter cannot work on this device, the bridge falls back to the next kind
        Lost,     // the device or surface was lost, the bridge rebuilds this presenter a few times before it gives up on it
    };

    virtual ~Presenter() = default;

    virtual PresenterKind kind() const = 0;

    /** Binds to a window and builds whatever the backend needs. Cleans up after itself when it returns false. */
    virtual bool attach(ANativeWindow* window, std::string* error) = 0;

    /** Releases every window and driver resource. Safe to call twice. */
    virtual void detach() = 0;

    /** Copies the newest complete guest frame to the window and shows it. `hdr` is the geometry seen just before. */
    virtual Result present(VineFbReader& reader, const FrameInfo& hdr, FrameInfo* got) = 0;
};

std::unique_ptr<Presenter> make_software_presenter();
std::unique_ptr<Presenter> make_gles_presenter();
std::unique_ptr<Presenter> make_vulkan_presenter();

std::unique_ptr<Presenter> make_presenter(PresenterKind kind);

}  // namespace vine::display
