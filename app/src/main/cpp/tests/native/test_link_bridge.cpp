#include "../../link/link_bridge.h"
#include "../../link/lz4_lite.h"
#include "../../display/vinefb_reader.h"

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace vine;
using namespace vine::link;

namespace {

int failures = 0;
int checks = 0;
std::string dir;

void check(bool ok, const char* fmt, ...) {
    ++checks;
    if (ok) return;
    ++failures;
    va_list ap;
    va_start(ap, fmt);
    std::printf("  FAIL ");
    std::vprintf(fmt, ap);
    std::printf("\n");
    va_end(ap);
}

int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

template <typename F>
bool wait_for(F f, int ms = 3000) {
    const int64_t end = now_ms() + ms;
    while (now_ms() < end) {
        if (f()) return true;
        usleep(1000);
    }
    return f();
}

uint32_t rng_state = 987654321u;
uint32_t rnd() {
    rng_state = rng_state * 1664525u + 1013904223u;
    return rng_state >> 8;
}

struct Msg {
    vl_header h{};
    std::vector<uint8_t> p;
};

// The fake guest: the other end of the socketpair.
struct Guest {
    int fd = -1;
    uint32_t seq = 0;

    bool raw(const uint8_t* data, size_t n) const {
        size_t sent = 0;
        while (sent < n) {
            const ssize_t r = send(fd, data + sent, n - sent, MSG_NOSIGNAL);
            if (r <= 0) return false;
            sent += (size_t)r;
        }
        return true;
    }
    bool send_msg(uint8_t type, const std::vector<uint8_t>& payload) {
        uint8_t hdr[VL_HEADER_SIZE];
        vl_header_write(hdr, type, 0, (uint32_t)payload.size(), seq++);
        return raw(hdr, sizeof(hdr)) && (payload.empty() || raw(payload.data(), payload.size()));
    }
    bool recv_exact(uint8_t* dst, size_t n, int ms) const {
        size_t got = 0;
        const int64_t end = now_ms() + ms;
        while (got < n) {
            const int64_t left = end - now_ms();
            if (left <= 0) return false;
            pollfd p{fd, POLLIN, 0};
            if (poll(&p, 1, (int)left) <= 0) continue;
            const ssize_t r = recv(fd, dst + got, n - got, 0);
            if (r <= 0) return false;
            got += (size_t)r;
        }
        return true;
    }
    bool recv_msg(Msg* m, int ms = 3000) const {
        uint8_t hdr[VL_HEADER_SIZE];
        if (!recv_exact(hdr, sizeof(hdr), ms) || vl_header_read(hdr, &m->h) < 0) return false;
        m->p.resize(m->h.length);
        return m->h.length == 0 || recv_exact(m->p.data(), m->h.length, ms);
    }
    bool hello(uint32_t features = VL_FEATURE_LZ4 | VL_FEATURE_DAMAGE, uint32_t version = VL_VERSION) {
        Msg m;
        if (!recv_msg(&m) || m.h.type != VL_HELLO) return false;
        std::vector<uint8_t> out(VL_HELLO_SIZE);
        vl_hello h{version, features, 4096, 4096};
        vl_hello_write(out.data(), &h);
        return send_msg(VL_HELLO, out);
    }
    bool display(uint32_t w, uint32_t h, uint32_t fmt = VL_FMT_RGBA_8888) {
        std::vector<uint8_t> out(VL_DISPLAY_SIZE);
        vl_display d{w, h, fmt, 320, 60};
        vl_display_write(out.data(), &d);
        return send_msg(VL_DISPLAY, out);
    }
    bool ping(uint64_t token) {
        std::vector<uint8_t> out(8);
        vl_put64(out.data(), token);
        return send_msg(VL_PING, out);
    }
    void close_now() {
        if (fd >= 0) close(fd);
        fd = -1;
    }
};

struct TileSpec {
    uint16_t x, y, w, h;
    uint8_t codec;
    std::vector<uint8_t> data;
};

std::vector<uint8_t> pattern(size_t n, uint8_t seed) {
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; ++i) v[i] = (uint8_t)(seed + (i * 7) / 3 + (i >> 9));
    return v;
}

TileSpec raw_tile(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint32_t bpp, uint8_t seed) {
    return TileSpec{x, y, w, h, VL_CODEC_RAW, pattern((size_t)w * h * bpp, seed)};
}

TileSpec lz4_tile(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint32_t bpp, const std::vector<uint8_t>& pixels) {
    std::vector<uint32_t> table(VL_LZ4_HASH_ENTRIES);
    std::vector<uint8_t> out(vl_lz4_bound(pixels.size()));
    const size_t n = vl_lz4_compress(pixels.data(), pixels.size(), out.data(), out.size(), table.data());
    out.resize(n);
    (void)bpp;
    return TileSpec{x, y, w, h, VL_CODEC_LZ4, out};
}

std::vector<uint8_t> frame_payload(uint32_t frame_id, const std::vector<TileSpec>& tiles, uint32_t tile_count_override = 0xffffffffu) {
    std::vector<uint8_t> out(VL_FRAME_SIZE);
    vl_frame f{frame_id, tile_count_override == 0xffffffffu ? (uint32_t)tiles.size() : tile_count_override, 0};
    vl_frame_write(out.data(), &f);
    for (const TileSpec& t : tiles) {
        uint8_t th[VL_TILE_HEADER_SIZE];
        vl_tile tile{t.x, t.y, t.w, t.h, t.codec, (uint32_t)t.data.size()};
        vl_tile_write(th, &tile);
        out.insert(out.end(), th, th + sizeof(th));
        out.insert(out.end(), t.data.begin(), t.data.end());
    }
    return out;
}

struct Rig {
    LinkBridge bridge;
    Guest guest;
    std::string fb;
    bool started = false;

    explicit Rig(const std::string& name, LinkOptions opt = LinkOptions()) {
        fb = dir + "/" + name + ".fb";
        int sv[2];
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) std::abort();
        guest.fd = sv[1];
        std::string error;
        started = bridge.start(sv[0], fb, opt, &error);
        check(started, "start failed: %s", error.c_str());
    }
    ~Rig() {
        bridge.stop();
        guest.close_now();
    }
    bool connect(uint32_t features = VL_FEATURE_LZ4 | VL_FEATURE_DAMAGE) { return guest.hello(features) && wait_for([&] { return bridge.info().connected; }); }
    bool ack(uint32_t id) {
        Msg m;
        return guest.recv_msg(&m) && m.h.type == VL_ACK && m.p.size() == 4 && vl_get32(m.p.data()) == id;
    }
    bool ended() { return wait_for([&] { return bridge.finished(); }, 4000); }
};

std::vector<uint8_t> read_file(const std::string& path) {
    std::vector<uint8_t> v;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return v;
    uint8_t buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) v.insert(v.end(), buf, buf + n);
    std::fclose(f);
    return v;
}

const display::VineFbHeader* header_of(const std::vector<uint8_t>& file) {
    return file.size() >= sizeof(display::VineFbHeader) ? reinterpret_cast<const display::VineFbHeader*>(file.data()) : nullptr;
}

bool pixels_equal(const std::vector<uint8_t>& file, uint32_t stride, uint32_t bpp, const TileSpec& t, const std::vector<uint8_t>& expect) {
    for (uint32_t y = 0; y < t.h; ++y) {
        const size_t off = display::kVineFbHeaderSize + (size_t)(t.y + y) * stride + (size_t)t.x * bpp;
        if (off + (size_t)t.w * bpp > file.size()) return false;
        if (memcmp(file.data() + off, expect.data() + (size_t)y * t.w * bpp, (size_t)t.w * bpp) != 0) return false;
    }
    return true;
}

void test_handshake_and_frames() {
    std::printf("handshake, full frame, partial tiles, lz4\n");
    LinkOptions opt;
    opt.max_width = 1000;
    opt.max_height = 800;
    Rig r("basic", opt);
    Msg m;
    check(r.guest.recv_msg(&m) && m.h.type == VL_HELLO, "bridge sends hello first");
    vl_hello theirs{};
    check(vl_hello_read(m.p.data(), m.p.size(), &theirs) == 0 && theirs.version == VL_VERSION, "hello version");
    check(theirs.features == (VL_FEATURE_LZ4 | VL_FEATURE_DAMAGE), "hello features %u", theirs.features);
    check(theirs.max_width == 1000 && theirs.max_height == 800, "hello limits %u %u", theirs.max_width, theirs.max_height);
    std::vector<uint8_t> hello(VL_HELLO_SIZE);
    vl_hello mine{VL_VERSION, VL_FEATURE_LZ4 | VL_FEATURE_DAMAGE, 2000, 2000};
    vl_hello_write(hello.data(), &mine);
    check(r.guest.send_msg(VL_HELLO, hello), "guest hello");
    check(wait_for([&] { return r.bridge.info().connected; }), "connected after guest hello");

    check(r.guest.display(64, 48), "display sent");
    check(wait_for([&] { return r.bridge.info().width == 64; }), "display applied");
    auto file = read_file(r.fb);
    const display::VineFbHeader* h = header_of(file);
    check(h && h->magic == display::kVineFbMagic && h->version == display::kVineFbVersion, "vinefb magic and version");
    check(h && h->width == 64 && h->height == 48 && h->stride == 256 && h->format == 0, "vinefb geometry");
    check(h && h->data_offset == display::kVineFbHeaderSize && h->capacity >= 64u * 48 * 4, "vinefb offsets");
    const uint32_t seq_after_display = h ? h->frame_seq : 1;
    check((seq_after_display & 1u) == 0 && seq_after_display >= 2, "even seq after display %u", seq_after_display);

    TileSpec full = raw_tile(0, 0, 64, 48, 4, 11);
    check(r.guest.send_msg(VL_FRAME, frame_payload(100, {full})), "full frame sent");
    check(r.ack(100), "ack for the full frame");
    file = read_file(r.fb);
    h = header_of(file);
    check(h && (h->frame_seq & 1u) == 0 && h->frame_seq == seq_after_display + 2, "seq advances by two: %u", h ? h->frame_seq : 0);
    check(h && h->frame_count >= 2, "frame_count counts frames");
    check(pixels_equal(file, 256, 4, full, full.data), "full frame pixels");
    display::DamageRect dmg;
    check(h && display::damage_since(file.data(), seq_after_display, h->frame_seq, &dmg) && dmg.x0 == 0 && dmg.y0 == 0 && dmg.x1 == 64 && dmg.y1 == 48,
          "damage covers the full frame");

    display::VineFbReader reader;
    std::string error;
    check(reader.open(r.fb, &error), "reader opens the file: %s", error.c_str());
    std::vector<uint8_t> out(64 * 48 * 4);
    display::FrameInfo info;
    check(reader.copy_frame(out.data(), 256, 48, &info) && info.width == 64 && info.height == 48, "reader copies the frame");
    check(out[0] == full.data[0] && out[1] == full.data[1] && out[2] == full.data[2], "reader sees the first pixel");
    reader.close();

    const uint32_t before = h ? h->frame_seq : 0;
    TileSpec a = raw_tile(5, 7, 10, 3, 4, 90);
    TileSpec b = lz4_tile(40, 30, 20, 10, 4, pattern(20 * 10 * 4, 3));
    check(r.guest.send_msg(VL_FRAME, frame_payload(101, {a, b})), "partial frame sent");
    check(r.ack(101), "ack for the partial frame");
    file = read_file(r.fb);
    h = header_of(file);
    std::vector<uint8_t> b_pixels = pattern(20 * 10 * 4, 3);
    check(pixels_equal(file, 256, 4, a, a.data), "raw partial tile");
    check(pixels_equal(file, 256, 4, b, b_pixels), "lz4 partial tile");
    TileSpec untouched = full;
    untouched.x = 0;
    untouched.y = 20;
    untouched.w = 4;
    untouched.h = 4;
    std::vector<uint8_t> expect(4 * 4 * 4);
    for (int y = 0; y < 4; ++y) memcpy(expect.data() + y * 16, full.data.data() + ((size_t)(20 + y) * 64) * 4, 16);
    check(pixels_equal(file, 256, 4, untouched, expect), "pixels outside the tiles stay");
    check(h && display::damage_since(file.data(), before, h->frame_seq, &dmg) && dmg.x0 == 5 && dmg.y0 == 7 && dmg.x1 == 60 && dmg.y1 == 40,
          "damage is the union of the tiles: %u %u %u %u", dmg.x0, dmg.y0, dmg.x1, dmg.y1);

    const uint32_t seq = h ? h->frame_seq : 0;
    check(r.guest.send_msg(VL_FRAME, frame_payload(102, {})), "empty frame sent");
    check(r.ack(102), "an empty frame is still acknowledged");
    file = read_file(r.fb);
    h = header_of(file);
    check(h && h->frame_seq == seq, "an empty frame does not touch the sequence");
    LinkInfo li = r.bridge.info();
    check(li.frames == 3 && li.bytes_in > 0 && li.error.empty(), "stats frames %llu error '%s'", (unsigned long long)li.frames, li.error.c_str());
}

void test_geometry_and_formats() {
    std::printf("geometry change, same geometry, rgb565\n");
    Rig r("geometry");
    check(r.connect(), "connect");
    check(r.guest.display(64, 48), "display 1");
    TileSpec t = raw_tile(0, 0, 64, 48, 4, 5);
    check(r.guest.send_msg(VL_FRAME, frame_payload(1, {t})) && r.ack(1), "frame on 64x48");
    auto file = read_file(r.fb);
    const uint32_t seq = header_of(file)->frame_seq;
    check(r.guest.display(64, 48), "same display again");
    check(r.guest.ping(1) && [&] { Msg m; return r.guest.recv_msg(&m) && m.h.type == VL_PONG; }(), "ping round trip");
    file = read_file(r.fb);
    check(header_of(file)->frame_seq == seq && pixels_equal(file, 256, 4, t, t.data), "identical geometry keeps the file as it is");

    check(r.guest.display(128, 96), "bigger display");
    check(wait_for([&] { return r.bridge.info().width == 128; }), "bigger display applied");
    file = read_file(r.fb);
    const display::VineFbHeader* h = header_of(file);
    check(h && h->width == 128 && h->height == 96 && h->stride == 512, "geometry after growing");
    check(h && (h->frame_seq & 1u) == 0 && h->frame_seq > seq, "sequence moves on after a geometry change");
    check(file.size() >= display::kVineFbHeaderSize + 512u * 96, "file grew to %zu", file.size());
    TileSpec big = raw_tile(100, 80, 28, 16, 4, 1);
    check(r.guest.send_msg(VL_FRAME, frame_payload(2, {big})) && r.ack(2), "frame on 128x96");
    file = read_file(r.fb);
    check(pixels_equal(file, 512, 4, big, big.data), "tile at the bottom right corner");

    check(r.guest.display(32, 24, VL_FMT_RGB_565), "smaller 565 display");
    check(wait_for([&] { return r.bridge.info().width == 32; }), "565 display applied");
    TileSpec s = raw_tile(0, 0, 32, 24, 2, 9);
    check(r.guest.send_msg(VL_FRAME, frame_payload(3, {s})) && r.ack(3), "565 frame");
    file = read_file(r.fb);
    h = header_of(file);
    check(h && h->stride == 64 && h->format == 2 && h->width == 32, "565 header");
    check(pixels_equal(file, 64, 2, s, s.data), "565 pixels");
    check(r.guest.display(100, 60, VL_FMT_BGRA_8888), "bgra display");
    TileSpec edge = raw_tile(90, 55, 10, 5, 4, 2);
    check(wait_for([&] { return r.bridge.info().width == 100; }) && r.guest.send_msg(VL_FRAME, frame_payload(4, {edge})) && r.ack(4), "bgra edge tile");
    check(r.bridge.info().error.empty(), "no error after all that");
}

void test_existing_file() {
    std::printf("existing matching file is kept\n");
    const std::string path = dir + "/existing.fb";
    {
        LinkBridge first;
        std::string error;
        int sv[2];
        socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
        Guest g{sv[1], 0};
        check(first.start(sv[0], path, LinkOptions(), &error), "first start");
        check(g.hello() && g.display(40, 30), "first handshake");
        TileSpec t = raw_tile(0, 0, 40, 30, 4, 77);
        Msg m;
        check(g.send_msg(VL_FRAME, frame_payload(1, {t})) && g.recv_msg(&m) && m.h.type == VL_ACK, "first frame");
        first.stop();
        g.close_now();
    }
    auto before = read_file(path);
    LinkBridge second;
    std::string error;
    int sv[2];
    socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
    Guest g{sv[1], 0};
    check(second.start(sv[0], path, LinkOptions(), &error), "second start");
    check(g.hello() && g.display(40, 30), "second handshake");
    check(wait_for([&] { return second.info().width == 40; }), "second display");
    auto after = read_file(path);
    check(before == after, "matching geometry leaves the file untouched");
    second.stop();
    g.close_now();
}

void test_ack_pacing_ping_and_controls() {
    std::printf("ack pacing, ping, fps and keyframe requests, log, stop\n");
    Rig r("pacing");
    check(r.connect() && r.guest.display(32, 32), "connect");
    const int n = 60;
    bool sent = true;
    for (int i = 0; i < n; ++i) sent = sent && r.guest.send_msg(VL_FRAME, frame_payload(1000 + (uint32_t)i, {raw_tile(0, (uint16_t)(i % 30), 32, 2, 4, (uint8_t)i)}));
    check(sent, "burst of frames sent");
    bool in_order = true;
    for (int i = 0; i < n; ++i) in_order = in_order && r.ack(1000 + (uint32_t)i);
    check(in_order, "one ack per frame, in order");
    check(r.bridge.info().frames == (uint64_t)n, "frames counted: %llu", (unsigned long long)r.bridge.info().frames);

    check(r.guest.ping(0x1122334455667788ull), "ping sent");
    Msg m;
    check(r.guest.recv_msg(&m) && m.h.type == VL_PONG && m.p.size() == 8 && vl_get64(m.p.data()) == 0x1122334455667788ull, "pong echoes the token");

    std::vector<uint8_t> text{2, 'h', 'e', 'l', 'l', 'o', 0x01, 0xff};
    check(r.guest.send_msg(VL_LOG, text) && r.guest.send_msg(VL_LOG, {}) && r.guest.send_msg(99, {1, 2, 3}), "log and unknown messages sent");
    check(r.guest.ping(5) && r.guest.recv_msg(&m) && m.h.type == VL_PONG && !r.bridge.finished(), "link survives log and unknown messages");

    r.bridge.set_fps(30);
    r.bridge.request_keyframe();
    bool got_fps = false, got_key = false;
    for (int i = 0; i < 2 && r.guest.recv_msg(&m, 1500); ++i) {
        if (m.h.type == VL_SET_FPS && m.p.size() == 4 && vl_get32(m.p.data()) == 30) got_fps = true;
        if (m.h.type == VL_KEYFRAME_REQ) got_key = true;
    }
    check(got_fps && got_key, "set fps and keyframe request reach the guest");

    const int64_t t0 = now_ms();
    r.bridge.stop();
    check(now_ms() - t0 < 1000, "stop is prompt (%lld ms)", (long long)(now_ms() - t0));
    check(r.guest.recv_msg(&m, 500) && m.h.type == VL_BYE, "the guest is told bye");
    check(r.bridge.finished() && !r.bridge.info().connected, "finished after stop");
}

void test_big_frame() {
    std::printf("large raw and lz4 frames\n");
    Rig r("big");
    check(r.connect() && r.guest.display(1920, 1080), "connect 1080p");
    TileSpec raw = raw_tile(0, 0, 1920, 1080, 4, 3);
    check(r.guest.send_msg(VL_FRAME, frame_payload(1, {raw})) && r.ack(1), "raw 1080p frame");
    std::vector<uint8_t> px = pattern(1920 * 1080 * 4, 8);
    for (size_t i = 0; i < px.size(); i += 64) memset(px.data() + i, 0x55, 40);
    TileSpec z = lz4_tile(0, 0, 1920, 1080, 4, px);
    check(z.data.size() < px.size(), "compression helped");
    check(r.guest.send_msg(VL_FRAME, frame_payload(2, {z})) && r.ack(2), "lz4 1080p frame");
    auto file = read_file(r.fb);
    check(pixels_equal(file, 1920 * 4, 4, TileSpec{0, 0, 1920, 1080, 0, {}}, px), "lz4 pixels exact");
}

struct BadCase {
    const char* name;
    bool handshake;
    void (*play)(Rig&);
};

void bad_magic(Rig& r) {
    uint8_t h[VL_HEADER_SIZE];
    vl_header_write(h, VL_PING, 0, 8, 0);
    h[0] ^= 0xff;
    r.guest.raw(h, sizeof(h));
}
void bad_length(Rig& r) {
    uint8_t h[VL_HEADER_SIZE];
    vl_header_write(h, VL_FRAME, 0, VL_MAX_PAYLOAD + 1, 0);
    r.guest.raw(h, sizeof(h));
}
void huge_length_no_data(Rig& r) {
    uint8_t h[VL_HEADER_SIZE];
    vl_header_write(h, VL_FRAME, 0, VL_MAX_PAYLOAD, 0);
    r.guest.raw(h, sizeof(h));
    r.guest.close_now();
}
void tile_outside(Rig& r) {
    r.guest.display(64, 48);
    r.guest.send_msg(VL_FRAME, frame_payload(1, {raw_tile(60, 40, 8, 8, 4, 1)}));
}
void tile_outside_wrap(Rig& r) {
    r.guest.display(64, 48);
    TileSpec t = raw_tile(0, 0, 4, 4, 4, 1);
    t.x = 65535;
    t.w = 65535;
    r.guest.send_msg(VL_FRAME, frame_payload(1, {t}));
}
void truncated(Rig& r) {
    uint8_t h[VL_HEADER_SIZE];
    vl_header_write(h, VL_FRAME, 0, 100, 0);
    r.guest.raw(h, sizeof(h));
    uint8_t part[10] = {0};
    r.guest.raw(part, sizeof(part));
    r.guest.close_now();
}
void truncated_header(Rig& r) {
    uint8_t h[VL_HEADER_SIZE];
    vl_header_write(h, VL_FRAME, 0, 100, 0);
    r.guest.raw(h, 5);
    r.guest.close_now();
}
void absurd_tiles(Rig& r) {
    r.guest.display(64, 48);
    r.guest.send_msg(VL_FRAME, frame_payload(1, {}, 0xffffffffu - 1));
}
void too_many_tiles(Rig& r) {
    r.guest.display(64, 48);
    r.guest.send_msg(VL_FRAME, frame_payload(1, {}, VL_MAX_TILES + 1));
}
void tiles_missing(Rig& r) {
    r.guest.display(64, 48);
    r.guest.send_msg(VL_FRAME, frame_payload(1, {raw_tile(0, 0, 2, 2, 4, 1)}, 5000));
}
void lz4_expands(Rig& r) {
    r.guest.display(64, 48);
    std::vector<uint8_t> big(64 * 48 * 4, 7);
    TileSpec t = lz4_tile(0, 0, 8, 8, 4, big);
    t.w = 8;
    t.h = 8;
    r.guest.send_msg(VL_FRAME, frame_payload(1, {t}));
}
void lz4_garbage(Rig& r) {
    r.guest.display(64, 48);
    TileSpec t{0, 0, 16, 16, VL_CODEC_LZ4, {}};
    for (int i = 0; i < 300; ++i) t.data.push_back((uint8_t)rnd());
    r.guest.send_msg(VL_FRAME, frame_payload(1, {t}));
}
void lz4_too_short(Rig& r) {
    r.guest.display(64, 48);
    TileSpec t = lz4_tile(0, 0, 4, 4, 4, pattern(64, 1));
    t.w = 16;
    t.h = 16;
    r.guest.send_msg(VL_FRAME, frame_payload(1, {t}));
}
void raw_wrong_size(Rig& r) {
    r.guest.display(64, 48);
    TileSpec t = raw_tile(0, 0, 8, 8, 4, 1);
    t.data.resize(100);
    r.guest.send_msg(VL_FRAME, frame_payload(1, {t}));
}
void unknown_codec(Rig& r) {
    r.guest.display(64, 48);
    TileSpec t = raw_tile(0, 0, 8, 8, 4, 1);
    t.codec = 9;
    r.guest.send_msg(VL_FRAME, frame_payload(1, {t}));
}
void zero_sized_tile(Rig& r) {
    r.guest.display(64, 48);
    TileSpec t = raw_tile(0, 0, 8, 8, 4, 1);
    t.w = 0;
    t.data.clear();
    r.guest.send_msg(VL_FRAME, frame_payload(1, {t}));
}
void extra_bytes(Rig& r) {
    r.guest.display(64, 48);
    std::vector<uint8_t> p = frame_payload(1, {raw_tile(0, 0, 4, 4, 4, 1)});
    p.push_back(0);
    r.guest.send_msg(VL_FRAME, p);
}
void frame_before_display(Rig& r) { r.guest.send_msg(VL_FRAME, frame_payload(1, {raw_tile(0, 0, 4, 4, 4, 1)})); }
void frame_too_short(Rig& r) { r.guest.send_msg(VL_FRAME, std::vector<uint8_t>(5, 0)); }
void display_zero(Rig& r) { r.guest.display(0, 10); }
void display_huge(Rig& r) { r.guest.display(8193, 10); }
void display_over_limit(Rig& r) { r.guest.display(500, 10); }
void display_bad_format(Rig& r) { r.guest.display(10, 10, 9); }
void display_short(Rig& r) { r.guest.send_msg(VL_DISPLAY, std::vector<uint8_t>(7, 1)); }
void ping_short(Rig& r) { r.guest.send_msg(VL_PING, std::vector<uint8_t>(3, 1)); }
void bye(Rig& r) { r.guest.send_msg(VL_BYE, {}); }
void early_close(Rig& r) { r.guest.close_now(); }
void lz4_not_agreed(Rig& r) {
    r.guest.display(64, 48);
    r.guest.send_msg(VL_FRAME, frame_payload(1, {lz4_tile(0, 0, 4, 4, 4, pattern(64, 1))}));
}
void not_hello_first(Rig& r) {
    Msg m;
    r.guest.recv_msg(&m);
    r.guest.ping(1);
}
void wrong_version(Rig& r) { r.guest.hello(VL_FEATURE_LZ4, 2); }
void short_hello(Rig& r) {
    Msg m;
    r.guest.recv_msg(&m);
    r.guest.send_msg(VL_HELLO, std::vector<uint8_t>(4, 0));
}
void handshake_silence(Rig&) {}

void test_malformed() {
    std::printf("malformed input ends the link with an error\n");
    const BadCase cases[] = {
        {"bad magic", true, bad_magic},
        {"oversized length", true, bad_length},
        {"huge length then close", true, huge_length_no_data},
        {"tile outside the screen", true, tile_outside},
        {"tile coordinates that wrap", true, tile_outside_wrap},
        {"truncated message then close", true, truncated},
        {"truncated header then close", true, truncated_header},
        {"absurd tile count", true, absurd_tiles},
        {"tile count over the limit", true, too_many_tiles},
        {"tile count larger than the payload", true, tiles_missing},
        {"lz4 that expands past the tile", true, lz4_expands},
        {"lz4 garbage", true, lz4_garbage},
        {"lz4 that is too short for the tile", true, lz4_too_short},
        {"raw tile with the wrong size", true, raw_wrong_size},
        {"unknown codec", true, unknown_codec},
        {"zero sized tile", true, zero_sized_tile},
        {"extra bytes after the tiles", true, extra_bytes},
        {"frame before display", true, frame_before_display},
        {"frame message too short", true, frame_too_short},
        {"display of zero width", true, display_zero},
        {"display past the format limit", true, display_huge},
        {"display past the caller limit", true, display_over_limit},
        {"display with a bad format", true, display_bad_format},
        {"display message too short", true, display_short},
        {"ping too short", true, ping_short},
        {"bye from the guest", true, bye},
        {"early close after hello", true, early_close},
        {"lz4 without agreement", false, lz4_not_agreed},
        {"first message is not hello", false, not_hello_first},
        {"unsupported version", false, wrong_version},
        {"hello too short", false, short_hello},
        {"close before hello", false, early_close},
        {"silence during the handshake", false, handshake_silence},
    };
    for (const BadCase& c : cases) {
        LinkOptions opt;
        opt.max_width = 400;
        opt.max_height = 400;
        opt.handshake_timeout_ms = 400;
        opt.stall_timeout_ms = 400;
        Rig r(std::string("bad") + std::to_string(&c - cases), opt);
        bool ok = true;
        if (std::string(c.name) == "lz4 without agreement") ok = r.connect(VL_FEATURE_DAMAGE);
        else if (c.handshake) ok = r.connect();
        check(ok, "%s: handshake", c.name);
        c.play(r);
        check(r.ended(), "%s: the link ends", c.name);
        const LinkInfo li = r.bridge.info();
        check(!li.error.empty() && !li.connected, "%s: error recorded (%s)", c.name, li.error.c_str());
    }
    {
        LinkOptions opt;
        opt.stall_timeout_ms = 300;
        Rig r("stall", opt);
        check(r.connect(), "stall: connect");
        uint8_t h[VL_HEADER_SIZE];
        vl_header_write(h, VL_FRAME, 0, 100, 0);
        r.guest.raw(h, sizeof(h));
        uint8_t part[10] = {0};
        r.guest.raw(part, sizeof(part));
        check(r.ended(), "stall: a message that never finishes ends the link");
        check(r.bridge.info().error.find("middle of a message") != std::string::npos, "stall: error text '%s'", r.bridge.info().error.c_str());
    }
    {
        Rig r("badpath");
        LinkBridge b;
        std::string error;
        int sv[2];
        socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
        check(!b.start(sv[0], "relative/path", LinkOptions(), &error) && !error.empty(), "relative framebuffer path is refused");
        socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
        check(!b.start(sv[0], "/nonexistent-folder/fb", LinkOptions(), &error) && !error.empty(), "missing folder is refused");
        close(sv[1]);
        check(!b.start(-1, dir + "/x.fb", LinkOptions(), &error), "bad descriptor is refused");
        int pipefd[2];
        if (pipe(pipefd) == 0) {
            check(!b.start(pipefd[0], dir + "/x.fb", LinkOptions(), &error), "a pipe is not a socket");
            close(pipefd[1]);
        }
    }
}

void test_fuzz() {
    std::printf("random streams never crash the bridge\n");
    int ended = 0, rounds = 0;
    for (int round = 0; round < 120; ++round) {
        LinkOptions opt;
        opt.max_width = 300;
        opt.max_height = 300;
        opt.stall_timeout_ms = 200;
        Rig r("fuzz", opt);
        if (!r.connect()) continue;
        ++rounds;
        r.guest.display(32 + (uint32_t)(rnd() % 100), 16 + (uint32_t)(rnd() % 100), rnd() % 4);
        const int messages = 1 + (int)(rnd() % 6);
        for (int i = 0; i < messages; ++i) {
            std::vector<uint8_t> p((size_t)(rnd() % 200));
            for (auto& b : p) b = (uint8_t)rnd();
            if (rnd() % 2 && p.size() >= VL_FRAME_SIZE) {
                vl_put32(p.data() + 4, rnd() % 4);
                if (p.size() >= VL_FRAME_SIZE + VL_TILE_HEADER_SIZE) {
                    vl_put16(p.data() + 12, rnd() % 40);
                    vl_put16(p.data() + 14, rnd() % 40);
                    vl_put16(p.data() + 16, 1 + rnd() % 30);
                    vl_put16(p.data() + 18, 1 + rnd() % 30);
                    p[20] = (uint8_t)(rnd() % 3);
                    vl_put32(p.data() + 24, (uint32_t)(p.size() - VL_FRAME_SIZE - VL_TILE_HEADER_SIZE));
                }
            }
            r.guest.send_msg((uint8_t)(1 + rnd() % 11), p);
        }
        r.guest.close_now();
        if (r.ended()) ++ended;
    }
    check(rounds > 100 && ended == rounds, "fuzz links ended: %d of %d", ended, rounds);
}

}

int main(int argc, char** argv) {
    char templ[] = "/tmp/vine-link-XXXXXX";
    const char* base = argc > 1 ? argv[1] : mkdtemp(templ);
    if (!base) return 2;
    dir = base;
    mkdir(dir.c_str(), 0755);
    test_handshake_and_frames();
    test_geometry_and_formats();
    test_existing_file();
    test_ack_pacing_ping_and_controls();
    test_big_frame();
    test_malformed();
    test_fuzz();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
