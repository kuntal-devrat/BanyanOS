#include "vinelink_proto.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    uint8_t b[64]; struct vl_header h;
    vl_header_write(b, VL_FRAME, 1, 1234, 77); assert(vl_header_read(b, &h) == 0 && h.type == VL_FRAME && h.flags == 1 && h.length == 1234 && h.seq == 77);
    vl_put32(b + 4, VL_MAX_PAYLOAD + 1); assert(vl_header_read(b, &h) == -1);
    b[0] = 0; vl_header_write(b, 1, 0, 0, 0); b[1] ^= 1; assert(vl_header_read(b, &h) == -1);
    struct vl_display d = {1080, 2400, VL_FMT_RGBA_8888, 420, 60}, d2; vl_display_write(b, &d); assert(vl_display_read(b, 20, &d2) == 0 && d2.dpi == 420 && d2.width == 1080);
    d.width = 9000; vl_display_write(b, &d); assert(vl_display_read(b, 20, &d2) == -1);
    d.width = 100; d.format = 9; vl_display_write(b, &d); assert(vl_display_read(b, 20, &d2) == -1);
    struct vl_tile t = {10, 20, 64, 64, VL_CODEC_RAW, 64 * 64 * 4}, t2; vl_tile_write(b, &t); assert(vl_tile_read(b, 16, &t2) == 0 && t2.w == 64 && t2.data_len == 16384);
    assert(vl_tile_valid(&t2, 1080, 2400, VL_FMT_RGBA_8888, 99999));
    assert(!vl_tile_valid(&t2, 70, 2400, VL_FMT_RGBA_8888, 99999));
    assert(!vl_tile_valid(&t2, 1080, 2400, VL_FMT_RGBA_8888, 100));
    assert(!vl_tile_valid(&t2, 1080, 2400, VL_FMT_RGB_565, 99999));
    t2.codec = 7; assert(!vl_tile_valid(&t2, 1080, 2400, VL_FMT_RGBA_8888, 99999));
    printf("proto ok\n"); return 0;
}
