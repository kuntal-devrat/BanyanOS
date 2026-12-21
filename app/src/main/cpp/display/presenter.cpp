#include "presenter.h"

namespace vine::display {

std::unique_ptr<Presenter> make_presenter(PresenterKind kind) {
    switch (kind) {
        case PresenterKind::Software: return make_software_presenter();
        case PresenterKind::Gles: return make_gles_presenter();
        case PresenterKind::Vulkan: return make_vulkan_presenter();
    }
    return make_software_presenter();
}

}  // namespace vine::display
