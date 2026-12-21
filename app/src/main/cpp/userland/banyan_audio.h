#ifndef BANYAN_AUDIO_H
#define BANYAN_AUDIO_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <sys/resource.h>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>
#include <vector>

#ifdef __ANDROID__
#include <android/log.h>
#define BAUD_LOGI(...) __android_log_print(ANDROID_LOG_INFO, "BanyanAudio", __VA_ARGS__)
#else
#include <cstdio>
#define BAUD_LOGI(...) do { std::fprintf(stderr, "[BanyanAudio] " __VA_ARGS__); std::fputc('\n', stderr); } while (0)
#endif

namespace banyan::audio {

// Header sent once per audio client connection over \0banyan_audio_<sid>.
struct AudioStreamHeader {
    char magic[4];         // "BAUD"
    uint32_t sample_rate;  // e.g. 48000 or 44100
    uint32_t channels;     // 1 or 2
    uint32_t format;       // 1 = PCM_I16
};
static_assert(sizeof(AudioStreamHeader) == 16, "AudioStreamHeader must be 16 bytes");

// Minimal dynamic AAudio ABI bindings (avoids hard-linking libaaudio.so on API < 26 builds).
struct AAudioStreamBuilder;
struct AAudioStream;

struct AAudioApi {
    void* lib = nullptr;
    int32_t (*createBuilder)(AAudioStreamBuilder**) = nullptr;
    void (*setSampleRate)(AAudioStreamBuilder*, int32_t) = nullptr;
    void (*setChannelCount)(AAudioStreamBuilder*, int32_t) = nullptr;
    void (*setFormat)(AAudioStreamBuilder*, int32_t) = nullptr;
    void (*setPerformanceMode)(AAudioStreamBuilder*, int32_t) = nullptr;
    void (*setBufferCapacityInFrames)(AAudioStreamBuilder*, int32_t) = nullptr;
    int32_t (*openStream)(AAudioStreamBuilder*, AAudioStream**) = nullptr;
    int32_t (*deleteBuilder)(AAudioStreamBuilder*) = nullptr;
    int32_t (*requestStart)(AAudioStream*) = nullptr;
    int32_t (*requestStop)(AAudioStream*) = nullptr;
    int32_t (*closeStream)(AAudioStream*) = nullptr;
    int32_t (*writeStream)(AAudioStream*, const void*, int32_t, int64_t) = nullptr;

    bool load() {
        lib = dlopen("libaaudio.so", RTLD_NOW | RTLD_LOCAL);
        if (!lib) return false;
        createBuilder = reinterpret_cast<decltype(createBuilder)>(dlsym(lib, "AAudio_createStreamBuilder"));
        setSampleRate = reinterpret_cast<decltype(setSampleRate)>(dlsym(lib, "AAudioStreamBuilder_setSampleRate"));
        setChannelCount = reinterpret_cast<decltype(setChannelCount)>(dlsym(lib, "AAudioStreamBuilder_setChannelCount"));
        setFormat = reinterpret_cast<decltype(setFormat)>(dlsym(lib, "AAudioStreamBuilder_setFormat"));
        setPerformanceMode = reinterpret_cast<decltype(setPerformanceMode)>(dlsym(lib, "AAudioStreamBuilder_setPerformanceMode"));
        setBufferCapacityInFrames = reinterpret_cast<decltype(setBufferCapacityInFrames)>(dlsym(lib, "AAudioStreamBuilder_setBufferCapacityInFrames"));
        openStream = reinterpret_cast<decltype(openStream)>(dlsym(lib, "AAudioStreamBuilder_openStream"));
        deleteBuilder = reinterpret_cast<decltype(deleteBuilder)>(dlsym(lib, "AAudioStreamBuilder_delete"));
        requestStart = reinterpret_cast<decltype(requestStart)>(dlsym(lib, "AAudioStream_requestStart"));
        requestStop = reinterpret_cast<decltype(requestStop)>(dlsym(lib, "AAudioStream_requestStop"));
        closeStream = reinterpret_cast<decltype(closeStream)>(dlsym(lib, "AAudioStream_close"));
        writeStream = reinterpret_cast<decltype(writeStream)>(dlsym(lib, "AAudioStream_write"));
        return createBuilder && setSampleRate && setChannelCount && setFormat &&
               openStream && deleteBuilder && requestStart && requestStop && closeStream && writeStream;
    }
    void unload() {
        if (lib) dlclose(lib);
        lib = nullptr;
    }
};

class HostAudioServer {
public:
    bool start(const std::string& abstract_name) {
        stop();
        const int srv = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (srv < 0) return false;
        struct sockaddr_un au{};
        au.sun_family = AF_UNIX;
        au.sun_path[0] = '\0';
        const size_t n = (abstract_name.size() < sizeof(au.sun_path) - 2) ? abstract_name.size() : (sizeof(au.sun_path) - 2);
        std::memcpy(au.sun_path + 1, abstract_name.data(), n);
        const socklen_t len = static_cast<socklen_t>(offsetof(struct sockaddr_un, sun_path) + 1 + n);
        if (bind(srv, reinterpret_cast<struct sockaddr*>(&au), len) != 0 || listen(srv, 8) != 0) {
            close(srv);
            return false;
        }
        srv_fd_.store(srv);
        stop_flag_.store(false);
        worker_ = std::thread([this, srv]() { run_loop(srv); });
        BAUD_LOGI("listening on @%s", abstract_name.c_str());
        return true;
    }

    void stop() {
        stop_flag_.store(true);
        const int srv = srv_fd_.exchange(-1);
        if (srv >= 0) {
            shutdown(srv, SHUT_RDWR);
            close(srv);
        }
        if (worker_.joinable()) worker_.join();
    }

    ~HostAudioServer() { stop(); }

private:
    void handle_client(int cfd, AAudioApi api, bool has_aaudio) {
        AudioStreamHeader hdr{};
        if (recv(cfd, &hdr, sizeof(hdr), MSG_WAITALL) != sizeof(hdr) ||
            std::memcmp(hdr.magic, "BAUD", 4) != 0) {
            close(cfd);
            return;
        }
        const int32_t rate = (hdr.sample_rate >= 8000 && hdr.sample_rate <= 96000) ? static_cast<int32_t>(hdr.sample_rate) : 48000;
        const int32_t ch = (hdr.channels == 1 || hdr.channels == 2) ? static_cast<int32_t>(hdr.channels) : 2;

        setpriority(PRIO_PROCESS, 0, -8);
        AAudioStream* stream = nullptr;
        int32_t open_rc = -1;
        if (has_aaudio) {
            AAudioStreamBuilder* b = nullptr;
            if (api.createBuilder(&b) == 0 && b) {
                api.setSampleRate(b, rate);
                api.setChannelCount(b, ch);
                api.setFormat(b, 1 /* AAUDIO_FORMAT_PCM_I16 */);
                // Favor jitter-free buffer depth over ultra-low latency: guest MP3/AudioFlinger runs
                // under ARM32->ARM64 JIT, so tiny 11ms bursts underrun during UI animations/taps.
                if (api.setPerformanceMode) api.setPerformanceMode(b, 10 /* AAUDIO_PERFORMANCE_MODE_NONE */);
                if (api.setBufferCapacityInFrames) api.setBufferCapacityInFrames(b, 8192);
                open_rc = api.openStream(b, &stream);
                if (open_rc == 0 && stream) {
                    api.requestStart(stream);
                }
                api.deleteBuilder(b);
            }
        }
        BAUD_LOGI("stream opened rate=%d ch=%d aaudio=%d rc=%d", rate, ch, stream ? 1 : 0, open_rc);

        const size_t frame_bytes = static_cast<size_t>(ch) * 2u;
        std::vector<uint8_t> pcm(frame_bytes * 2048u);
        uint64_t total_frames = 0;
        uint64_t writes = 0;
        while (!stop_flag_.load()) {
            const ssize_t r = recv(cfd, pcm.data(), pcm.size(), 0);
            if (r <= 0) break;
            if (stream) {
                const int32_t frames = static_cast<int32_t>(static_cast<size_t>(r) / frame_bytes);
                if (frames > 0) {
                    const int32_t wr = api.writeStream(stream, pcm.data(), frames, 80'000'000LL /* 80ms */);
                    if (wr > 0) total_frames += static_cast<uint64_t>(wr);
                    if (++writes == 1 || (writes % 200) == 0) {
                        BAUD_LOGI("AAudio wrote %llu frames (last=%d)",
                                  static_cast<unsigned long long>(total_frames), wr);
                    }
                }
            }
        }
        if (stream) {
            api.requestStop(stream);
            api.closeStream(stream);
        }
        BAUD_LOGI("stream closed total_frames=%llu", static_cast<unsigned long long>(total_frames));
        close(cfd);
    }

    void run_loop(int srv) {
        AAudioApi api;
        const bool has_aaudio = api.load();
        BAUD_LOGI("AAudio library loaded=%d", has_aaudio ? 1 : 0);
        while (!stop_flag_.load()) {
            const int cfd = accept(srv, nullptr, nullptr);
            if (cfd < 0) {
                if (stop_flag_.load()) break;
                continue;
            }
            // Handle each AudioFlinger stream concurrently so simultaneous tracks never stall.
            std::thread([this, cfd, api, has_aaudio]() {
                handle_client(cfd, api, has_aaudio);
            }).detach();
        }
        // Keep libaaudio.so loaded for the process lifetime in case detached streams are closing.
        (void)api;
    }

    std::atomic<int> srv_fd_{-1};
    std::atomic<bool> stop_flag_{false};
    std::thread worker_;
};

}  // namespace banyan::audio

#endif  // BANYAN_AUDIO_H
