#ifndef BANYAN_DISPLAY_H
#define BANYAN_DISPLAY_H

#include <cstdint>
#include <cstring>
#include <string>

namespace banyan::display {

// Linux fbdev ioctl numbers (identical across ARM32/ARM64/x86_64 Linux ABI).
constexpr uint32_t kFbioGetVScreenInfo = 0x4600u;
constexpr uint32_t kFbioPutVScreenInfo = 0x4601u;
constexpr uint32_t kFbioGetFScreenInfo = 0x4602u;
constexpr uint32_t kFbioPanDisplay = 0x4606u;

// Default RGBA8888 surface dimensions matching host display overrides via BANYAN_WIDTH/BANYAN_HEIGHT.
struct VirtualFramebufferConfig {
    uint32_t width = 720;
    uint32_t height = 1280;
    uint32_t bpp = 32;
    uint32_t refresh_hz = 120;
    uint32_t line_length() const { return width * (bpp / 8u); }
    uint32_t size_bytes() const { return line_length() * height; }
};

inline bool is_fb_path(const std::string& guest_path) {
    return guest_path == "/dev/graphics/fb0" || guest_path == "/dev/fb0";
}

// Writes Linux struct fb_fix_screeninfo (68 bytes).
inline void write_fb_fix_screeninfo(uint8_t out[68], const VirtualFramebufferConfig& cfg, uint32_t smem_start) {
    std::memset(out, 0, 68);
    std::memcpy(out, "banyanfb", 8);
    const uint32_t smem_len = cfg.size_bytes();
    const uint32_t line_len = cfg.line_length();
    std::memcpy(out + 16, &smem_start, 4);  // smem_start
    std::memcpy(out + 20, &smem_len, 4);    // smem_len
    const uint32_t type_packed_pixels = 0;
    const uint32_t visual_truecolor = 2;
    std::memcpy(out + 24, &type_packed_pixels, 4);
    std::memcpy(out + 32, &visual_truecolor, 4);
    std::memcpy(out + 44, &line_len, 4);    // line_length
}

// Writes Linux struct fb_var_screeninfo (160 bytes) for RGBA8888 (matches Android ANativeWindow WINDOW_FORMAT_RGBA_8888).
inline void write_fb_var_screeninfo(uint8_t out[160], const VirtualFramebufferConfig& cfg) {
    std::memset(out, 0, 160);
    auto put32 = [&](size_t off, uint32_t v) { std::memcpy(out + off, &v, 4); };
    put32(0, cfg.width);        // xres
    put32(4, cfg.height);       // yres
    put32(8, cfg.width);        // xres_virtual
    put32(12, cfg.height);      // yres_virtual (single-buffered direct scanout into fb0.rgba)
    put32(24, cfg.bpp);         // bits_per_pixel
    // RGBA8888 bitfields: red[0..7], green[8..15], blue[16..23], transp[24..31]
    put32(32, 0);   put32(36, 8);   // red
    put32(44, 8);   put32(48, 8);   // green
    put32(56, 16);  put32(60, 8);   // blue
    put32(68, 24);  put32(72, 8);   // transp
    put32(84, 0);    // activate (FB_ACTIVATE_NOW)
    put32(88, 148);  // height (mm) (~6.5" phone portrait)
    put32(92, 70);   // width (mm)
    put32(96, 0);    // accel_flags
    // pixclock (ps per pixel): 1e12 / (refresh_hz * width * height) for VSYNC pacing (default 120 Hz)
    const uint64_t hz = (cfg.refresh_hz >= 30u && cfg.refresh_hz <= 240u) ? cfg.refresh_hz : 120u;
    const uint64_t pixels = static_cast<uint64_t>(cfg.width) * static_cast<uint64_t>(cfg.height);
    const uint32_t pixclock = pixels ? static_cast<uint32_t>(1'000'000'000'000ull / (hz * pixels)) : 8037u;
    put32(100, pixclock);
}

}  // namespace banyan::display

#endif  // BANYAN_DISPLAY_H
