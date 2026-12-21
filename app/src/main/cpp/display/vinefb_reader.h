#pragma once

// Reads the guest framebuffer file (layout in vinefb.h), a sequence counter tells when a frame is complete.

#include "vinefb.h"
#include "vinefb_damage.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace vine::display {

// Geometry and counters of the current frame. [frame_seq] is the sequence value the frame was read at.
struct FrameInfo {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t stride = 0;
    VineFbFormat format = VineFbFormat::RGBA_8888;
    uint32_t frame_seq = 0;
    uint32_t frame_count = 0;
};

// Maps the file read only, copy_frame retries when the sequence number changed during the copy.
class VineFbReader {
public:
    VineFbReader() = default;
    ~VineFbReader() { close(); }

    VineFbReader(const VineFbReader&) = delete;
    VineFbReader& operator=(const VineFbReader&) = delete;

    bool open(const std::string& path, std::string* error);
    void close();
    bool is_open() const { return base_ != nullptr; }

    // Raw base pointer for damage ring access; nullptr when not open
    void* base_ptr() const { return base_; }

    // The writer's sequence counter. An odd value means a frame is being written.
    uint32_t sequence() const;

    // Validates and returns the geometry. False while the guest has not published a usable header yet.
    bool header(FrameInfo* info) const;

    // Copies the newest complete frame into [dst] as RGBA 8888; false when no stable frame was available.
    bool copy_frame(uint8_t* dst, size_t dst_stride, uint32_t dst_rows, FrameInfo* info);

    // Damage-aware variant: converts only the sub-rectangle [x0,y0,x1,y1) into dst, tightly packed
    // (rows at dst + (y - y0) * dst_stride, dst_stride >= (x1 - x0) * 4). Returns false when the frame
    // changed mid-read.
    bool copy_rect(uint8_t* dst, size_t dst_stride,
                   uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1,
                   FrameInfo* info);

private:
    const VineFbHeader* hdr() const { return static_cast<const VineFbHeader*>(base_); }
    bool valid_geometry(const VineFbHeader& h) const;

    void* base_ = nullptr;
    size_t size_ = 0;
};

}  // namespace vine::display
