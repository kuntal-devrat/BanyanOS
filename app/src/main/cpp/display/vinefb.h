#pragma once

// Framebuffer file layout shared with the guest: a 4096 byte header then pixels, same as rom/hwc/vinefb_writer.h.

#include <cstdint>

namespace vine::display {

constexpr uint32_t kVineFbMagic = 0x31424656;
constexpr uint32_t kVineFbVersion = 1;
constexpr uint32_t kVineFbHeaderSize = 4096;

enum class VineFbFormat : uint32_t {
    RGBA_8888 = 0,
    BGRA_8888 = 1,
    RGB_565 = 2,
    RGBX_8888 = 3,
};

struct VineFbHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint32_t format;
    uint32_t data_offset;
    uint32_t capacity;

    uint32_t frame_seq;
    uint32_t frame_count;
    uint32_t reserved[6];
};

static_assert(sizeof(VineFbHeader) == 64, "VineFbHeader is part of the guest ABI");

inline uint32_t bytes_per_pixel(VineFbFormat f) { return f == VineFbFormat::RGB_565 ? 2u : 4u; }

}
