#include "../../display/presenter_policy.h"

#include <cstdio>

using namespace vine::display;

static int g_failed = 0, g_checks = 0;
#define CHECK(cond, ...)                                     \
    do {                                                     \
        ++g_checks;                                          \
        if (!(cond)) {                                       \
            ++g_failed;                                      \
            printf("  FAIL line %d: %s  ", __LINE__, #cond); \
            printf(__VA_ARGS__);                             \
            printf("\n");                                    \
        }                                                    \
    } while (0)

static void test_kind_mapping() {
    printf("[presenter kind mapping]\n");
    CHECK(presenter_kind_from_int(0) == PresenterKind::Software, "0 is software");
    CHECK(presenter_kind_from_int(1) == PresenterKind::Gles, "1 is gles");
    CHECK(presenter_kind_from_int(2) == PresenterKind::Vulkan, "2 is vulkan");
    CHECK(presenter_kind_from_int(-4) == PresenterKind::Gles, "negative falls back to gles");
    CHECK(presenter_kind_from_int(99) == PresenterKind::Gles, "unknown falls back to gles");
}

static void test_fallback_chain() {
    printf("[fallback chain]\n");
    FallbackChain c = fallback_chain(PresenterKind::Vulkan, 0);
    CHECK(c.count == 3 && c.kinds[0] == PresenterKind::Vulkan && c.kinds[1] == PresenterKind::Gles && c.kinds[2] == PresenterKind::Software,
          "vulkan falls back to gles then software");
    c = fallback_chain(PresenterKind::Gles, 0);
    CHECK(c.count == 2 && c.kinds[0] == PresenterKind::Gles && c.kinds[1] == PresenterKind::Software, "gles falls back to software");
    c = fallback_chain(PresenterKind::Software, 0);
    CHECK(c.count == 1 && c.kinds[0] == PresenterKind::Software, "software stands alone");

    c = fallback_chain(PresenterKind::Vulkan, 1u << static_cast<int>(PresenterKind::Vulkan));
    CHECK(c.count == 2 && c.kinds[0] == PresenterKind::Gles, "a broken vulkan is skipped");
    c = fallback_chain(PresenterKind::Vulkan, (1u << 2) | (1u << 1));
    CHECK(c.count == 1 && c.kinds[0] == PresenterKind::Software, "only software is left when the others are broken");
    c = fallback_chain(PresenterKind::Software, 0xFFFFFFFFu);
    CHECK(c.count == 1 && c.kinds[0] == PresenterKind::Software, "software is never skipped, the chain is never empty");
}

static void test_swapchain_sizes() {
    printf("[swapchain sizes]\n");
    const Extent none{0xFFFFFFFFu, 0xFFFFFFFFu};
    Extent e = choose_swap_extent({1080, 2400}, {1280, 720}, {1, 1}, {4096, 4096});
    CHECK(e.width == 1080 && e.height == 2400, "a fixed current extent wins");
    e = choose_swap_extent(none, {1280, 720}, {1, 1}, {4096, 4096});
    CHECK(e.width == 1280 && e.height == 720, "an open extent takes the guest size");
    e = choose_swap_extent(none, {8000, 100}, {16, 16}, {4096, 4096});
    CHECK(e.width == 4096 && e.height == 100, "the guest size is clamped to the maximum");
    e = choose_swap_extent(none, {4, 4}, {16, 16}, {4096, 4096});
    CHECK(e.width == 16 && e.height == 16, "the guest size is raised to the minimum");
    e = choose_swap_extent(none, {500, 500}, {64, 64}, {0, 0});
    CHECK(e.width == 64 && e.height == 64, "a bogus maximum below the minimum never goes under the minimum");

    CHECK(choose_image_count(2, 0) == 3, "one more than the minimum when there is no maximum");
    CHECK(choose_image_count(2, 2) == 2, "never above the maximum");
    CHECK(choose_image_count(1, 1) == 2, "never fewer than two");
    CHECK(choose_image_count(3, 8) == 4, "normal case");
}

static void test_lost_action() {
    printf("[lost device handling]\n");
    CHECK(lost_action(0) == LostAction::Rebuild, "the first loss rebuilds the same presenter");
    CHECK(lost_action(kMaxLostRebuilds - 1) == LostAction::Rebuild, "the last allowed rebuild still rebuilds");
    CHECK(lost_action(kMaxLostRebuilds) == LostAction::FallBack, "after the limit the chain moves on");
    CHECK(lost_action(kMaxLostRebuilds + 10) == LostAction::FallBack, "and keeps moving on");
    CHECK(kFramesToForgiveLoss > 0, "a loss is eventually forgiven");
}

int main() {
    test_kind_mapping();
    test_fallback_chain();
    test_swapchain_sizes();
    test_lost_action();
    printf("\n%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
