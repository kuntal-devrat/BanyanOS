#ifndef BANYAN_GPU_ICD_H
#define BANYAN_GPU_ICD_H

#include <stdint.h>
#include <stddef.h>

#include "../userland/banyan_gpu_proto.h"

/* KitKat AOSP gralloc.default.so / ANativeWindowBuffer layout (ARM32) */
struct banyan_native_handle {
    int32_t version;
    int32_t numFds;
    int32_t numInts;
    int32_t fd;
    int32_t magic;   /* 0x3141592 */
    int32_t flags;
    int32_t size;
    int32_t offset;
#if defined(__LP64__)
    uint64_t base;   /* mapped pointer in guest process (offset 0x20 on ARM64) */
#else
    int32_t base;    /* mapped pointer in guest process (offset 0x20 on ARM32) */
#endif
    int32_t pid;
};

struct banyan_android_native_base {
    int32_t magic;
    int32_t version;
    void* reserved[4];
    void (*incRef)(struct banyan_android_native_base*);
    void (*decRef)(struct banyan_android_native_base*);
};

struct banyan_native_window_buffer {
    struct banyan_android_native_base common;
    int32_t width;
    int32_t height;
    int32_t stride;
    int32_t format;
    int32_t usage;
    void* reserved[2];
    const struct banyan_native_handle* handle;
    void* reserved_proc[8];
};

#define BANYAN_GRALLOC_MAGIC 0x3141592

#define BANYAN_HAL_PIXEL_FORMAT_RGBA_8888 1
#define BANYAN_HAL_PIXEL_FORMAT_RGBX_8888 2
#define BANYAN_HAL_PIXEL_FORMAT_RGB_888   3
#define BANYAN_HAL_PIXEL_FORMAT_RGB_565   4
#define BANYAN_HAL_PIXEL_FORMAT_BGRA_8888 5

typedef struct BanyanGuestImage {
    uint32_t magic; /* 0x494D4742 "BGMI" */
    int32_t width;
    int32_t height;
    int32_t stride;
    int32_t format;
    int32_t fd;
    int32_t size;
    int32_t offset;
    uintptr_t base;
    const struct banyan_native_window_buffer* nwb;
} BanyanGuestImage;

#define BANYAN_GUEST_IMAGE_MAGIC 0x494D4742u

/* Bridge functions exported by libEGL_banyan.so and resolved via RTLD_NOLOAD by libGLESv2_banyan.so */
typedef int (*PFN_banyan_gpu_send_async)(uint32_t op, const uint32_t args[6],
                                         const void* payload, uint32_t payload_len);
typedef int (*PFN_banyan_gpu_send_sync)(uint32_t op, const uint32_t args[6],
                                        const void* payload, uint32_t payload_len,
                                        struct BanyanGpuReplyHeader* out_rep,
                                        void* out_buf, uint32_t out_cap);
typedef int (*PFN_banyan_gpu_send_sync_iov)(uint32_t op, const uint32_t args[6],
                                            const void* hdr_part, uint32_t hdr_len,
                                            const void* body_part, uint32_t body_len,
                                            struct BanyanGpuReplyHeader* out_rep);
typedef int (*PFN_banyan_gpu_send_async_iov)(uint32_t op, const uint32_t args[6],
                                             const void* hdr_part, uint32_t hdr_len,
                                             const void* body_part, uint32_t body_len);
typedef int (*PFN_banyan_gpu_register_shm)(int fd, uint32_t size, uint32_t* out_shm_id);
typedef int (*PFN_banyan_gpu_unregister_shm)(uint32_t shm_id);
typedef void (*PFN_banyan_gpu_flush)(void);
typedef void* (*PFN_banyan_gpu_get_proc)(const char* name);

#endif /* BANYAN_GPU_ICD_H */
