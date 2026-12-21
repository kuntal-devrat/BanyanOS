#define _GNU_SOURCE
#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <android/log.h>

#include "banyan_gpu_icd.h"

#define LOG_TAG "BanyanGLES2"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

typedef unsigned int GLenum;
typedef unsigned char GLboolean;
typedef unsigned int GLbitfield;
typedef signed char GLbyte;
typedef short GLshort;
typedef int GLint;
typedef int GLsizei;
typedef unsigned char GLubyte;
typedef unsigned short GLushort;
typedef unsigned int GLuint;
typedef float GLfloat;
typedef float GLclampf;
typedef intptr_t GLintptr;
typedef intptr_t GLsizeiptr;
typedef char GLchar;
typedef void* GLeglImageOES;

#define GL_BYTE           0x1400
#define GL_UNSIGNED_BYTE  0x1401
#define GL_SHORT          0x1402
#define GL_UNSIGNED_SHORT 0x1403
#define GL_INT            0x1404
#define GL_UNSIGNED_INT   0x1405
#define GL_FLOAT          0x1406
#define GL_FIXED          0x140C

#define GL_UNSIGNED_SHORT_4_4_4_4 0x8033
#define GL_UNSIGNED_SHORT_5_5_5_1 0x8034
#define GL_UNSIGNED_SHORT_5_6_5   0x8363

#define GL_ALPHA           0x1906
#define GL_RGB             0x1907
#define GL_RGBA            0x1908
#define GL_LUMINANCE       0x1909
#define GL_LUMINANCE_ALPHA 0x190A

#define GL_ARRAY_BUFFER         0x8892
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#define GL_UNPACK_ALIGNMENT     0x0CF5
#define GL_TEXTURE_2D           0x0DE1
#define GL_TEXTURE0             0x84C0
#define GL_ARRAY_BUFFER_BINDING 0x8894
#define GL_ELEMENT_ARRAY_BUFFER_BINDING 0x8895
#define GL_MAX_TEXTURE_SIZE     0x0D33
#define GL_MAX_VIEWPORT_DIMS    0x0D3A
#define GL_VIEWPORT             0x0BA2
#define GL_SCISSOR_BOX          0x0C10
#define GL_VENDOR               0x1F00
#define GL_RENDERER             0x1F01
#define GL_VERSION              0x1F02
#define GL_EXTENSIONS           0x1F03
#define GL_SHADING_LANGUAGE_VERSION 0x8B8C
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_NO_ERROR             0

#define MAX_ATTRIBS 16
#define MAX_TEX_UNITS 8

typedef struct {
    PFN_banyan_gpu_send_async async_fn;
    PFN_banyan_gpu_send_sync sync_fn;
    PFN_banyan_gpu_send_async_iov async_iov_fn;
    PFN_banyan_gpu_register_shm register_shm_fn;
    PFN_banyan_gpu_unregister_shm unregister_shm_fn;
    PFN_banyan_gpu_flush flush_fn;
    int resolved;
} Bridge;

static Bridge g_bridge = {0};

static int ensure_bridge(void) {
    if (g_bridge.resolved) return g_bridge.sync_fn != NULL;
#if defined(__LP64__)
    const char* kEglPath = "/system/lib64/egl/libEGL_banyan.so";
#else
    const char* kEglPath = "/system/lib/egl/libEGL_banyan.so";
#endif
    void* h = dlopen(kEglPath, RTLD_NOLOAD | RTLD_LAZY);
    if (!h) h = dlopen("libEGL_banyan.so", RTLD_NOLOAD | RTLD_LAZY);
    if (!h) h = dlopen(kEglPath, RTLD_LAZY);
    if (!h) {
        LOGE("Cannot load %s: %s", kEglPath, dlerror() ? dlerror() : "unknown");
        return 0;
    }
    g_bridge.async_fn = (PFN_banyan_gpu_send_async)dlsym(h, "banyan_gpu_send_async");
    g_bridge.sync_fn = (PFN_banyan_gpu_send_sync)dlsym(h, "banyan_gpu_send_sync");
    g_bridge.async_iov_fn = (PFN_banyan_gpu_send_async_iov)dlsym(h, "banyan_gpu_send_async_iov");
    g_bridge.register_shm_fn = (PFN_banyan_gpu_register_shm)dlsym(h, "banyan_gpu_register_shm");
    g_bridge.unregister_shm_fn = (PFN_banyan_gpu_unregister_shm)dlsym(h, "banyan_gpu_unregister_shm");
    g_bridge.flush_fn = (PFN_banyan_gpu_flush)dlsym(h, "banyan_gpu_flush");
    g_bridge.resolved = (g_bridge.sync_fn != NULL && g_bridge.async_fn != NULL && g_bridge.async_iov_fn != NULL);
    return g_bridge.resolved;
}

static pthread_mutex_t g_state_mu = PTHREAD_MUTEX_INITIALIZER;
static GLuint g_array_buf = 0;
static GLuint g_elem_buf = 0;
static GLint g_unpack_align = 4;
static GLuint g_active_tex_unit = 0;
static GLuint g_bound_tex[MAX_TEX_UNITS] = {0};
static GLuint g_bound_fbo = 0;

/* Track gralloc-backed EGLImage textures so SurfaceFlinger::captureScreen() FBO renders
 * (used for Recents thumbnails) are written back into the GraphicBuffer memfd on glFinish / unbind. */
#define MAX_EGL_FBO_TARGETS 16
typedef struct {
    int in_use;
    GLuint tex;
    int fd;
    int32_t size;
    int32_t offset;
    int32_t width;
    int32_t height;
    int32_t stride;
    uint32_t format;
} EglFboTarget;

static EglFboTarget g_egl_targets[MAX_EGL_FBO_TARGETS];
static int g_active_fbo_target = -1;

static void egl_target_record(GLuint tex, const BanyanGuestImage* img) {
    if (tex == 0 || !img || img->fd < 0 || img->size <= 0 || img->width <= 0 || img->height <= 0) return;
    int free_idx = -1;
    pthread_mutex_lock(&g_state_mu);
    for (int i = 0; i < MAX_EGL_FBO_TARGETS; ++i) {
        if (g_egl_targets[i].in_use && g_egl_targets[i].tex == tex) {
            free_idx = i;
            break;
        }
        if (!g_egl_targets[i].in_use && free_idx < 0) free_idx = i;
    }
    if (free_idx < 0) free_idx = 0;
    g_egl_targets[free_idx].in_use = 1;
    g_egl_targets[free_idx].tex = tex;
    g_egl_targets[free_idx].fd = img->fd;
    g_egl_targets[free_idx].size = img->size;
    g_egl_targets[free_idx].offset = img->offset;
    g_egl_targets[free_idx].width = img->width;
    g_egl_targets[free_idx].height = img->height;
    g_egl_targets[free_idx].stride = img->stride > 0 ? img->stride : img->width;
    g_egl_targets[free_idx].format = (uint32_t)img->format;
    pthread_mutex_unlock(&g_state_mu);
}

static void egl_target_invalidate(GLuint tex) {
    for (int i = 0; i < MAX_EGL_FBO_TARGETS; ++i) {
        if (g_egl_targets[i].in_use && g_egl_targets[i].tex == tex) {
            g_egl_targets[i].in_use = 0;
            if (g_active_fbo_target == i) g_active_fbo_target = -1;
        }
    }
}

static void flush_active_fbo_to_memfd(void) {
    int slot = g_active_fbo_target;
    if (slot < 0 || slot >= MAX_EGL_FBO_TARGETS || g_bound_fbo == 0) return;
    EglFboTarget t;
    pthread_mutex_lock(&g_state_mu);
    t = g_egl_targets[slot];
    pthread_mutex_unlock(&g_state_mu);
    g_active_fbo_target = -1;
    if (!t.in_use || t.fd < 0 || t.width <= 0 || t.height <= 0 || t.width > 4096 || t.height > 4096) return;

    size_t row_bytes = (size_t)t.width * 4u;
    size_t total = row_bytes * (size_t)t.height;
    if ((size_t)t.offset + (size_t)t.height * (size_t)t.stride * 4u > (size_t)t.size) return;
    uint8_t* tmp = (uint8_t*)malloc(total);
    if (!tmp) return;

    uint32_t args[6] = {0u, 0u, (uint32_t)t.width, (uint32_t)t.height, GL_RGBA, GL_UNSIGNED_BYTE};
    struct BanyanGpuReplyHeader rep;
    int rc = g_bridge.sync_fn(BGPU_OP_GL_READ_PIXELS, args, NULL, 0, &rep, tmp, (uint32_t)total);
    if (rc == 0 && rep.status == 0) {
        void* map = mmap(NULL, (size_t)t.size, PROT_READ | PROT_WRITE, MAP_SHARED, t.fd, 0);
        if (map != MAP_FAILED) {
            uint8_t* dst = (uint8_t*)map + t.offset;
            size_t dst_stride = (size_t)t.stride * 4u;
            /* SurfaceFlinger captureScreen renders top-down into FBO; preserve row order. */
            for (int32_t y = 0; y < t.height; ++y) {
                const uint8_t* srow = tmp + (size_t)y * row_bytes;
                uint8_t* drow = dst + (size_t)y * dst_stride;
                if (t.format == BANYAN_HAL_PIXEL_FORMAT_BGRA_8888) {
                    for (int32_t x = 0; x < t.width; ++x) {
                        drow[x * 4 + 0] = srow[x * 4 + 2];
                        drow[x * 4 + 1] = srow[x * 4 + 1];
                        drow[x * 4 + 2] = srow[x * 4 + 0];
                        drow[x * 4 + 3] = srow[x * 4 + 3];
                    }
                } else {
                    memcpy(drow, srow, row_bytes);
                }
            }
            munmap(map, (size_t)t.size);
        }
    }
    free(tmp);
}

typedef struct {
    int enabled;
    GLint size;
    GLenum type;
    GLboolean normalized;
    GLsizei stride;
    const void* ptr;
    GLuint vbo;
} AttribState;

static AttribState g_attribs[MAX_ATTRIBS];

/* Phase 2 zero-copy SHM cache: maps unique memfd (st_dev, st_ino, size) -> host shm_id. */
#define SHM_CACHE_SIZE 32
typedef struct {
    uint64_t dev;
    uint64_t ino;
    uint32_t size;
    uint32_t shm_id;
    uint64_t last_use;
    int valid;
} ShmCacheEntry;
static ShmCacheEntry g_shm_cache[SHM_CACHE_SIZE];
static uint64_t g_shm_clock = 1;

static uint32_t shm_cache_get_or_register(int fd, uint32_t size) {
    if (!g_bridge.register_shm_fn || fd < 0 || size == 0) return 0;
    struct stat st;
    if (fstat(fd, &st) != 0) return 0;
    uint64_t dev = (uint64_t)st.st_dev;
    uint64_t ino = (uint64_t)st.st_ino;

    pthread_mutex_lock(&g_state_mu);
    uint64_t now = g_shm_clock++;
    int free_idx = -1;
    int lru_idx = 0;
    for (int i = 0; i < SHM_CACHE_SIZE; ++i) {
        if (g_shm_cache[i].valid && g_shm_cache[i].dev == dev &&
            g_shm_cache[i].ino == ino && g_shm_cache[i].size == size) {
            g_shm_cache[i].last_use = now;
            uint32_t id = g_shm_cache[i].shm_id;
            pthread_mutex_unlock(&g_state_mu);
            return id;
        }
        if (!g_shm_cache[i].valid && free_idx < 0) free_idx = i;
        if (g_shm_cache[i].last_use < g_shm_cache[lru_idx].last_use) lru_idx = i;
    }
    pthread_mutex_unlock(&g_state_mu);

    uint32_t new_id = 0;
    if (g_bridge.register_shm_fn(fd, size, &new_id) != 0 || new_id == 0) {
        return 0;
    }

    uint32_t evict_id = 0;
    pthread_mutex_lock(&g_state_mu);
    int slot = (free_idx >= 0) ? free_idx : lru_idx;
    if (g_shm_cache[slot].valid) evict_id = g_shm_cache[slot].shm_id;
    g_shm_cache[slot].dev = dev;
    g_shm_cache[slot].ino = ino;
    g_shm_cache[slot].size = size;
    g_shm_cache[slot].shm_id = new_id;
    g_shm_cache[slot].last_use = g_shm_clock++;
    g_shm_cache[slot].valid = 1;
    pthread_mutex_unlock(&g_state_mu);

    if (evict_id != 0 && g_bridge.unregister_shm_fn) {
        g_bridge.unregister_shm_fn(evict_id);
    }
    return new_id;
}

/* Tiny per-texture upload hash cache to skip re-uploading unchanged SurfaceFlinger layers (wallpaper/status bar) */
#define TEX_CACHE_SIZE 64
typedef struct {
    GLuint tex_id;
    int32_t w;
    int32_t h;
    int32_t fmt;
    uint64_t hash;
    int valid;
} TexCacheEntry;
static TexCacheEntry g_tex_cache[TEX_CACHE_SIZE];

static void tex_cache_invalidate(GLuint tex_id) {
    for (int i = 0; i < TEX_CACHE_SIZE; ++i) {
        if (g_tex_cache[i].valid && g_tex_cache[i].tex_id == tex_id) {
            g_tex_cache[i].valid = 0;
        }
    }
}

static int tex_cache_match_and_update(GLuint tex_id, int32_t w, int32_t h, int32_t fmt, uint64_t hash) {
    int free_idx = -1;
    for (int i = 0; i < TEX_CACHE_SIZE; ++i) {
        if (g_tex_cache[i].valid && g_tex_cache[i].tex_id == tex_id) {
            if (g_tex_cache[i].w == w && g_tex_cache[i].h == h &&
                g_tex_cache[i].fmt == fmt && g_tex_cache[i].hash == hash) {
                return 1;
            }
            g_tex_cache[i].w = w;
            g_tex_cache[i].h = h;
            g_tex_cache[i].fmt = fmt;
            g_tex_cache[i].hash = hash;
            return 0;
        }
        if (!g_tex_cache[i].valid && free_idx < 0) free_idx = i;
    }
    int idx = (free_idx >= 0) ? free_idx : (int)(tex_id % TEX_CACHE_SIZE);
    g_tex_cache[idx].tex_id = tex_id;
    g_tex_cache[idx].w = w;
    g_tex_cache[idx].h = h;
    g_tex_cache[idx].fmt = fmt;
    g_tex_cache[idx].hash = hash;
    g_tex_cache[idx].valid = 1;
    return 0;
}

static uint64_t hash_buffer_fast(const uint8_t* ptr, size_t total) {
    uint64_t h = 14695981039346656037ull;
    if (total < 8) {
        for (size_t i = 0; i < total; ++i) {
            h ^= ptr[i];
            h *= 1099511628211ull;
        }
        return h;
    }
    /* Dense fixed-stride sampling so small localized UI updates are not missed. */
    size_t step = (total > 4096u) ? 512u : 8u;
    for (size_t i = 0; i + 8u <= total; i += step) {
        uint64_t q;
        memcpy(&q, ptr + i, 8);
        h ^= q;
        h *= 1099511628211ull;
    }
    /* Sample tail bytes too for small UI updates (clock, caret, toast). */
    uint64_t tail = 0;
    memcpy(&tail, ptr + total - 8u, 8);
    h ^= tail;
    h *= 1099511628211ull;
    return h;
}

static size_t gl_type_size(GLenum type) {
    switch (type) {
        case GL_BYTE:
        case GL_UNSIGNED_BYTE:  return 1;
        case GL_SHORT:
        case GL_UNSIGNED_SHORT: return 2;
        case GL_INT:
        case GL_UNSIGNED_INT:
        case GL_FLOAT:
        case GL_FIXED:          return 4;
        default:                return 4;
    }
}

static size_t pixel_bytes_per_pixel(GLenum fmt, GLenum type) {
    if (type == GL_UNSIGNED_SHORT_5_6_5 || type == GL_UNSIGNED_SHORT_4_4_4_4 || type == GL_UNSIGNED_SHORT_5_5_5_1) {
        return 2;
    }
    switch (fmt) {
        case GL_ALPHA:
        case GL_LUMINANCE:       return 1;
        case GL_LUMINANCE_ALPHA: return 2;
        case GL_RGB:             return 3;
        case GL_RGBA:            return 4;
        default:                 return 4;
    }
}

static size_t calc_image_bytes(GLsizei w, GLsizei h, GLenum fmt, GLenum type) {
    if (w <= 0 || h <= 0) return 0;
    size_t row = (size_t)w * pixel_bytes_per_pixel(fmt, type);
    size_t align = (g_unpack_align > 0) ? (size_t)g_unpack_align : 4u;
    size_t padded = (row + align - 1u) & ~(align - 1u);
    return (size_t)(h - 1) * padded + row;
}

static uint32_t float_bits(float f) {
    uint32_t u = 0;
    memcpy(&u, &f, 4);
    return u;
}

/* Pack enabled vertex attribs (plus optional inline index bytes) into a single buffer for draw calls. */
static uint8_t* pack_draw_payload(uint32_t first_plus_count,
                                  const void* inline_idx, uint32_t idx_bytes,
                                  uint32_t* out_attrib_count, uint32_t* out_total_len) {
    uint32_t n_attr = 0;
    size_t blob_bytes = 0;
    for (int i = 0; i < MAX_ATTRIBS; ++i) {
        if (!g_attribs[i].enabled) continue;
        ++n_attr;
        if (g_attribs[i].vbo == 0 && g_attribs[i].ptr != NULL) {
            size_t elem_sz = (size_t)g_attribs[i].size * gl_type_size(g_attribs[i].type);
            size_t stride = g_attribs[i].stride > 0 ? (size_t)g_attribs[i].stride : elem_sz;
            if (first_plus_count > 0) {
                size_t len = (size_t)(first_plus_count - 1u) * stride + elem_sz;
                len = (len + 3u) & ~(size_t)3u;
                blob_bytes += len;
            }
        }
    }
    size_t desc_bytes = (size_t)n_attr * sizeof(struct BanyanGpuDrawAttrib);
    size_t total = desc_bytes + idx_bytes + blob_bytes;
    *out_attrib_count = n_attr;
    *out_total_len = (uint32_t)total;
    if (total == 0) return NULL;
    uint8_t* buf = (uint8_t*)malloc(total);
    if (!buf) {
        *out_attrib_count = 0;
        *out_total_len = 0;
        return NULL;
    }
    struct BanyanGpuDrawAttrib* descs = (struct BanyanGpuDrawAttrib*)buf;
    if (idx_bytes > 0 && inline_idx) {
        memcpy(buf + desc_bytes, inline_idx, idx_bytes);
    }
    uint8_t* blob = buf + desc_bytes + idx_bytes;
    uint32_t off = 0;
    uint32_t di = 0;
    for (int i = 0; i < MAX_ATTRIBS; ++i) {
        if (!g_attribs[i].enabled) continue;
        struct BanyanGpuDrawAttrib d;
        memset(&d, 0, sizeof(d));
        d.index = (uint32_t)i;
        d.size = g_attribs[i].size;
        d.type = g_attribs[i].type;
        d.normalized = g_attribs[i].normalized;
        d.stride = g_attribs[i].stride;
        d.vbo = g_attribs[i].vbo;
        if (d.vbo != 0) {
            d.byte_offset = (uint32_t)(uintptr_t)g_attribs[i].ptr;
            d.data_len = 0;
        } else if (g_attribs[i].ptr != NULL && first_plus_count > 0) {
            size_t elem_sz = (size_t)g_attribs[i].size * gl_type_size(g_attribs[i].type);
            size_t stride = g_attribs[i].stride > 0 ? (size_t)g_attribs[i].stride : elem_sz;
            size_t len = (size_t)(first_plus_count - 1u) * stride + elem_sz;
            d.byte_offset = off;
            d.data_len = (uint32_t)len;
            memcpy(blob + off, g_attribs[i].ptr, len);
            off += (uint32_t)((len + 3u) & ~(size_t)3u);
        }
        descs[di++] = d;
    }
    return buf;
}

/* ---- GLES 2.0 entry points ---- */

void glViewport(GLint x, GLint y, GLsizei width, GLsizei height) {
    if (!ensure_bridge()) return;
    uint32_t a[6] = {(uint32_t)x, (uint32_t)y, (uint32_t)width, (uint32_t)height, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_VIEWPORT, a, NULL, 0);
}

void glClearColor(GLclampf r, GLclampf g, GLclampf b, GLclampf a) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {float_bits(r), float_bits(g), float_bits(b), float_bits(a), 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_CLEAR_COLOR, args, NULL, 0);
}

void glClear(GLbitfield mask) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {mask, 0, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_CLEAR, args, NULL, 0);
}

void glEnable(GLenum cap) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {cap, 0, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_ENABLE, args, NULL, 0);
}

void glDisable(GLenum cap) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {cap, 0, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_DISABLE, args, NULL, 0);
}

void glBlendFunc(GLenum sfactor, GLenum dfactor) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {sfactor, dfactor, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_BLEND_FUNC, args, NULL, 0);
}

void glBlendFuncSeparate(GLenum srcRGB, GLenum dstRGB, GLenum srcAlpha, GLenum dstAlpha) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {srcRGB, dstRGB, srcAlpha, dstAlpha, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_BLEND_FUNC_SEPARATE, args, NULL, 0);
}

void glBlendColor(GLclampf r, GLclampf g, GLclampf b, GLclampf a) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {float_bits(r), float_bits(g), float_bits(b), float_bits(a), 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_BLEND_COLOR, args, NULL, 0);
}

void glBlendEquationSeparate(GLenum modeRGB, GLenum modeAlpha) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {modeRGB, modeAlpha, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_BLEND_EQUATION_SEPARATE, args, NULL, 0);
}

void glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {r, g, b, a, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_COLOR_MASK, args, NULL, 0);
}

void glDepthMask(GLboolean flag) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {flag, 0, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_DEPTH_MASK, args, NULL, 0);
}

void glDepthFunc(GLenum func) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {func, 0, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_DEPTH_FUNC, args, NULL, 0);
}

void glCullFace(GLenum mode) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {mode, 0, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_CULL_FACE, args, NULL, 0);
}

void glScissor(GLint x, GLint y, GLsizei w, GLsizei h) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {(uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_SCISSOR, args, NULL, 0);
}

void glPixelStorei(GLenum pname, GLint param) {
    if (pname == GL_UNPACK_ALIGNMENT) g_unpack_align = param;
    if (!ensure_bridge()) return;
    uint32_t args[6] = {pname, (uint32_t)param, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_PIXEL_STOREI, args, NULL, 0);
}

void glFlush(void) {
    if (!ensure_bridge()) return;
    g_bridge.async_fn(BGPU_OP_GL_FLUSH, NULL, NULL, 0);
}

void glFinish(void) {
    if (!ensure_bridge()) return;
    flush_active_fbo_to_memfd();
    struct BanyanGpuReplyHeader rep;
    g_bridge.sync_fn(BGPU_OP_GL_FINISH, NULL, NULL, 0, &rep, NULL, 0);
}

GLenum glGetError(void) {
    if (!ensure_bridge()) return GL_NO_ERROR;
    struct BanyanGpuReplyHeader rep;
    if (g_bridge.sync_fn(BGPU_OP_GL_GET_ERROR, NULL, NULL, 0, &rep, NULL, 0) != 0) return GL_NO_ERROR;
    return (GLenum)rep.result;
}

const GLubyte* glGetString(GLenum name) {
    static char g_vendor[128] = "BanyanOS";
    static char g_renderer[128] = "Mali-G615 (Banyan GLES2 Passthrough)";
    static char g_version[128] = "OpenGL ES 2.0 Banyan";
    static char g_glsl[128] = "OpenGL ES GLSL ES 1.00";
    static const char* g_ext =
        "GL_OES_EGL_image GL_OES_depth24 GL_OES_packed_depth_stencil "
        "GL_OES_rgb8_rgba8 GL_OES_texture_npot GL_EXT_texture_format_BGRA8888";
    if (name == GL_EXTENSIONS) return (const GLubyte*)g_ext;
    if (ensure_bridge()) {
        uint32_t args[6] = {name, 0, 0, 0, 0, 0};
        struct BanyanGpuReplyHeader rep;
        char buf[128];
        memset(buf, 0, sizeof(buf));
        if (g_bridge.sync_fn(BGPU_OP_GL_GET_STRING, args, NULL, 0, &rep, buf, sizeof(buf) - 1) == 0 && buf[0]) {
            if (name == GL_VENDOR) { strncpy(g_vendor, buf, 127); return (const GLubyte*)g_vendor; }
            if (name == GL_RENDERER) { strncpy(g_renderer, buf, 127); return (const GLubyte*)g_renderer; }
            if (name == GL_VERSION) { strncpy(g_version, buf, 127); return (const GLubyte*)g_version; }
            if (name == GL_SHADING_LANGUAGE_VERSION) { strncpy(g_glsl, buf, 127); return (const GLubyte*)g_glsl; }
        }
    }
    switch (name) {
        case GL_VENDOR:   return (const GLubyte*)g_vendor;
        case GL_RENDERER: return (const GLubyte*)g_renderer;
        case GL_VERSION:  return (const GLubyte*)g_version;
        case GL_SHADING_LANGUAGE_VERSION: return (const GLubyte*)g_glsl;
        default:          return (const GLubyte*)"";
    }
}

void glGetIntegerv(GLenum pname, GLint* params) {
    if (!params) return;
    if (pname == GL_ARRAY_BUFFER_BINDING) { *params = (GLint)g_array_buf; return; }
    if (pname == GL_ELEMENT_ARRAY_BUFFER_BINDING) { *params = (GLint)g_elem_buf; return; }
    if (pname == GL_UNPACK_ALIGNMENT) { *params = g_unpack_align; return; }
    if (pname == GL_MAX_TEXTURE_SIZE) { *params = 4096; return; }
    uint32_t cnt = (pname == GL_VIEWPORT || pname == GL_SCISSOR_BOX) ? 4u :
                   (pname == GL_MAX_VIEWPORT_DIMS ? 2u : 1u);
    if (!ensure_bridge()) {
        for (uint32_t i = 0; i < cnt; ++i) params[i] = 0;
        return;
    }
    uint32_t args[6] = {pname, cnt, 0, 0, 0, 0};
    struct BanyanGpuReplyHeader rep;
    g_bridge.sync_fn(BGPU_OP_GL_GET_INTEGERV, args, NULL, 0, &rep, params, cnt * 4u);
}

GLuint glCreateShader(GLenum type) {
    if (!ensure_bridge()) return 0;
    uint32_t args[6] = {type, 0, 0, 0, 0, 0};
    struct BanyanGpuReplyHeader rep;
    if (g_bridge.sync_fn(BGPU_OP_GL_CREATE_SHADER, args, NULL, 0, &rep, NULL, 0) != 0) return 0;
    return rep.result;
}

void glDeleteShader(GLuint shader) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {shader, 0, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_DELETE_SHADER, args, NULL, 0);
}

void glShaderSource(GLuint shader, GLsizei count, const GLchar* const* string, const GLint* length) {
    if (!ensure_bridge() || count <= 0 || !string) return;
    size_t total = 0;
    for (GLsizei i = 0; i < count; ++i) {
        if (!string[i]) continue;
        total += (length && length[i] >= 0) ? (size_t)length[i] : strlen(string[i]);
    }
    char* joined = (char*)malloc(total + 1u);
    if (!joined) return;
    size_t off = 0;
    for (GLsizei i = 0; i < count; ++i) {
        if (!string[i]) continue;
        size_t n = (length && length[i] >= 0) ? (size_t)length[i] : strlen(string[i]);
        memcpy(joined + off, string[i], n);
        off += n;
    }
    joined[off] = '\0';
    uint32_t args[6] = {shader, 0, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_SHADER_SOURCE, args, joined, (uint32_t)off);
    free(joined);
}

void glCompileShader(GLuint shader) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {shader, 0, 0, 0, 0, 0};
    struct BanyanGpuReplyHeader rep;
    g_bridge.sync_fn(BGPU_OP_GL_COMPILE_SHADER, args, NULL, 0, &rep, NULL, 0);
}

void glGetShaderiv(GLuint shader, GLenum pname, GLint* params) {
    if (!params) return;
    if (!ensure_bridge()) { *params = 0; return; }
    uint32_t args[6] = {shader, pname, 0, 0, 0, 0};
    struct BanyanGpuReplyHeader rep;
    if (g_bridge.sync_fn(BGPU_OP_GL_GET_SHADERIV, args, NULL, 0, &rep, NULL, 0) != 0) {
        *params = 0;
        return;
    }
    *params = (GLint)rep.result;
}

void glGetShaderInfoLog(GLuint shader, GLsizei bufSize, GLsizei* length, GLchar* infoLog) {
    if (!infoLog || bufSize <= 0) return;
    infoLog[0] = '\0';
    if (length) *length = 0;
    if (!ensure_bridge()) return;
    uint32_t args[6] = {shader, 0, 0, 0, 0, 0};
    struct BanyanGpuReplyHeader rep;
    if (g_bridge.sync_fn(BGPU_OP_GL_GET_SHADER_INFO_LOG, args, NULL, 0, &rep, infoLog, (uint32_t)bufSize) == 0) {
        infoLog[bufSize - 1] = '\0';
        if (length) *length = (GLsizei)strlen(infoLog);
    }
}

void glGetShaderSource(GLuint shader, GLsizei bufSize, GLsizei* length, GLchar* source) {
    if (!source || bufSize <= 0) return;
    source[0] = '\0';
    if (length) *length = 0;
    if (!ensure_bridge()) return;
    uint32_t args[6] = {shader, 0, 0, 0, 0, 0};
    struct BanyanGpuReplyHeader rep;
    if (g_bridge.sync_fn(BGPU_OP_GL_GET_SHADER_SOURCE, args, NULL, 0, &rep, source, (uint32_t)bufSize) == 0) {
        source[bufSize - 1] = '\0';
        if (length) *length = (GLsizei)strlen(source);
    }
}

GLuint glCreateProgram(void) {
    if (!ensure_bridge()) return 0;
    struct BanyanGpuReplyHeader rep;
    if (g_bridge.sync_fn(BGPU_OP_GL_CREATE_PROGRAM, NULL, NULL, 0, &rep, NULL, 0) != 0) return 0;
    return rep.result;
}

void glDeleteProgram(GLuint program) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {program, 0, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_DELETE_PROGRAM, args, NULL, 0);
}

void glAttachShader(GLuint program, GLuint shader) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {program, shader, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_ATTACH_SHADER, args, NULL, 0);
}

void glDetachShader(GLuint program, GLuint shader) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {program, shader, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_DETACH_SHADER, args, NULL, 0);
}

void glBindAttribLocation(GLuint program, GLuint index, const GLchar* name) {
    if (!ensure_bridge() || !name) return;
    uint32_t args[6] = {program, index, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_BIND_ATTRIB_LOCATION, args, name, (uint32_t)strlen(name));
}

void glLinkProgram(GLuint program) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {program, 0, 0, 0, 0, 0};
    struct BanyanGpuReplyHeader rep;
    g_bridge.sync_fn(BGPU_OP_GL_LINK_PROGRAM, args, NULL, 0, &rep, NULL, 0);
}

void glGetProgramiv(GLuint program, GLenum pname, GLint* params) {
    if (!params) return;
    if (!ensure_bridge()) { *params = 0; return; }
    uint32_t args[6] = {program, pname, 0, 0, 0, 0};
    struct BanyanGpuReplyHeader rep;
    if (g_bridge.sync_fn(BGPU_OP_GL_GET_PROGRAMIV, args, NULL, 0, &rep, NULL, 0) != 0) {
        *params = 0;
        return;
    }
    *params = (GLint)rep.result;
}

void glGetProgramInfoLog(GLuint program, GLsizei bufSize, GLsizei* length, GLchar* infoLog) {
    if (!infoLog || bufSize <= 0) return;
    infoLog[0] = '\0';
    if (length) *length = 0;
    if (!ensure_bridge()) return;
    uint32_t args[6] = {program, 0, 0, 0, 0, 0};
    struct BanyanGpuReplyHeader rep;
    if (g_bridge.sync_fn(BGPU_OP_GL_GET_PROGRAM_INFO_LOG, args, NULL, 0, &rep, infoLog, (uint32_t)bufSize) == 0) {
        infoLog[bufSize - 1] = '\0';
        if (length) *length = (GLsizei)strlen(infoLog);
    }
}

void glUseProgram(GLuint program) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {program, 0, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_USE_PROGRAM, args, NULL, 0);
}

GLint glGetUniformLocation(GLuint program, const GLchar* name) {
    if (!ensure_bridge() || !name) return -1;
    uint32_t args[6] = {program, 0, 0, 0, 0, 0};
    struct BanyanGpuReplyHeader rep;
    if (g_bridge.sync_fn(BGPU_OP_GL_GET_UNIFORM_LOCATION, args, name, (uint32_t)strlen(name), &rep, NULL, 0) != 0) {
        return -1;
    }
    return (GLint)rep.result;
}

GLint glGetAttribLocation(GLuint program, const GLchar* name) {
    if (!ensure_bridge() || !name) return -1;
    uint32_t args[6] = {program, 0, 0, 0, 0, 0};
    struct BanyanGpuReplyHeader rep;
    if (g_bridge.sync_fn(BGPU_OP_GL_GET_ATTRIB_LOCATION, args, name, (uint32_t)strlen(name), &rep, NULL, 0) != 0) {
        return -1;
    }
    return (GLint)rep.result;
}

void glUniform1i(GLint loc, GLint v0) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {(uint32_t)loc, (uint32_t)v0, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_UNIFORM1I, args, NULL, 0);
}

void glUniform1f(GLint loc, GLfloat v0) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {(uint32_t)loc, float_bits(v0), 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_UNIFORM1F, args, NULL, 0);
}

void glUniform2f(GLint loc, GLfloat v0, GLfloat v1) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {(uint32_t)loc, float_bits(v0), float_bits(v1), 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_UNIFORM2F, args, NULL, 0);
}

void glUniform3f(GLint loc, GLfloat v0, GLfloat v1, GLfloat v2) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {(uint32_t)loc, float_bits(v0), float_bits(v1), float_bits(v2), 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_UNIFORM3F, args, NULL, 0);
}

void glUniform4f(GLint loc, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {(uint32_t)loc, float_bits(v0), float_bits(v1), float_bits(v2), float_bits(v3), 0};
    g_bridge.async_fn(BGPU_OP_GL_UNIFORM4F, args, NULL, 0);
}

void glUniform4fv(GLint loc, GLsizei count, const GLfloat* value) {
    if (!ensure_bridge() || count <= 0 || !value) return;
    uint32_t args[6] = {(uint32_t)loc, (uint32_t)count, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_UNIFORM4FV, args, value, (uint32_t)(count * 16));
}

void glUniform1iv(GLint loc, GLsizei count, const GLint* value) {
    if (!ensure_bridge() || count <= 0 || !value) return;
    uint32_t args[6] = {(uint32_t)loc, (uint32_t)count, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_UNIFORM1IV, args, value, (uint32_t)(count * 4));
}

void glUniform1fv(GLint loc, GLsizei count, const GLfloat* value) {
    if (!ensure_bridge() || count <= 0 || !value) return;
    uint32_t args[6] = {(uint32_t)loc, (uint32_t)count, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_UNIFORM1FV, args, value, (uint32_t)(count * 4));
}

void glUniformMatrix4fv(GLint loc, GLsizei count, GLboolean transpose, const GLfloat* value) {
    if (!ensure_bridge() || count <= 0 || !value) return;
    uint32_t args[6] = {(uint32_t)loc, (uint32_t)count, (uint32_t)transpose, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_UNIFORM_MATRIX4FV, args, value, (uint32_t)(count * 64));
}

void glVertexAttrib4f(GLuint index, GLfloat x, GLfloat y, GLfloat z, GLfloat w) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {index, float_bits(x), float_bits(y), float_bits(z), float_bits(w), 0};
    g_bridge.async_fn(BGPU_OP_GL_VERTEX_ATTRIB_4F, args, NULL, 0);
}

void glGenBuffers(GLsizei n, GLuint* buffers) {
    if (n <= 0 || !buffers) return;
    if (!ensure_bridge()) { memset(buffers, 0, (size_t)n * 4u); return; }
    uint32_t args[6] = {(uint32_t)n, 0, 0, 0, 0, 0};
    struct BanyanGpuReplyHeader rep;
    g_bridge.sync_fn(BGPU_OP_GL_GEN_BUFFERS, args, NULL, 0, &rep, buffers, (uint32_t)(n * 4));
}

void glDeleteBuffers(GLsizei n, const GLuint* buffers) {
    if (n <= 0 || !buffers || !ensure_bridge()) return;
    g_bridge.async_fn(BGPU_OP_GL_DELETE_BUFFERS, NULL, buffers, (uint32_t)(n * 4));
}

void glBindBuffer(GLenum target, GLuint buffer) {
    if (target == GL_ARRAY_BUFFER) g_array_buf = buffer;
    else if (target == GL_ELEMENT_ARRAY_BUFFER) g_elem_buf = buffer;
    if (!ensure_bridge()) return;
    uint32_t args[6] = {target, buffer, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_BIND_BUFFER, args, NULL, 0);
}

void glBufferData(GLenum target, GLsizeiptr size, const void* data, GLenum usage) {
    if (!ensure_bridge() || size < 0) return;
    uint32_t args[6] = {target, usage, (uint32_t)size, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_BUFFER_DATA, args, data, data ? (uint32_t)size : 0u);
}

void glBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const void* data) {
    if (!ensure_bridge() || !data || size <= 0) return;
    uint32_t args[6] = {target, (uint32_t)offset, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_BUFFER_SUB_DATA, args, data, (uint32_t)size);
}

void glGenTextures(GLsizei n, GLuint* textures) {
    if (n <= 0 || !textures) return;
    if (!ensure_bridge()) { memset(textures, 0, (size_t)n * 4u); return; }
    uint32_t args[6] = {(uint32_t)n, 0, 0, 0, 0, 0};
    struct BanyanGpuReplyHeader rep;
    g_bridge.sync_fn(BGPU_OP_GL_GEN_TEXTURES, args, NULL, 0, &rep, textures, (uint32_t)(n * 4));
}

void glDeleteTextures(GLsizei n, const GLuint* textures) {
    if (n <= 0 || !textures) return;
    pthread_mutex_lock(&g_state_mu);
    for (GLsizei i = 0; i < n; ++i) {
        tex_cache_invalidate(textures[i]);
        egl_target_invalidate(textures[i]);
    }
    pthread_mutex_unlock(&g_state_mu);
    if (!ensure_bridge()) return;
    g_bridge.async_fn(BGPU_OP_GL_DELETE_TEXTURES, NULL, textures, (uint32_t)(n * 4));
}

void glActiveTexture(GLenum texture) {
    if (texture >= GL_TEXTURE0 && texture < GL_TEXTURE0 + MAX_TEX_UNITS) {
        g_active_tex_unit = texture - GL_TEXTURE0;
    }
    if (!ensure_bridge()) return;
    uint32_t args[6] = {texture, 0, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_ACTIVE_TEXTURE, args, NULL, 0);
}

void glBindTexture(GLenum target, GLuint texture) {
    if (g_active_tex_unit < MAX_TEX_UNITS) g_bound_tex[g_active_tex_unit] = texture;
    if (!ensure_bridge()) return;
    uint32_t args[6] = {target, texture, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_BIND_TEXTURE, args, NULL, 0);
}

void glTexParameteri(GLenum target, GLenum pname, GLint param) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {target, pname, (uint32_t)param, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_TEX_PARAMETERI, args, NULL, 0);
}

void glTexImage2D(GLenum target, GLint level, GLint internalformat,
                  GLsizei width, GLsizei height, GLint border,
                  GLenum format, GLenum type, const void* pixels) {
    (void)border;
    if (!ensure_bridge()) return;
    pthread_mutex_lock(&g_state_mu);
    if (g_active_tex_unit < MAX_TEX_UNITS) tex_cache_invalidate(g_bound_tex[g_active_tex_unit]);
    pthread_mutex_unlock(&g_state_mu);
    struct BanyanGpuTexHeader th;
    th.target = target;
    th.level = level;
    th.internal_format = internalformat;
    th.width = width;
    th.height = height;
    th.yoffset = 0;
    th.format = format;
    th.type = type;
    uint32_t bytes = pixels ? (uint32_t)calc_image_bytes(width, height, format, type) : 0u;
    g_bridge.async_iov_fn(BGPU_OP_GL_TEX_IMAGE_2D, NULL, &th, sizeof(th), pixels, bytes);
}

void glTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset,
                     GLsizei width, GLsizei height, GLenum format, GLenum type, const void* pixels) {
    if (!ensure_bridge() || !pixels) return;
    pthread_mutex_lock(&g_state_mu);
    if (g_active_tex_unit < MAX_TEX_UNITS) tex_cache_invalidate(g_bound_tex[g_active_tex_unit]);
    pthread_mutex_unlock(&g_state_mu);
    struct BanyanGpuTexHeader th;
    th.target = target;
    th.level = level;
    th.internal_format = xoffset;
    th.width = width;
    th.height = height;
    th.yoffset = yoffset;
    th.format = format;
    th.type = type;
    uint32_t bytes = (uint32_t)calc_image_bytes(width, height, format, type);
    g_bridge.async_iov_fn(BGPU_OP_GL_TEX_SUB_IMAGE_2D, NULL, &th, sizeof(th), pixels, bytes);
}

void glGenFramebuffers(GLsizei n, GLuint* fbs) {
    if (n <= 0 || !fbs) return;
    if (!ensure_bridge()) { memset(fbs, 0, (size_t)n * 4u); return; }
    uint32_t args[6] = {(uint32_t)n, 0, 0, 0, 0, 0};
    struct BanyanGpuReplyHeader rep;
    g_bridge.sync_fn(BGPU_OP_GL_GEN_FRAMEBUFFERS, args, NULL, 0, &rep, fbs, (uint32_t)(n * 4));
}

void glDeleteFramebuffers(GLsizei n, const GLuint* fbs) {
    if (n <= 0 || !fbs || !ensure_bridge()) return;
    for (GLsizei i = 0; i < n; ++i) {
        if (fbs[i] != 0 && fbs[i] == g_bound_fbo) {
            flush_active_fbo_to_memfd();
            g_bound_fbo = 0;
        }
    }
    g_bridge.async_fn(BGPU_OP_GL_DELETE_FRAMEBUFFERS, NULL, fbs, (uint32_t)(n * 4));
}

void glBindFramebuffer(GLenum target, GLuint fb) {
    if (!ensure_bridge()) return;
    if (g_bound_fbo != 0 && fb != g_bound_fbo) {
        flush_active_fbo_to_memfd();
    }
    g_bound_fbo = fb;
    uint32_t args[6] = {target, fb, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_BIND_FRAMEBUFFER, args, NULL, 0);
}

void glFramebufferTexture2D(GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level) {
    if (!ensure_bridge()) return;
    if (attachment == 0x8CE0u /* GL_COLOR_ATTACHMENT0 */) {
        g_active_fbo_target = -1;
        pthread_mutex_lock(&g_state_mu);
        for (int i = 0; i < MAX_EGL_FBO_TARGETS; ++i) {
            if (g_egl_targets[i].in_use && g_egl_targets[i].tex == texture) {
                g_active_fbo_target = i;
                break;
            }
        }
        pthread_mutex_unlock(&g_state_mu);
    }
    uint32_t args[6] = {target, attachment, textarget, texture, (uint32_t)level, 0};
    g_bridge.async_fn(BGPU_OP_GL_FRAMEBUFFER_TEXTURE_2D, args, NULL, 0);
}

GLenum glCheckFramebufferStatus(GLenum target) {
    if (!ensure_bridge()) return GL_FRAMEBUFFER_COMPLETE;
    uint32_t args[6] = {target, 0, 0, 0, 0, 0};
    struct BanyanGpuReplyHeader rep;
    if (g_bridge.sync_fn(BGPU_OP_GL_CHECK_FRAMEBUFFER_STATUS, args, NULL, 0, &rep, NULL, 0) != 0) {
        return GL_FRAMEBUFFER_COMPLETE;
    }
    return (GLenum)rep.result;
}

/* OES FBO aliases imported by KitKat SurfaceFlinger */
void glGenFramebuffersOES(GLsizei n, GLuint* fbs) { glGenFramebuffers(n, fbs); }
void glDeleteFramebuffersOES(GLsizei n, const GLuint* fbs) { glDeleteFramebuffers(n, fbs); }
void glBindFramebufferOES(GLenum target, GLuint fb) { glBindFramebuffer(target, fb); }
void glFramebufferTexture2DOES(GLenum t, GLenum a, GLenum tt, GLuint tex, GLint lvl) {
    glFramebufferTexture2D(t, a, tt, tex, lvl);
}
GLenum glCheckFramebufferStatusOES(GLenum target) { return glCheckFramebufferStatus(target); }

void glEnableVertexAttribArray(GLuint index) {
    if (index < MAX_ATTRIBS) g_attribs[index].enabled = 1;
    if (!ensure_bridge()) return;
    uint32_t args[6] = {index, 0, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_ENABLE_VERTEX_ATTRIB_ARRAY, args, NULL, 0);
}

void glDisableVertexAttribArray(GLuint index) {
    if (index < MAX_ATTRIBS) g_attribs[index].enabled = 0;
    if (!ensure_bridge()) return;
    uint32_t args[6] = {index, 0, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_DISABLE_VERTEX_ATTRIB_ARRAY, args, NULL, 0);
}

void glVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized,
                           GLsizei stride, const void* pointer) {
    if (index < MAX_ATTRIBS) {
        g_attribs[index].size = size;
        g_attribs[index].type = type;
        g_attribs[index].normalized = normalized;
        g_attribs[index].stride = stride;
        g_attribs[index].ptr = pointer;
        g_attribs[index].vbo = g_array_buf;
    }
}

void glDrawArrays(GLenum mode, GLint first, GLsizei count) {
    if (!ensure_bridge() || count <= 0) return;
    uint32_t n_attr = 0, total_len = 0;
    uint32_t max_v = (uint32_t)(first + count);
    uint8_t* payload = pack_draw_payload(max_v, NULL, 0, &n_attr, &total_len);
    uint32_t args[6] = {mode, (uint32_t)first, (uint32_t)count, n_attr, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_DRAW_ARRAYS, args, payload, total_len);
    free(payload);
}

void glDrawElements(GLenum mode, GLsizei count, GLenum type, const void* indices) {
    if (!ensure_bridge() || count <= 0) return;
    uint32_t idx_bytes = 0;
    uint32_t max_v = 0;
    const void* inline_idx = NULL;
    if (g_elem_buf == 0 && indices != NULL) {
        size_t isz = (type == GL_UNSIGNED_BYTE) ? 1u : (type == GL_UNSIGNED_INT ? 4u : 2u);
        idx_bytes = (uint32_t)((size_t)count * isz);
        inline_idx = indices;
        for (GLsizei i = 0; i < count; ++i) {
            uint32_t idx = (type == GL_UNSIGNED_BYTE) ? ((const uint8_t*)indices)[i] :
                           (type == GL_UNSIGNED_INT ? ((const uint32_t*)indices)[i] :
                                                      ((const uint16_t*)indices)[i]);
            if (idx >= max_v) max_v = idx + 1u;
        }
    } else {
        max_v = (uint32_t)count;
    }
    uint32_t n_attr = 0, total_len = 0;
    uint8_t* payload = pack_draw_payload(max_v, inline_idx, idx_bytes, &n_attr, &total_len);
    uint32_t args[6] = {mode, (uint32_t)count, type, n_attr, idx_bytes, (uint32_t)(uintptr_t)indices};
    g_bridge.async_fn(BGPU_OP_GL_DRAW_ELEMENTS, args, payload, total_len);
    free(payload);
}

void glReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, void* data) {
    if (!ensure_bridge() || !data || w <= 0 || h <= 0) return;
    uint32_t args[6] = {(uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h, format, type};
    struct BanyanGpuReplyHeader rep;
    uint32_t cap = (uint32_t)calc_image_bytes(w, h, format, type);
    g_bridge.sync_fn(BGPU_OP_GL_READ_PIXELS, args, NULL, 0, &rep, data, cap);
}

/* Core Android SurfaceFlinger texture binding from gralloc ashmem GraphicBuffer */
void glEGLImageTargetTexture2DOES(GLenum target, GLeglImageOES image) {
    if (!ensure_bridge() || !image) return;
    BanyanGuestImage* img = (BanyanGuestImage*)image;
    if (img->magic != BANYAN_GUEST_IMAGE_MAGIC) return;
    {
        GLuint cur_tex_rec = (g_active_tex_unit < MAX_TEX_UNITS) ? g_bound_tex[g_active_tex_unit] : 0;
        egl_target_record(cur_tex_rec, img);
    }

    const uint8_t* src = NULL;
    if (img->base != 0 && img->nwb && img->nwb->handle && img->nwb->handle->pid == (int32_t)getpid()) {
        src = (const uint8_t*)img->base;
    }
    void* temp_map = NULL;
    size_t map_len = 0;
    if (!src && img->fd >= 0 && img->size > 0) {
        map_len = (size_t)img->size;
        temp_map = mmap(NULL, map_len, PROT_READ, MAP_SHARED, img->fd, 0);
        if (temp_map == MAP_FAILED) {
            LOGE("glEGLImageTargetTexture2DOES mmap(fd=%d, sz=%d) failed", img->fd, img->size);
            temp_map = NULL;
            return;
        }
        src = (const uint8_t*)temp_map + img->offset;
    }
    if (!src || img->width <= 0 || img->height <= 0) {
        if (temp_map) munmap(temp_map, map_len);
        return;
    }
    static int s_log_cnt = 0;
    if (s_log_cnt < 5) {
        LOGI("EGLImage upload #%d: %dx%d stride=%d fmt=%d fd=%d base=0x%lx",
             ++s_log_cnt, img->width, img->height, img->stride, img->format, img->fd, (unsigned long)img->base);
    }

    int32_t w = img->width;
    int32_t h = img->height;
    int32_t stride = img->stride > 0 ? img->stride : w;
    GLenum gl_fmt = GL_RGBA;
    GLenum gl_type = GL_UNSIGNED_BYTE;
    size_t bpp = 4u;
    int swap_rb = 0;
    int force_opaque = 0;
    if (img->format == BANYAN_HAL_PIXEL_FORMAT_RGB_565) {
        gl_fmt = GL_RGB; gl_type = GL_UNSIGNED_SHORT_5_6_5; bpp = 2u;
    } else if (img->format == BANYAN_HAL_PIXEL_FORMAT_RGB_888) {
        gl_fmt = GL_RGB; gl_type = GL_UNSIGNED_BYTE; bpp = 3u;
    } else if (img->format == BANYAN_HAL_PIXEL_FORMAT_BGRA_8888) {
        gl_fmt = GL_RGBA; gl_type = GL_UNSIGNED_BYTE; bpp = 4u; swap_rb = 1;
    } else if (img->format == BANYAN_HAL_PIXEL_FORMAT_RGBX_8888) {
        /* RGBX has undefined alpha in memory; opaque textures must force alpha to 1. */
        gl_fmt = GL_RGBA; gl_type = GL_UNSIGNED_BYTE; bpp = 4u; force_opaque = 1;
    }

    size_t total_src_bytes = (size_t)h * (size_t)stride * bpp;
    /* Skip CPU pixel hashing for GRALLOC_USAGE_HW_RENDER (0x200) surfaces: their pixels live in
     * HostGpuServer's shared Mali-G615 texture (updated via BGPU_OP_EGL_PUBLISH_SHM_SURF). */
    const int is_hw_rendered = (img->nwb && (img->nwb->usage & 0x0200));
    if (!is_hw_rendered) {
        uint64_t fhash = hash_buffer_fast(src, total_src_bytes);
        GLuint cur_tex = (g_active_tex_unit < MAX_TEX_UNITS) ? g_bound_tex[g_active_tex_unit] : 0;
        pthread_mutex_lock(&g_state_mu);
        int hit = (cur_tex != 0) && tex_cache_match_and_update(cur_tex, w, h, img->format, fhash);
        pthread_mutex_unlock(&g_state_mu);
        if (hit) {
            if (temp_map) munmap(temp_map, map_len);
            return;
        }
    }

    struct BanyanGpuTexHeader th;
    th.target = (target == 0x8D65u) ? GL_TEXTURE_2D : target;
    th.level = 0;
    th.internal_format = (int32_t)gl_fmt;
    th.width = w;
    th.height = h;
    th.yoffset = 0;
    th.format = gl_fmt;
    th.type = gl_type;

    /* Phase 2 zero-copy path: register memfd once via SCM_RIGHTS, then send only 72 bytes. */
    if (img->fd >= 0 && img->size > 0 && img->offset >= 0 &&
        (size_t)img->offset + total_src_bytes <= (size_t)img->size) {
        uint32_t shm_id = shm_cache_get_or_register(img->fd, (uint32_t)img->size);
        if (shm_id != 0) {
            uint32_t flags = (swap_rb ? 1u : 0u) | (force_opaque ? 2u : 0u);
            uint32_t args[6] = {shm_id, (uint32_t)img->offset, (uint32_t)stride, flags, 0, 0};
            if (g_bridge.async_fn(BGPU_OP_GL_TEX_IMAGE_SHM, args, &th, sizeof(th)) == 0) {
                if (temp_map) munmap(temp_map, map_len);
                return;
            }
        }
    }

    size_t row_bytes = (size_t)w * bpp;
    size_t out_bytes = row_bytes * (size_t)h;
    const uint8_t* upload_ptr = src;
    uint8_t* packed = NULL;
    if (stride != w || swap_rb || force_opaque) {
        packed = (uint8_t*)malloc(out_bytes);
        if (!packed) {
            if (temp_map) munmap(temp_map, map_len);
            return;
        }
        size_t src_stride_bytes = (size_t)stride * bpp;
        for (int32_t y = 0; y < h; ++y) {
            const uint8_t* srow = src + (size_t)y * src_stride_bytes;
            uint8_t* drow = packed + (size_t)y * row_bytes;
            if (swap_rb) {
                for (int32_t x = 0; x < w; ++x) {
                    drow[x * 4 + 0] = srow[x * 4 + 2];
                    drow[x * 4 + 1] = srow[x * 4 + 1];
                    drow[x * 4 + 2] = srow[x * 4 + 0];
                    drow[x * 4 + 3] = srow[x * 4 + 3];
                }
            } else if (force_opaque) {
                for (int32_t x = 0; x < w; ++x) {
                    drow[x * 4 + 0] = srow[x * 4 + 0];
                    drow[x * 4 + 1] = srow[x * 4 + 1];
                    drow[x * 4 + 2] = srow[x * 4 + 2];
                    drow[x * 4 + 3] = 0xFF;
                }
            } else {
                memcpy(drow, srow, row_bytes);
            }
        }
        upload_ptr = packed;
    }

    g_bridge.async_iov_fn(BGPU_OP_GL_TEX_IMAGE_2D, NULL, &th, sizeof(th), upload_ptr, (uint32_t)out_bytes);
    free(packed);
    if (temp_map) munmap(temp_map, map_len);
}

/* ---- Lollipop+ HWUI stencil, blend equation, mipmap, query & renderbuffer entry points ---- */

void glStencilFunc(GLenum func, GLint ref, GLuint mask) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {func, (uint32_t)ref, mask, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_STENCIL_FUNC, args, NULL, 0);
}

void glStencilOp(GLenum fail, GLenum zfail, GLenum zpass) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {fail, zfail, zpass, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_STENCIL_OP, args, NULL, 0);
}

void glClearStencil(GLint s) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {(uint32_t)s, 0, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_CLEAR_STENCIL, args, NULL, 0);
}

void glBlendEquation(GLenum mode) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {mode, 0, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_BLEND_EQUATION, args, NULL, 0);
}

void glGenerateMipmap(GLenum target) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {target, 0, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_GENERATE_MIPMAP, args, NULL, 0);
}

void glCopyTexSubImage2D(GLenum target, GLint level, GLint xoff, GLint yoff,
                         GLint x, GLint y, GLsizei w, GLsizei h) {
    if (!ensure_bridge()) return;
    uint32_t xy = ((uint32_t)x & 0xFFFFu) | (((uint32_t)y & 0xFFFFu) << 16);
    uint32_t wh = ((uint32_t)w & 0xFFFFu) | (((uint32_t)h & 0xFFFFu) << 16);
    uint32_t args[6] = {target, (uint32_t)level, (uint32_t)xoff, (uint32_t)yoff, xy, wh};
    g_bridge.async_fn(BGPU_OP_GL_COPY_TEX_SUB_IMAGE_2D, args, NULL, 0);
}

GLboolean glIsEnabled(GLenum cap) {
    if (!ensure_bridge()) return 0;
    uint32_t args[6] = {cap, 0, 0, 0, 0, 0};
    struct BanyanGpuReplyHeader rep;
    if (g_bridge.sync_fn(BGPU_OP_GL_IS_ENABLED, args, NULL, 0, &rep, NULL, 0) != 0) return 0;
    return rep.result ? 1 : 0;
}

void glGenRenderbuffers(GLsizei n, GLuint* rbs) {
    if (n <= 0 || !rbs || !ensure_bridge()) return;
    uint32_t args[6] = {(uint32_t)n, 0, 0, 0, 0, 0};
    struct BanyanGpuReplyHeader rep;
    g_bridge.sync_fn(BGPU_OP_GL_GEN_RENDERBUFFERS, args, NULL, 0, &rep, rbs, (uint32_t)(n * 4));
}

void glDeleteRenderbuffers(GLsizei n, const GLuint* rbs) {
    if (n <= 0 || !rbs || !ensure_bridge()) return;
    g_bridge.async_fn(BGPU_OP_GL_DELETE_RENDERBUFFERS, NULL, rbs, (uint32_t)(n * 4));
}

void glBindRenderbuffer(GLenum target, GLuint rb) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {target, rb, 0, 0, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_BIND_RENDERBUFFER, args, NULL, 0);
}

void glRenderbufferStorage(GLenum target, GLenum internalformat, GLsizei width, GLsizei height) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {target, internalformat, (uint32_t)width, (uint32_t)height, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_RENDERBUFFER_STORAGE, args, NULL, 0);
}

void glFramebufferRenderbuffer(GLenum target, GLenum attachment, GLenum rbtarget, GLuint rb) {
    if (!ensure_bridge()) return;
    uint32_t args[6] = {target, attachment, rbtarget, rb, 0, 0};
    g_bridge.async_fn(BGPU_OP_GL_FRAMEBUFFER_RENDERBUFFER, args, NULL, 0);
}
