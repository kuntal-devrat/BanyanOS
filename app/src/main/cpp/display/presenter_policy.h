#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

// Pure helpers that decide how guest frames reach the screen, tested on the host in test_presenter_policy.cpp.

namespace vine::display {

/** The way a frame reaches the screen. The numbers are shared with Kotlin (GpuBackend.hostPresenter), do not renumber. */
enum class PresenterKind : int {
    Software = 0,  // CPU copy into the window buffer, works everywhere
    Gles = 1,      // EGL surface, one textured quad per frame
    Vulkan = 2,    // swapchain, buffer to image copy and a blit
};

constexpr int kPresenterKindCount = 3;

inline const char* presenter_name(PresenterKind kind) {
    switch (kind) {
        case PresenterKind::Software: return "software";
        case PresenterKind::Gles: return "opengles";
        case PresenterKind::Vulkan: return "vulkan";
    }
    return "unknown";
}

/** Maps the integer from Kotlin to a kind, anything unknown becomes OpenGL ES, the safe default. */
inline PresenterKind presenter_kind_from_int(int value) {
    switch (value) {
        case 0: return PresenterKind::Software;
        case 2: return PresenterKind::Vulkan;
        default: return PresenterKind::Gles;
    }
}

/** What to try, in order. Vulkan falls back to OpenGL ES and then to software, OpenGL ES falls back to software. */
struct FallbackChain {
    std::array<PresenterKind, kPresenterKindCount> kinds{};
    std::size_t count = 0;
};

/** Builds the chain for a requested kind without the kinds set in `broken_mask`, software is never skipped. */
inline FallbackChain fallback_chain(PresenterKind requested, unsigned broken_mask) {
    FallbackChain chain;
    auto push = [&](PresenterKind kind) {
        const bool broken = (broken_mask >> static_cast<int>(kind)) & 1u;
        if (broken && kind != PresenterKind::Software) return;
        chain.kinds[chain.count++] = kind;
    };
    switch (requested) {
        case PresenterKind::Vulkan:
            push(PresenterKind::Vulkan);
            push(PresenterKind::Gles);
            push(PresenterKind::Software);
            break;
        case PresenterKind::Gles:
            push(PresenterKind::Gles);
            push(PresenterKind::Software);
            break;
        case PresenterKind::Software:
            push(PresenterKind::Software);
            break;
    }
    return chain;
}

constexpr int kMaxLostRebuilds = 3;
constexpr int kFramesToForgiveLoss = 240;

enum class LostAction { Rebuild, FallBack };

/** After a lost device or surface the same presenter is rebuilt up to kMaxLostRebuilds times in a row, then the chain moves on. */
inline LostAction lost_action(int rebuilds_in_a_row) {
    return rebuilds_in_a_row < kMaxLostRebuilds ? LostAction::Rebuild : LostAction::FallBack;
}

struct Extent {
    uint32_t width = 0;
    uint32_t height = 0;
};

/** Picks the swapchain size: the fixed current extent when the surface has one, else the guest size clamped to the surface limits. */
inline Extent choose_swap_extent(Extent current, Extent guest, Extent min_extent, Extent max_extent) {
    constexpr uint32_t kUndefined = 0xFFFFFFFFu;
    if (current.width != kUndefined && current.height != kUndefined) return current;
    Extent out;
    out.width = std::clamp(guest.width, min_extent.width, std::max(min_extent.width, max_extent.width));
    out.height = std::clamp(guest.height, min_extent.height, std::max(min_extent.height, max_extent.height));
    return out;
}

/** Swapchain image count: one more than the minimum for smooth presenting, never above the maximum (0 means no maximum). */
inline uint32_t choose_image_count(uint32_t min_count, uint32_t max_count) {
    uint32_t count = min_count + 1;
    if (max_count > 0 && count > max_count) count = max_count;
    return std::max<uint32_t>(count, 2);
}

}  // namespace vine::display
