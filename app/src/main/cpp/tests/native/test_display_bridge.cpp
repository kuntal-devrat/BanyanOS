#include "../../display/display_bridge.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <thread>
#include <unistd.h>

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

template <typename Pred>
static bool wait_for(Pred pred, int timeout_ms = 3000) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < end) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return pred();
}

// Writes one finished frame of a single colour into a vinefb file, the way the guest compositor would
struct FakeGuest {
    static constexpr uint32_t kWidth = 64, kHeight = 48, kCapacity = kWidth * kHeight * 4;
    char path[64] = "/tmp/vinefb_bridge.XXXXXX";
    uint8_t* base = nullptr;

    bool create() {
        const int fd = mkstemp(path);
        if (fd < 0 || ftruncate(fd, kVineFbHeaderSize + kCapacity) != 0) return false;
        void* map = mmap(nullptr, kVineFbHeaderSize + kCapacity, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        close(fd);
        if (map == MAP_FAILED) return false;
        base = static_cast<uint8_t*>(map);
        auto* h = reinterpret_cast<VineFbHeader*>(base);
        h->magic = kVineFbMagic;
        h->version = kVineFbVersion;
        h->width = kWidth;
        h->height = kHeight;
        h->stride = kWidth * 4;
        h->format = static_cast<uint32_t>(VineFbFormat::RGBA_8888);
        h->data_offset = kVineFbHeaderSize;
        h->capacity = kCapacity;
        return true;
    }

    void publish(uint8_t value) {
        auto* h = reinterpret_cast<VineFbHeader*>(base);
        const uint32_t seq = h->frame_seq;
        __atomic_store_n(&h->frame_seq, seq + 1, __ATOMIC_RELEASE);
        memset(base + kVineFbHeaderSize, value, kCapacity);
        h->frame_count += 1;
        __atomic_store_n(&h->frame_seq, seq + 2, __ATOMIC_RELEASE);
    }

    ~FakeGuest() {
        if (base) munmap(base, kVineFbHeaderSize + kCapacity);
        unlink(path);
    }
};

static void test_fallback_to_software() {
    printf("[bridge falls back to software on the host]\n");
    FakeGuest guest;
    CHECK(guest.create(), "fake guest");
    guest.publish(7);

    DisplayBridge bridge;
    std::string error;
    CHECK(bridge.open(guest.path, &error), "open: %s", error.c_str());
    // There is no EGL and no Vulkan loader here, so the request for Vulkan has to end up on the software path
    bridge.set_presenter(PresenterKind::Vulkan);
    CHECK(bridge.start(), "start");

    ANativeWindow window;
    bridge.set_surface(&window);
    CHECK(wait_for([&] { return bridge.info().frames_drawn > 0; }), "no frame was drawn");

    const auto info = bridge.info();
    CHECK(info.requested == static_cast<int>(PresenterKind::Vulkan), "requested kind is kept, got %d", info.requested);
    CHECK(info.presenter == static_cast<int>(PresenterKind::Software), "active kind is %d", info.presenter);
    CHECK(bridge.presenter_note().find("instead of vulkan") != std::string::npos, "note: %s", bridge.presenter_note().c_str());
    CHECK(window.pixels && window.pixels[0] == 7 && window.pixels[4 * 10 + 1] == 7, "the frame reached the window");

    // A new guest frame is picked up
    const uint64_t before = bridge.info().frames_drawn;
    guest.publish(9);
    CHECK(wait_for([&] { return bridge.info().frames_drawn > before; }), "the next frame was not drawn");
    CHECK(window.pixels[0] == 9, "second frame content %d", window.pixels ? window.pixels[0] : -1);

    // Losing the surface must release the presenter before set_surface returns
    bridge.set_surface(nullptr);
    CHECK(bridge.info().presenter == -1, "presenter still attached after the surface went away");

    // A new surface brings it back
    ANativeWindow second;
    bridge.set_surface(&second);
    CHECK(wait_for([&] { return bridge.info().presenter == static_cast<int>(PresenterKind::Software); }), "no presenter on the new surface");

    bridge.set_presenter(PresenterKind::Software);
    CHECK(bridge.info().requested == 0, "requested software");
    bridge.stop();
    CHECK(bridge.info().presenter == -1, "presenter is dropped when rendering stops");
    bridge.close();
    free(window.pixels);
    free(second.pixels);
}

// Runs a bridge for a while against a guest that publishes constantly and returns how many frames were drawn
static uint64_t frames_with_limit(int fps) {
    FakeGuest guest;
    if (!guest.create()) return 0;
    guest.publish(1);
    DisplayBridge bridge;
    std::string error;
    if (!bridge.open(guest.path, &error)) return 0;
    bridge.set_presenter(PresenterKind::Software);
    bridge.set_frame_rate_limit(fps);
    bridge.start();
    ANativeWindow window;
    bridge.set_surface(&window);

    std::atomic<bool> stop{false};
    std::thread writer([&] {
        uint8_t v = 2;
        while (!stop.load()) {
            guest.publish(v++);
            std::this_thread::sleep_for(std::chrono::microseconds(300));
        }
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    stop.store(true);
    writer.join();
    const uint64_t drawn = bridge.info().frames_drawn;
    bridge.close();
    free(window.pixels);
    return drawn;
}

static void test_frame_limit() {
    printf("[bridge frame limit]\n");
    // Fake vsync fires every loop, so the test only asks that a cap clearly reduces the frames and lets some through.
    const uint64_t unlimited = frames_with_limit(0);
    const uint64_t capped = frames_with_limit(30);
    CHECK(unlimited > 40, "unlimited drew only %llu frames", static_cast<unsigned long long>(unlimited));
    CHECK(capped > 5 && capped < unlimited * 3 / 4, "capped %llu against unlimited %llu", static_cast<unsigned long long>(capped),
          static_cast<unsigned long long>(unlimited));
}

int main() {
    test_fallback_to_software();
    test_frame_limit();
    printf("\n%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
