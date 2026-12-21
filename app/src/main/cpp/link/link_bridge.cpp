#include "link_bridge.h"
#include "lz4_lite.h"
#include "../utils/vine_log.h"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

namespace vine::link {

namespace {

constexpr int kPollSliceMs = 8;  // was 50ms — shorter slice reduces latency for FPS cap / keyframe requests
constexpr int kSendTimeoutMs = 5000;
constexpr size_t kMaxLogChars = 400;
constexpr size_t kMaxSendPayload = 32;

int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string errno_text(const char* what) { return std::string(what) + ": " + strerror(errno); }

}

LinkBridge::LinkBridge() = default;

LinkBridge::~LinkBridge() { stop(); }

bool LinkBridge::start(int fd, const std::string& vinefb_path, const LinkOptions& options, std::string* error) {
    auto bail = [&](const std::string& message) {
        if (fd >= 0) close(fd);
        if (error) *error = message;
        return false;
    };
    if (thread_.joinable() || fd_ >= 0) return bail("the link is already started");
    if (fd < 0) return bail("invalid file descriptor");
    struct stat st{};
    if (fstat(fd, &st) != 0 || !S_ISSOCK(st.st_mode)) return bail("the descriptor is not a socket");
    const size_t slash = vinefb_path.rfind('/');
    if (vinefb_path.empty() || vinefb_path.size() > 4000 || vinefb_path[0] != '/' || slash == std::string::npos ||
        vinefb_path.find('\0') != std::string::npos) {
        return bail("invalid framebuffer path");
    }
    const std::string dir = slash == 0 ? "/" : vinefb_path.substr(0, slash);
    if (stat(dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode) || access(dir.c_str(), W_OK) != 0) {
        return bail("the framebuffer folder is missing or not writable");
    }
    options_ = options;
    if (options_.max_width == 0 || options_.max_width > VL_MAX_DIMENSION) options_.max_width = VL_MAX_DIMENSION;
    if (options_.max_height == 0 || options_.max_height > VL_MAX_DIMENSION) options_.max_height = VL_MAX_DIMENSION;
    path_ = vinefb_path;
    fd_ = fd;
    try {
        thread_ = std::thread(&LinkBridge::run, this);
    } catch (...) {
        fd_ = -1;
        return bail("could not start the link thread");
    }
    return true;
}

void LinkBridge::stop() {
    stop_.store(true);
    if (thread_.joinable()) thread_.join();
    if (fd_ >= 0) {
        close(fd_);
        fd_ = -1;
    }
    if (fb_base_) {
        munmap(fb_base_, fb_size_);
        fb_base_ = nullptr;
    }
    if (fb_fd_ >= 0) {
        close(fb_fd_);
        fb_fd_ = -1;
    }
}

LinkInfo LinkBridge::info() const {
    LinkInfo i;
    i.connected = connected_.load();
    i.width = width_.load();
    i.height = height_.load();
    i.frames = frames_.load();
    i.bytes_in = bytes_in_.load();
    i.fps_times10 = fps10_.load();
    std::lock_guard<std::mutex> lock(error_mutex_);
    i.error = error_;
    return i;
}

void LinkBridge::set_fps(uint32_t fps) { pending_fps_.store(fps > 240 ? 240 : (int64_t)fps); }

void LinkBridge::request_keyframe() { pending_keyframe_.store(true); }

bool LinkBridge::fail(const std::string& message) {
    std::lock_guard<std::mutex> lock(error_mutex_);
    if (error_.empty()) {
        error_ = message;
        VINE_LOGW("link: %s", message.c_str());
    }
    return false;
}

void LinkBridge::run() {
    if (handshake()) {
        connected_.store(true);
        session();
    }
    if (stop_.load()) send_message(VL_BYE, nullptr, 0, true);
    connected_.store(false);
    shutdown(fd_, SHUT_RDWR);
    finished_.store(true);
}

bool LinkBridge::handshake() {
    vl_hello mine{VL_VERSION, VL_FEATURE_LZ4 | VL_FEATURE_DAMAGE, options_.max_width, options_.max_height};
    uint8_t out[VL_HELLO_SIZE];
    vl_hello_write(out, &mine);
    if (!send_message(VL_HELLO, out, sizeof(out), false)) return false;
    vl_header h;
    if (!read_message(&h, options_.handshake_timeout_ms, false)) return false;
    if (h.type != VL_HELLO) return fail("the guest did not start with a hello");
    vl_hello theirs;
    if (vl_hello_read(rx_.data(), h.length, &theirs) < 0) return fail("the guest hello is too short");
    if (theirs.version != VL_VERSION) return fail("the guest speaks an unsupported VineLink version");
    negotiated_features_ = mine.features & theirs.features;
    return true;
}

void LinkBridge::session() {
    fps_start_ms_ = now_ms();
    fps_start_frames_ = 0;
    vl_header h;
    while (!stop_.load()) {
        if (!read_message(&h, 0, true)) return;
        if (!dispatch(h, rx_.data(), h.length)) return;
    }
}

LinkBridge::Rx LinkBridge::read_full(uint8_t* dst, size_t n, int idle_ms, int stall_ms, bool service, size_t* got) {
    *got = 0;
    int64_t deadline = idle_ms > 0 ? now_ms() + idle_ms : -1;
    while (*got < n) {
        if (stop_.load()) return Rx::Stopped;
        if (service && *got == 0) {
            if (!service_pending()) return Rx::Failed;
            update_fps(now_ms());
        }
        pollfd p{fd_, POLLIN, 0};
        const int pr = poll(&p, 1, kPollSliceMs);
        if (pr < 0 && errno != EINTR) {
            fail(errno_text("poll failed"));
            return Rx::Failed;
        }
        if (pr > 0) {
            const ssize_t r = recv(fd_, dst + *got, n - *got, MSG_DONTWAIT);
            if (r > 0) {
                *got += (size_t)r;
                bytes_in_.fetch_add((uint64_t)r);
                deadline = stall_ms > 0 ? now_ms() + stall_ms : -1;
                continue;
            }
            if (r == 0) return Rx::Closed;
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                fail(errno_text("read failed"));
                return Rx::Failed;
            }
        }
        if (deadline >= 0 && now_ms() > deadline) {
            fail(*got > 0 ? "the guest stopped in the middle of a message" : "the guest did not answer in time");
            return Rx::Failed;
        }
    }
    return Rx::Ok;
}

bool LinkBridge::read_message(vl_header* h, int idle_ms, bool service) {
    uint8_t raw[VL_HEADER_SIZE];
    size_t got = 0;
    Rx rx = read_full(raw, sizeof(raw), idle_ms, options_.stall_timeout_ms, service, &got);
    if (rx == Rx::Closed) return fail(got > 0 ? "the guest closed the link in the middle of a message" : "the guest closed the link");
    if (rx != Rx::Ok) return false;
    if (vl_header_read(raw, h) < 0) return fail("the guest sent a bad VineLink header");
    if (h->length == 0) return true;
    if (rx_.size() < h->length) rx_.resize(h->length);
    rx = read_full(rx_.data(), h->length, options_.stall_timeout_ms, options_.stall_timeout_ms, false, &got);
    if (rx == Rx::Closed) return fail("the guest closed the link in the middle of a message");
    return rx == Rx::Ok;
}

bool LinkBridge::dispatch(const vl_header& h, const uint8_t* p, size_t len) {
    switch (h.type) {
        case VL_DISPLAY: return on_display(p, len);
        case VL_FRAME: return on_frame(p, len);
        case VL_PING:
            if (len < 8) return fail("a ping message is too short");
            return send_message(VL_PONG, p, 8, false);
        case VL_LOG:
            on_log(p, len);
            return true;
        case VL_BYE: return fail("the guest closed the link");
        default: return true;
    }
}

void LinkBridge::on_log(const uint8_t* p, size_t len) {
    if (len < 1) return;
    std::string text;
    for (size_t i = 1; i < len && text.size() < kMaxLogChars; ++i) text += (p[i] >= 32 && p[i] < 127) ? (char)p[i] : ' ';
    switch (p[0]) {
        case 0: VINE_LOGE("guest: %s", text.c_str()); break;
        case 1: VINE_LOGW("guest: %s", text.c_str()); break;
        case 2: VINE_LOGI("guest: %s", text.c_str()); break;
        default: VINE_LOGD("guest: %s", text.c_str()); break;
    }
}

bool LinkBridge::on_display(const uint8_t* p, size_t len) {
    vl_display d;
    if (vl_display_read(p, len, &d) < 0) return fail("the guest sent an invalid display size or format");
    if (d.width > options_.max_width || d.height > options_.max_height) return fail("the guest display is larger than allowed");
    return setup_framebuffer(d);
}

bool LinkBridge::setup_framebuffer(const vl_display& d) {
    const uint32_t bpp = vl_bytes_per_pixel(d.format);
    const uint64_t stride = (uint64_t)d.width * bpp;
    const uint64_t need = stride * d.height;
    const uint64_t total = display::kVineFbHeaderSize + need;
    if (fb_fd_ < 0) {
        fb_fd_ = open(path_.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (fb_fd_ < 0) return fail(errno_text("cannot open the framebuffer file"));
    }
    struct stat st{};
    if (fstat(fb_fd_, &st) != 0 || !S_ISREG(st.st_mode)) return fail("the framebuffer path is not a regular file");
    uint64_t size = (uint64_t)st.st_size;
    if (size < total) {
        if (ftruncate(fb_fd_, (off_t)total) != 0) return fail(errno_text("cannot resize the framebuffer file"));
        size = total;
    }
    if (!fb_base_ || fb_size_ != size) {
        void* m = mmap(nullptr, (size_t)size, PROT_READ | PROT_WRITE, MAP_SHARED, fb_fd_, 0);
        if (m == MAP_FAILED) return fail(errno_text("cannot map the framebuffer file"));
        if (fb_base_) munmap(fb_base_, fb_size_);
        fb_base_ = static_cast<uint8_t*>(m);
        fb_size_ = (size_t)size;
    }
    display::VineFbHeader* h = hdr();
    const bool same = h->magic == display::kVineFbMagic && h->version == display::kVineFbVersion && h->width == d.width &&
                      h->height == d.height && h->stride == stride && h->format == d.format &&
                      h->data_offset == display::kVineFbHeaderSize && h->capacity >= need &&
                      (uint64_t)display::kVineFbHeaderSize + h->capacity <= size;
    format_ = d.format;
    bpp_ = bpp;
    stride_ = (uint32_t)stride;
    width_.store(d.width);
    height_.store(d.height);
    have_display_ = true;
    if (same) return true;
    const uint32_t base = begin_write();
    h->magic = display::kVineFbMagic;
    h->version = display::kVineFbVersion;
    h->width = d.width;
    h->height = d.height;
    h->stride = (uint32_t)stride;
    h->format = d.format;
    h->data_offset = display::kVineFbHeaderSize;
    h->capacity = (uint32_t)(size - display::kVineFbHeaderSize);
    memset(fb_base_ + display::kVineFbHeaderSize, 0, (size_t)need);
    display::DamageRect full;
    full.x1 = d.width;
    full.y1 = d.height;
    end_write(base, full);
    return true;
}

uint32_t LinkBridge::begin_write() {
    display::VineFbHeader* h = hdr();
    const uint32_t base = __atomic_load_n(&h->frame_seq, __ATOMIC_RELAXED) & ~1u;
    __atomic_store_n(&h->frame_seq, base + 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    return base;
}

void LinkBridge::end_write(uint32_t base, const display::DamageRect& r) {
    display::VineFbHeader* h = hdr();
    display::damage_publish(fb_base_, base + 1, r);
    display::damage_publish(fb_base_, base + 2, r);
    h->frame_count = h->frame_count + 1;
    __atomic_store_n(&h->frame_seq, base + 2, __ATOMIC_RELEASE);
}

bool LinkBridge::check_frame(const uint8_t* p, size_t len, const vl_frame& f) {
    const uint32_t width = width_.load();
    const uint32_t height = height_.load();
    size_t off = VL_FRAME_SIZE;
    for (uint32_t i = 0; i < f.tile_count; ++i) {
        vl_tile t;
        if (len - off < VL_TILE_HEADER_SIZE) return fail("a frame ends inside a tile header");
        vl_tile_read(p + off, len - off, &t);
        off += VL_TILE_HEADER_SIZE;
        if (!vl_tile_valid(&t, width, height, format_, len - off)) return fail("a tile is outside the screen or has a wrong size");
        if (t.codec == VL_CODEC_LZ4 && !(negotiated_features_ & VL_FEATURE_LZ4)) return fail("the guest used lz4 without agreeing to it");
        off += t.data_len;
    }
    if (off != len) return fail("a frame has extra bytes after its last tile");
    return true;
}

bool LinkBridge::apply_tile(const vl_tile& t, const uint8_t* data) {
    const size_t row = (size_t)t.w * bpp_;
    const size_t raw = row * t.h;
    const uint8_t* src = data;
    if (t.codec == VL_CODEC_LZ4) {
        if (scratch_.size() < raw) scratch_.resize(raw);
        const int n = vl_lz4_decompress(data, t.data_len, scratch_.data(), raw);
        if (n < 0 || (size_t)n != raw) return fail("a compressed tile does not match its rectangle");
        src = scratch_.data();
    }
    uint8_t* dst = fb_base_ + display::kVineFbHeaderSize + (size_t)t.y * stride_ + (size_t)t.x * bpp_;
    if (row == stride_) {
        memcpy(dst, src, raw);
    } else {
        for (uint32_t y = 0; y < t.h; ++y) memcpy(dst + (size_t)y * stride_, src + (size_t)y * row, row);
    }
    return true;
}

bool LinkBridge::on_frame(const uint8_t* p, size_t len) {
    vl_frame f;
    if (vl_frame_read(p, len, &f) < 0) return fail("the guest sent an invalid frame message");
    if (!have_display_) return fail("a frame arrived before the display size");
    if (!check_frame(p, len, f)) return false;
    uint32_t base = 0;
    display::DamageRect damage;
    if (f.tile_count > 0) base = begin_write();
    size_t off = VL_FRAME_SIZE;
    bool ok = true;
    for (uint32_t i = 0; i < f.tile_count && ok; ++i) {
        vl_tile t;
        vl_tile_read(p + off, len - off, &t);
        off += VL_TILE_HEADER_SIZE;
        ok = apply_tile(t, p + off);
        display::DamageRect r;
        r.x0 = t.x;
        r.y0 = t.y;
        r.x1 = (uint32_t)t.x + t.w;
        r.y1 = (uint32_t)t.y + t.h;
        if (ok) damage.unite(r);
        off += t.data_len;
    }
    if (f.tile_count > 0) end_write(base, damage);
    if (!ok) return false;
    frames_.fetch_add(1);
    update_fps(now_ms());
    uint8_t ack[4];
    vl_put32(ack, f.frame_id);
    return send_message(VL_ACK, ack, sizeof(ack), false);
}

bool LinkBridge::send_message(uint8_t type, const uint8_t* payload, size_t len, bool best_effort) {
    uint8_t buf[VL_HEADER_SIZE + kMaxSendPayload];
    if (len > kMaxSendPayload) return false;
    vl_header_write(buf, type, 0, (uint32_t)len, tx_seq_++);
    if (len > 0) memcpy(buf + VL_HEADER_SIZE, payload, len);
    const size_t total = VL_HEADER_SIZE + len;
    const int64_t deadline = now_ms() + kSendTimeoutMs;
    size_t sent = 0;
    while (sent < total) {
        const ssize_t r = send(fd_, buf + sent, total - sent, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (r > 0) {
            sent += (size_t)r;
            continue;
        }
        if (r < 0 && errno == EINTR) continue;
        if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            if (best_effort || stop_.load() || now_ms() > deadline) break;
            pollfd p{fd_, POLLOUT, 0};
            poll(&p, 1, kPollSliceMs);
            continue;
        }
        break;
    }
    if (sent == total) return true;
    if (!best_effort && !stop_.load()) fail(errno == EAGAIN || errno == EWOULDBLOCK ? "the guest stopped reading" : errno_text("write failed"));
    return false;
}

bool LinkBridge::service_pending() {
    const int64_t fps = pending_fps_.exchange(-1);
    if (fps >= 0) {
        uint8_t b[4];
        vl_put32(b, (uint32_t)fps);
        if (!send_message(VL_SET_FPS, b, sizeof(b), false)) return false;
    }
    if (pending_keyframe_.exchange(false)) {
        if (!send_message(VL_KEYFRAME_REQ, nullptr, 0, false)) return false;
    }
    return true;
}

void LinkBridge::update_fps(int64_t now) {
    const int64_t elapsed = now - fps_start_ms_;
    if (elapsed < 1000) return;
    const uint64_t frames = frames_.load();
    fps10_.store((uint32_t)((frames - fps_start_frames_) * 10000 / (uint64_t)elapsed));
    fps_start_ms_ = now;
    fps_start_frames_ = frames;
}

}
