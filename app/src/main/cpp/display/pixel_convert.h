#pragma once

// Converts rows of a guest frame to RGBA 8888, the one layout every presenter works with.

#include "vinefb.h"

#include <cstddef>
#include <cstdint>

namespace vine::display {

// Converts [rows] rows of [width] pixels from [format] into RGBA 8888, each side with its own stride.
void convert_rows(VineFbFormat format, const uint8_t* src, size_t src_stride, uint8_t* dst, size_t dst_stride,
                  uint32_t width, uint32_t rows);

// Same but only the sub-rectangle [x0,y0,x1,y1) — used by damage-aware presenters.
// The destination is tightly packed: rows start at dst + (y - y0) * dst_stride with
// dst_stride >= (x1 - x0) * 4 and no leading offset for x0.
void convert_rect(VineFbFormat format, const uint8_t* src, size_t src_stride, uint8_t* dst, size_t dst_stride,
                  uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1);

}  // namespace vine::display
