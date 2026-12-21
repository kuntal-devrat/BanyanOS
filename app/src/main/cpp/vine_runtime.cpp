// JNI side of the app process: device probing, the display bridge, the VineLink bridge and the Vulkan probe.

#include <jni.h>
#include <unistd.h>
#include <android/native_window.h>
#include <android/log.h>
#include <android/native_window_jni.h>

#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

#include "diagnostics/host_probe.h"
#include "display/display_bridge.h"
#include "display/vulkan_probe.h"
#include "link/link_bridge.h"
#include "userland/banyan_audio.h"
#include "userland/banyan_gpu_server.h"
#include "userland/banyan_input.h"
#include "utils/vine_log.h"
#include "utils/vine_utils.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>

namespace {

std::mutex g_mutex;
std::unordered_map<jlong, std::unique_ptr<vine::display::DisplayBridge>> g_displays;
jlong g_next_display = 1;
std::unordered_map<jlong, std::unique_ptr<vine::link::LinkBridge>> g_links;
jlong g_next_link = 1;
std::string g_link_error;
std::unique_ptr<banyan::audio::HostAudioServer> g_banyan_audio;
std::unique_ptr<banyan::gpu::HostGpuServer> g_banyan_gpu;

std::string j2s(JNIEnv* env, jstring js) {
    if (!js) return {};
    const char* c = env->GetStringUTFChars(js, nullptr);
    std::string s(c ? c : "");
    if (c) env->ReleaseStringUTFChars(js, c);
    return s;
}

jstring s2j(JNIEnv* env, const std::string& s) { return env->NewStringUTF(s.c_str()); }

template <typename Fn>
auto with_link(jlong handle, Fn fn, decltype(fn(std::declval<vine::link::LinkBridge&>())) fallback) {
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_links.find(handle);
    return it == g_links.end() ? fallback : fn(*it->second);
}

template <typename Fn>
auto with_display(jlong handle, Fn fn, decltype(fn(std::declval<vine::display::DisplayBridge&>())) fallback) {
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_displays.find(handle);
    return it == g_displays.end() ? fallback : fn(*it->second);
}

}

extern "C" {

JNIEXPORT jstring JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_getRuntimeVersion(JNIEnv* env, jobject) {
    return s2j(env, "BanyanRuntime/0.4.0 (C++17)");
}

JNIEXPORT jboolean JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_hostSupportsAArch32(JNIEnv*, jobject) {
    return vine::host_supports_aarch32() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_probeHost(JNIEnv* env, jobject) {
    return s2j(env, vine::diagnostics::capabilities_to_text(vine::diagnostics::probe_host()));
}

JNIEXPORT jboolean JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_verifyTranslator(JNIEnv* env, jobject, jstring j_path) {
    const std::string path = j2s(env, j_path);
    return (!path.empty() && access(path.c_str(), X_OK) == 0) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jlong JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_openDisplay(JNIEnv* env, jobject, jstring j_path) {
    auto display = std::make_unique<vine::display::DisplayBridge>();
    std::string error;
    if (!display->open(j2s(env, j_path), &error)) {
        VINE_LOGW("openDisplay: %s", error.c_str());
        return 0;
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    const jlong handle = g_next_display++;
    g_displays[handle] = std::move(display);
    return handle;
}

JNIEXPORT void JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_closeDisplay(JNIEnv*, jobject, jlong handle) {
    std::unique_ptr<vine::display::DisplayBridge> doomed;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto it = g_displays.find(handle);
        if (it == g_displays.end()) return;
        doomed = std::move(it->second);
        g_displays.erase(it);
    }
    doomed->close();
}

JNIEXPORT void JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_attachSurface(JNIEnv* env, jobject, jlong handle, jobject surface) {
    ANativeWindow* window = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
    with_display(handle, [&](vine::display::DisplayBridge& d) { d.set_surface(window); return 0; }, 0);
    if (window) ANativeWindow_release(window);
}

JNIEXPORT void JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_detachSurface(JNIEnv*, jobject, jlong handle) {
    with_display(handle, [](vine::display::DisplayBridge& d) { d.set_surface(nullptr); return 0; }, 0);
}

JNIEXPORT void JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_setFrameRateLimit(JNIEnv*, jobject, jlong handle, jint fps) {
    with_display(handle, [fps](vine::display::DisplayBridge& d) { d.set_frame_rate_limit(fps); return 0; }, 0);
}

// Kind numbers match GpuBackend.hostPresenter in Kotlin: 0 software, 1 OpenGL ES, 2 Vulkan
JNIEXPORT void JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_setDisplayBackend(JNIEnv*, jobject, jlong handle, jint kind) {
    const auto presenter = vine::display::presenter_kind_from_int(kind);
    with_display(handle, [presenter](vine::display::DisplayBridge& d) { d.set_presenter(presenter); return 0; }, 0);
}

JNIEXPORT jstring JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_displayNote(JNIEnv* env, jobject, jlong handle) {
    return s2j(env, with_display(handle, [](vine::display::DisplayBridge& d) { return d.presenter_note(); }, std::string()));
}

// "usable|apiVersion|gpuName|note", the fields never contain a pipe
JNIEXPORT jstring JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_probeVulkan(JNIEnv* env, jobject) {
    auto clean = [](std::string text) {
        for (auto& c : text) {
            if (c == '|' || c == '\n') c = ' ';
        }
        return text;
    };
    const auto probe = vine::display::probe_vulkan();
    const std::string version = probe.usable ? vine::display::vulkan_version_text(probe.api_version) : std::string();
    return s2j(env, std::string(probe.usable ? "1" : "0") + "|" + version + "|" + clean(probe.device) + "|" + clean(probe.note));
}

JNIEXPORT jboolean JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_startRendering(JNIEnv*, jobject, jlong handle) {
    return with_display(handle, [](vine::display::DisplayBridge& d) { return d.start(); }, false) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_stopRendering(JNIEnv*, jobject, jlong handle) {
    with_display(handle, [](vine::display::DisplayBridge& d) { d.stop(); return 0; }, 0);
}

JNIEXPORT jlongArray JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_displayInfo(JNIEnv* env, jobject, jlong handle) {
    jlong out[8] = {0, 0, 0, 0, 0, 0, -1, 1};
    with_display(handle, [&](vine::display::DisplayBridge& d) {
        const auto i = d.info();
        out[0] = i.open ? 1 : 0;
        out[1] = i.rendering ? 1 : 0;
        out[2] = i.width;
        out[3] = i.height;
        out[4] = i.guest_frames;
        out[5] = (jlong)i.frames_drawn;
        out[6] = i.presenter;
        out[7] = i.requested;
        return 0;
    }, 0);
    jlongArray arr = env->NewLongArray(8);
    env->SetLongArrayRegion(arr, 0, 8, out);
    return arr;
}

JNIEXPORT jlong JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_openLink(JNIEnv* env, jobject, jint fd, jstring j_fb, jint max_w, jint max_h) {
    auto bridge = std::make_unique<vine::link::LinkBridge>();
    vine::link::LinkOptions options;
    if (max_w > 0) options.max_width = static_cast<uint32_t>(max_w);
    if (max_h > 0) options.max_height = static_cast<uint32_t>(max_h);
    std::string error;
    const bool ok = bridge->start(fd, j2s(env, j_fb), options, &error);
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!ok) {
        g_link_error = error;
        return 0;
    }
    const jlong handle = g_next_link++;
    g_links[handle] = std::move(bridge);
    g_link_error.clear();
    return handle;
}

JNIEXPORT void JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_closeLink(JNIEnv*, jobject, jlong handle) {
    std::unique_ptr<vine::link::LinkBridge> doomed;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto it = g_links.find(handle);
        if (it == g_links.end()) return;
        doomed = std::move(it->second);
        g_links.erase(it);
    }
    doomed->stop();
}

// "connected|width|height|frames|bytesIn|fpsTimes10|error", the error never contains a pipe
JNIEXPORT jstring JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_linkInfo(JNIEnv* env, jobject, jlong handle) {
    std::string out = "0|0|0|0|0|0|closed";
    with_link(handle, [&](vine::link::LinkBridge& b) {
        auto i = b.info();
        for (auto& c : i.error) {
            if (c == '|' || c == '\n') c = ' ';
        }
        out = std::string(i.connected ? "1" : "0") + "|" + std::to_string(i.width) + "|" + std::to_string(i.height) + "|" +
              std::to_string(i.frames) + "|" + std::to_string(i.bytes_in) + "|" + std::to_string(i.fps_times10) + "|" + i.error;
        return 0;
    }, 0);
    return s2j(env, out);
}

JNIEXPORT void JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_linkSetFps(JNIEnv*, jobject, jlong handle, jint fps) {
    with_link(handle, [&](vine::link::LinkBridge& b) { b.set_fps(static_cast<uint32_t>(fps < 0 ? 0 : fps)); return 0; }, 0);
}

JNIEXPORT void JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_linkRequestKeyframe(JNIEnv*, jobject, jlong handle) {
    with_link(handle, [&](vine::link::LinkBridge& b) { b.request_keyframe(); return 0; }, 0);
}

JNIEXPORT jstring JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_linkLastError(JNIEnv* env, jobject) {
    std::lock_guard<std::mutex> lock(g_mutex);
    return s2j(env, g_link_error);
}

JNIEXPORT jboolean JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_startBanyanAudio(JNIEnv* env, jobject, jstring j_session_id) {
    const std::string sid = j2s(env, j_session_id);
    if (sid.empty()) return JNI_FALSE;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_banyan_audio) g_banyan_audio = std::make_unique<banyan::audio::HostAudioServer>();
    return g_banyan_audio->start("banyan_audio_" + sid) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_stopBanyanAudio(JNIEnv*, jobject) {
    std::unique_ptr<banyan::audio::HostAudioServer> doomed;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        doomed = std::move(g_banyan_audio);
    }
    if (doomed) doomed->stop();
}

JNIEXPORT jboolean JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_startBanyanGpu(JNIEnv* env, jobject, jstring j_session_id) {
    const std::string sid = j2s(env, j_session_id);
    if (sid.empty()) return JNI_FALSE;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_banyan_gpu) g_banyan_gpu = std::make_unique<banyan::gpu::HostGpuServer>();
    return g_banyan_gpu->start("banyan_gpu_" + sid) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_stopBanyanGpu(JNIEnv*, jobject) {
    std::unique_ptr<banyan::gpu::HostGpuServer> doomed;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        doomed = std::move(g_banyan_gpu);
    }
    if (doomed) doomed->stop();
}

JNIEXPORT void JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_attachBanyanGpuSurface(JNIEnv* env, jobject, jobject j_surface) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_banyan_gpu) g_banyan_gpu = std::make_unique<banyan::gpu::HostGpuServer>();
    if (!j_surface) {
        g_banyan_gpu->release_presenter();
        return;
    }
    ANativeWindow* win = ANativeWindow_fromSurface(env, j_surface);
    g_banyan_gpu->set_native_window(win);
    if (win) ANativeWindow_release(win);  // set_native_window acquires its own ref
}

JNIEXPORT jboolean JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_presentBanyanRgbaGpu(JNIEnv* env, jobject, jstring j_path, jint width, jint height) {
    const std::string path = j2s(env, j_path);
    if (path.empty() || width <= 0 || height <= 0) return JNI_FALSE;
    const size_t expected = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;

    static std::mutex s_fb_mu;
    static std::string s_fb_path;
    static dev_t s_fb_dev = 0;
    static ino_t s_fb_ino = 0;
    static off_t s_fb_mtime = 0;
    static void* s_fb_map = nullptr;
    static size_t s_fb_len = 0;

    void* map = nullptr;
    {
        std::lock_guard<std::mutex> fblk(s_fb_mu);
        // Re-stat so a recreated/replaced framebuffer file is not served from a stale mapping.
        struct stat cur{};
        const bool stat_ok = stat(path.c_str(), &cur) == 0;
        const bool same_file = s_fb_map && s_fb_path == path && stat_ok && s_fb_dev == cur.st_dev &&
                               s_fb_ino == cur.st_ino && s_fb_mtime == cur.st_mtime &&
                               s_fb_len >= expected;
        if (!same_file) {
            if (s_fb_map) {
                munmap(s_fb_map, s_fb_len);
                s_fb_map = nullptr;
                s_fb_len = 0;
            }
            const int fd = open(path.c_str(), O_RDONLY);
            if (fd < 0) return JNI_FALSE;
            struct stat st{};
            if (fstat(fd, &st) != 0 || static_cast<size_t>(st.st_size) < expected) {
                close(fd);
                return JNI_FALSE;
            }
            void* m = mmap(nullptr, expected, PROT_READ, MAP_SHARED, fd, 0);
            close(fd);
            if (m == MAP_FAILED) return JNI_FALSE;
            s_fb_map = m;
            s_fb_len = expected;
            s_fb_path = path;
            s_fb_dev = st.st_dev;
            s_fb_ino = st.st_ino;
            s_fb_mtime = st.st_mtime;
        }
        map = s_fb_map;
    }

    bool ok = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_banyan_gpu) {
            ok = g_banyan_gpu->present_rgba_on_gpu(static_cast<const uint8_t*>(map),
                                                   static_cast<uint32_t>(width),
                                                   static_cast<uint32_t>(height));
        }
    }
    return ok ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_isBanyanGpuActive(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lock(g_mutex);
    return (g_banyan_gpu && g_banyan_gpu->is_hw_surface_active()) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_probeBanyanGpu(JNIEnv* env, jobject) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_banyan_gpu) g_banyan_gpu = std::make_unique<banyan::gpu::HostGpuServer>();
    return s2j(env, g_banyan_gpu->probe_summary());
}

JNIEXPORT jboolean JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_sendBanyanTouch(JNIEnv* env, jobject, jstring j_session_id,
                                                                 jint slot, jint x, jint y) {
    const std::string sid = j2s(env, j_session_id);
    if (sid.empty()) return JNI_FALSE;
    banyan::input::HostInputMsg msg{1u, slot, x, y};
    const bool ok = banyan::input::send_host_msg("banyan_input_" + sid, msg);
    static int s_tlog = 0;
    if (s_tlog < 10) {
        __android_log_print(ANDROID_LOG_INFO, "BanyanInput", "touch sid=%s slot=%d (%d,%d) ok=%d",
                            sid.c_str(), slot, x, y, ok ? 1 : 0);
        ++s_tlog;
    }
    return ok ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_hexadecinull_vineos_native_VineRuntime_sendBanyanKey(JNIEnv* env, jobject, jstring j_session_id,
                                                               jint keycode, jboolean pressed) {
    const std::string sid = j2s(env, j_session_id);
    if (sid.empty()) return JNI_FALSE;
    banyan::input::HostInputMsg msg{2u, keycode, pressed ? 1 : 0, 0};
    const bool ok = banyan::input::send_host_msg("banyan_input_" + sid, msg);
    __android_log_print(ANDROID_LOG_INFO, "BanyanInput", "key sid=%s code=%d down=%d ok=%d",
                        sid.c_str(), keycode, pressed ? 1 : 0, ok ? 1 : 0);
    return ok ? JNI_TRUE : JNI_FALSE;
}

}
