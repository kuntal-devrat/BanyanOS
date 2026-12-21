/*
 * BanyanOS Guest Camera HAL (camera.default.so)
 * Targets Android 4.4.2 KitKat (CAMERA_MODULE_API_VERSION_1_0 / CAMERA_DEVICE_API_VERSION_1_0, ARM32).
 *
 * Connects to host Camera2 bridge on abstract Unix socket \0banyan_cam_<sid>
 * (app/src/main/java/com/hexadecinull/vineos/engine/banyan/BanyanCameraBridge.kt)
 * to stream real back-camera NV21 preview frames and real JPEG still captures.
 * Falls back cleanly to NV21 color bars if CAMERA permission isn't granted or host camera is busy.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define HARDWARE_MODULE_TAG 0x48574d54u  /* 'HWMT' */
#define HARDWARE_DEVICE_TAG 0x48574454u  /* 'HWDT' */
#define HARDWARE_MAKE_API_VERSION(maj, min) ((((maj) & 0xffu) << 8) | ((min) & 0xffu))
#define CAMERA_MODULE_API_VERSION_1_0 HARDWARE_MAKE_API_VERSION(1, 0)
#define CAMERA_DEVICE_API_VERSION_1_0 HARDWARE_MAKE_API_VERSION(1, 0)
#define CAMERA_HAL_API_VERSION_NORMAL_CONNECT 0

#define CAMERA_FACING_BACK 0

#define CAMERA_MSG_ERROR            0x001
#define CAMERA_MSG_SHUTTER          0x002
#define CAMERA_MSG_FOCUS            0x004
#define CAMERA_MSG_PREVIEW_FRAME    0x010
#define CAMERA_MSG_RAW_IMAGE        0x080
#define CAMERA_MSG_COMPRESSED_IMAGE 0x100
#define CAMERA_MSG_PREVIEW_METADATA 0x400

/* Host Camera2 bridge wire protocol */
#define BCAM_OP_START   1u
#define BCAM_OP_STOP    2u
#define BCAM_OP_CAPTURE 3u
#define BFRM_KIND_NV21  1u
#define BFRM_KIND_JPEG  2u

struct bcam_cmd {
    char magic[4];     /* "BCAM" */
    uint32_t op;
    uint32_t width;
    uint32_t height;
};

struct bfrm_hdr {
    char magic[4];     /* "BFRM" */
    uint32_t kind;
    uint32_t width;
    uint32_t height;
    uint32_t len;
};

/* Exact ARM32 AOSP 4.4 hardware/hardware.h structs */
struct hw_module_t;
struct hw_device_t;

struct hw_module_methods_t {
    int (*open)(const struct hw_module_t* module, const char* id, struct hw_device_t** device);
};

struct hw_module_t {
    uint32_t tag;
    uint16_t module_api_version;
    uint16_t hal_api_version;
    const char* id;
    const char* name;
    const char* author;
    struct hw_module_methods_t* methods;
    void* dso;
#if defined(__LP64__)
    uint64_t reserved[32 - 7];
#else
    uint32_t reserved[32 - 7];
#endif
};

struct hw_device_t {
    uint32_t tag;
    uint32_t version;
    struct hw_module_t* module;
#if defined(__LP64__)
    uint64_t reserved[12];
#else
    uint32_t reserved[12];
#endif
    int (*close)(struct hw_device_t* device);
};

struct camera_info {
    int facing;
    int orientation;
    uint32_t device_version;
    const void* static_camera_characteristics;
};

struct camera_module_t {
    struct hw_module_t common;
    int (*get_number_of_cameras)(void);
    int (*get_camera_info)(int camera_id, struct camera_info* info);
    int (*set_callbacks)(const void* callbacks);
    void* reserved[8];
};

struct camera_memory {
    void* data;
    size_t size;
    void* handle;
    void (*release)(struct camera_memory* mem);
};

typedef void (*camera_notify_callback)(int32_t msg_type, int32_t ext1, int32_t ext2, void* user);
typedef void (*camera_data_callback)(int32_t msg_type, const struct camera_memory* data,
                                     unsigned int index, void* metadata, void* user);
typedef void (*camera_data_timestamp_callback)(int64_t timestamp, int32_t msg_type,
                                               const struct camera_memory* data,
                                               unsigned int index, void* user);
typedef struct camera_memory* (*camera_request_memory)(int fd, size_t buf_size,
                                                       unsigned int num_bufs, void* user);
typedef int (*pfn_property_get)(const char* key, char* value, const char* default_value);

struct camera_device;

struct camera_device_ops {
    int (*set_preview_window)(struct camera_device*, void* window);
    void (*set_callbacks)(struct camera_device*,
                          camera_notify_callback notify_cb,
                          camera_data_callback data_cb,
                          camera_data_timestamp_callback data_cb_timestamp,
                          camera_request_memory get_memory,
                          void* user);
    void (*enable_msg_type)(struct camera_device*, int32_t msg_type);
    void (*disable_msg_type)(struct camera_device*, int32_t msg_type);
    int (*msg_type_enabled)(struct camera_device*, int32_t msg_type);
    int (*start_preview)(struct camera_device*);
    void (*stop_preview)(struct camera_device*);
    int (*preview_enabled)(struct camera_device*);
    int (*store_meta_data_in_buffers)(struct camera_device*, int enable);
    int (*start_recording)(struct camera_device*);
    void (*stop_recording)(struct camera_device*);
    int (*recording_enabled)(struct camera_device*);
    void (*release_recording_frame)(struct camera_device*, const void* opaque);
    int (*auto_focus)(struct camera_device*);
    int (*cancel_auto_focus)(struct camera_device*);
    int (*take_picture)(struct camera_device*);
    int (*cancel_picture)(struct camera_device*);
    int (*set_parameters)(struct camera_device*, const char* parms);
    char* (*get_parameters)(struct camera_device*);
    void (*put_parameters)(struct camera_device*, char* parms);
    int (*send_command)(struct camera_device*, int32_t cmd, int32_t arg1, int32_t arg2);
    void (*release)(struct camera_device*);
    int (*dump)(struct camera_device*, int fd);
};

struct camera_device {
    struct hw_device_t common;
    struct camera_device_ops* ops;
    void* priv;
};

struct banyan_cam_state {
    struct camera_device dev;
    pthread_mutex_t mu;
    void* preview_window;
    camera_notify_callback notify_cb;
    camera_data_callback data_cb;
    camera_data_timestamp_callback ts_cb;
    camera_request_memory get_memory;
    void* user;
    int32_t msg_enabled;
    int preview_running;
    int recording_running;
    int width;
    int height;
    int sock_fd;
    pthread_t preview_tid;
    int preview_thread_alive;
    char params[2048];
};

static const char kDefaultParams[] =
    "preview-size=640x480;"
    "preview-size-values=640x480,320x240;"
    "preview-format=yuv420sp;"
    "preview-format-values=yuv420sp;"
    "preview-frame-rate=30;"
    "preview-frame-rate-values=15,30;"
    "preview-fps-range=15000,30000;"
    "preview-fps-range-values=(15000,30000);"
    "picture-size=640x480;"
    "picture-size-values=640x480,320x240;"
    "picture-format=jpeg;"
    "picture-format-values=jpeg;"
    "jpeg-quality=85;"
    "jpeg-thumbnail-width=160;"
    "jpeg-thumbnail-height=120;"
    "jpeg-thumbnail-quality=75;"
    "jpeg-thumbnail-size-values=0x0,160x120;"
    "focus-mode=fixed;"
    "focus-mode-values=fixed;"
    "flash-mode=off;"
    "flash-mode-values=off;"
    "whitebalance=auto;"
    "whitebalance-values=auto;"
    "scene-mode=auto;"
    "scene-mode-values=auto;"
    "effect=none;"
    "effect-values=none;"
    "antibanding=auto;"
    "antibanding-values=auto;"
    "focal-length=3.5;"
    "horizontal-view-angle=54.8;"
    "vertical-view-angle=42.5;"
    "zoom=0;"
    "max-zoom=0;"
    "zoom-supported=false;"
    "smooth-zoom-supported=false;"
    "video-frame-format=yuv420sp;"
    "preferred-preview-size-for-video=640x480;"
    "video-size=640x480;"
    "video-size-values=640x480,320x240;"
    "recording-hint=false";

/* Minimal valid baseline JPEG fallback if host Camera2 is unavailable. */
static const uint8_t kTinyJpeg[] = {
    0xff,0xd8,0xff,0xe0,0x00,0x10,0x4a,0x46,0x49,0x46,0x00,0x01,0x01,0x00,0x00,0x01,
    0x00,0x01,0x00,0x00,0xff,0xdb,0x00,0x43,0x00,0x03,0x02,0x02,0x03,0x02,0x02,0x03,
    0x03,0x03,0x03,0x04,0x03,0x03,0x04,0x05,0x08,0x05,0x05,0x04,0x04,0x05,0x0a,0x07,
    0x07,0x06,0x08,0x0c,0x0a,0x0c,0x0c,0x0b,0x0a,0x0b,0x0b,0x0d,0x0e,0x12,0x10,0x0d,
    0x0e,0x11,0x0e,0x0b,0x0b,0x10,0x16,0x10,0x11,0x13,0x14,0x15,0x15,0x15,0x0c,0x0f,
    0x17,0x18,0x16,0x14,0x18,0x12,0x14,0x15,0x14,0xff,0xc0,0x00,0x0b,0x08,0x00,0x01,
    0x00,0x01,0x01,0x01,0x11,0x00,0xff,0xc4,0x00,0x14,0x00,0x01,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x09,0xff,0xc4,0x00,0x14,
    0x10,0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0xff,0xda,0x00,0x08,0x01,0x01,0x00,0x00,0x3f,0x00,0xd2,0xcf,0x20,0xff,
    0xd9
};

static int get_cam_sock_name(char* out, size_t cap) {
    if (cap < 32) return -1;
    const char* sid = getenv("BANYAN_SESSION_ID");
    if (sid && sid[0]) {
        const char* pfx = "banyan_cam_";
        size_t plen = strlen(pfx), slen = strlen(sid);
        if (plen + slen + 1 <= cap) {
            memcpy(out, pfx, plen);
            memcpy(out + plen, sid, slen + 1);
            return 0;
        }
    }
    void* cutils = dlopen("libcutils.so", RTLD_LAZY | RTLD_NOLOAD);
    if (!cutils) cutils = dlopen("libcutils.so", RTLD_LAZY);
    if (cutils) {
        pfn_property_get pg = (pfn_property_get)dlsym(cutils, "property_get");
        if (pg && pg("ro.banyan.cam_sock", out, "") > 0 && out[0] != '\0') {
            return 0;
        }
    }
    return -1;
}

static int connect_host_camera(void) {
    char name[108];
    memset(name, 0, sizeof(name));
    if (get_cam_sock_name(name, sizeof(name)) != 0) return -1;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_un au;
    memset(&au, 0, sizeof(au));
    au.sun_family = AF_UNIX;
    au.sun_path[0] = '\0';
    size_t n = strlen(name);
    if (n > sizeof(au.sun_path) - 2) n = sizeof(au.sun_path) - 2;
    memcpy(au.sun_path + 1, name, n);
    socklen_t len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + n);
    if (connect(fd, (struct sockaddr*)&au, len) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int recv_all_bytes(int fd, void* buf, size_t len) {
    uint8_t* p = (uint8_t*)buf;
    while (len > 0) {
        ssize_t r = recv(fd, p, len, 0);
        if (r <= 0) return -1;
        p += r;
        len -= (size_t)r;
    }
    return 0;
}

static int send_cam_cmd(int fd, uint32_t op, uint32_t w, uint32_t h) {
    struct bcam_cmd cmd;
    memcpy(cmd.magic, "BCAM", 4);
    cmd.op = op;
    cmd.width = w;
    cmd.height = h;
    return (send(fd, &cmd, sizeof(cmd), MSG_NOSIGNAL) == (ssize_t)sizeof(cmd)) ? 0 : -1;
}

static struct banyan_cam_state* cam_state(struct camera_device* d) {
    return (struct banyan_cam_state*)d->priv;
}

static void fill_nv21_bars(uint8_t* dst, int w, int h, int phase) {
    static const uint8_t y_bars[8] = {235, 210, 170, 145, 106, 81, 41, 16};
    static const uint8_t u_bars[8] = {128, 16, 166, 54, 202, 90, 240, 128};
    static const uint8_t v_bars[8] = {128, 146, 16, 34, 222, 240, 110, 128};
    const int bar_w = w / 8 > 0 ? w / 8 : 1;
    for (int y = 0; y < h; ++y) {
        uint8_t* row = dst + y * w;
        for (int x = 0; x < w; ++x) row[x] = y_bars[((x + phase) / bar_w) & 7];
    }
    uint8_t* uv = dst + (size_t)w * (size_t)h;
    for (int y = 0; y < h / 2; ++y) {
        uint8_t* row = uv + y * w;
        for (int x = 0; x < w; x += 2) {
            int bi = ((x + phase) / bar_w) & 7;
            row[x] = v_bars[bi];
            row[x + 1] = u_bars[bi];
        }
    }
}

static void* preview_thread(void* arg) {
    struct banyan_cam_state* s = (struct banyan_cam_state*)arg;
    int phase = 0;
    struct timespec ts = {0, 66666666L};
    int fd = connect_host_camera();
    if (fd >= 0) {
        pthread_mutex_lock(&s->mu);
        s->sock_fd = fd;
        uint32_t w = (uint32_t)s->width;
        uint32_t h = (uint32_t)s->height;
        pthread_mutex_unlock(&s->mu);
        if (send_cam_cmd(fd, BCAM_OP_START, w, h) != 0) {
            close(fd);
            fd = -1;
            pthread_mutex_lock(&s->mu);
            s->sock_fd = -1;
            pthread_mutex_unlock(&s->mu);
        }
    }

    if (fd >= 0) {
        /* Host Camera2 streaming mode (real phone back camera). */
        uint8_t* frame_buf = NULL;
        size_t frame_cap = 0;
        for (;;) {
            pthread_mutex_lock(&s->mu);
            int running = s->preview_running;
            camera_notify_callback ncb = s->notify_cb;
            camera_data_callback dcb = s->data_cb;
            camera_request_memory req_mem = s->get_memory;
            int32_t mask = s->msg_enabled;
            void* user = s->user;
            pthread_mutex_unlock(&s->mu);
            if (!running) break;

            struct bfrm_hdr hdr;
            if (recv_all_bytes(fd, &hdr, sizeof(hdr)) != 0 ||
                memcmp(hdr.magic, "BFRM", 4) != 0 ||
                hdr.len == 0 || hdr.len > 8u * 1024u * 1024u) {
                break;
            }
            if (hdr.len > frame_cap) {
                uint8_t* nb = (uint8_t*)realloc(frame_buf, hdr.len);
                if (!nb) break;
                frame_buf = nb;
                frame_cap = hdr.len;
            }
            if (recv_all_bytes(fd, frame_buf, hdr.len) != 0) break;

            if (hdr.kind == BFRM_KIND_NV21 && (mask & CAMERA_MSG_PREVIEW_FRAME) && dcb && req_mem) {
                struct camera_memory* mem = req_mem(-1, hdr.len, 1u, user);
                if (mem && mem->data) {
                    memcpy(mem->data, frame_buf, hdr.len);
                    dcb(CAMERA_MSG_PREVIEW_FRAME, mem, 0u, NULL, user);
                    if (mem->release) mem->release(mem);
                }
            } else if (hdr.kind == BFRM_KIND_JPEG && (mask & CAMERA_MSG_COMPRESSED_IMAGE) && dcb && req_mem) {
                if ((mask & CAMERA_MSG_SHUTTER) && ncb) ncb(CAMERA_MSG_SHUTTER, 0, 0, user);
                struct camera_memory* mem = req_mem(-1, hdr.len, 1u, user);
                if (mem && mem->data) {
                    memcpy(mem->data, frame_buf, hdr.len);
                    dcb(CAMERA_MSG_COMPRESSED_IMAGE, mem, 0u, NULL, user);
                    if (mem->release) mem->release(mem);
                }
            }
        }
        free(frame_buf);
        send_cam_cmd(fd, BCAM_OP_STOP, 0u, 0u);
        pthread_mutex_lock(&s->mu);
        if (s->sock_fd == fd) s->sock_fd = -1;
        pthread_mutex_unlock(&s->mu);
        close(fd);
    }

    /* Fallback NV21 test pattern if host Camera2 wasn't available or disconnected while running. */
    for (;;) {
        camera_data_callback cb = NULL;
        camera_request_memory req_mem = NULL;
        void* user = NULL;
        int want_frame = 0;
        int w = 640, h = 480;
        pthread_mutex_lock(&s->mu);
        if (!s->preview_running) {
            pthread_mutex_unlock(&s->mu);
            break;
        }
        want_frame = (s->msg_enabled & CAMERA_MSG_PREVIEW_FRAME) != 0;
        cb = s->data_cb;
        req_mem = s->get_memory;
        user = s->user;
        w = s->width;
        h = s->height;
        pthread_mutex_unlock(&s->mu);

        if (want_frame && cb && req_mem) {
            size_t sz = (size_t)w * (size_t)h * 3u / 2u;
            struct camera_memory* mem = req_mem(-1, sz, 1u, user);
            if (mem && mem->data) {
                fill_nv21_bars((uint8_t*)mem->data, w, h, phase);
                cb(CAMERA_MSG_PREVIEW_FRAME, mem, 0u, NULL, user);
                if (mem->release) mem->release(mem);
            }
        }
        phase = (phase + 4) & 0x3ff;
        nanosleep(&ts, NULL);
    }
    return NULL;
}

static int cam_set_preview_window(struct camera_device* d, void* window) {
    struct banyan_cam_state* s = cam_state(d);
    pthread_mutex_lock(&s->mu);
    s->preview_window = window;
    pthread_mutex_unlock(&s->mu);
    return 0;
}

static void cam_set_callbacks(struct camera_device* d,
                              camera_notify_callback notify_cb,
                              camera_data_callback data_cb,
                              camera_data_timestamp_callback ts_cb,
                              camera_request_memory get_memory,
                              void* user) {
    struct banyan_cam_state* s = cam_state(d);
    pthread_mutex_lock(&s->mu);
    s->notify_cb = notify_cb;
    s->data_cb = data_cb;
    s->ts_cb = ts_cb;
    s->get_memory = get_memory;
    s->user = user;
    pthread_mutex_unlock(&s->mu);
}

static void cam_enable_msg_type(struct camera_device* d, int32_t msg_type) {
    struct banyan_cam_state* s = cam_state(d);
    pthread_mutex_lock(&s->mu);
    s->msg_enabled |= msg_type;
    pthread_mutex_unlock(&s->mu);
}

static void cam_disable_msg_type(struct camera_device* d, int32_t msg_type) {
    struct banyan_cam_state* s = cam_state(d);
    pthread_mutex_lock(&s->mu);
    s->msg_enabled &= ~msg_type;
    pthread_mutex_unlock(&s->mu);
}

static int cam_msg_type_enabled(struct camera_device* d, int32_t msg_type) {
    struct banyan_cam_state* s = cam_state(d);
    pthread_mutex_lock(&s->mu);
    int r = (s->msg_enabled & msg_type) != 0;
    pthread_mutex_unlock(&s->mu);
    return r;
}

static int cam_start_preview(struct camera_device* d) {
    struct banyan_cam_state* s = cam_state(d);
    pthread_mutex_lock(&s->mu);
    if (!s->preview_running) {
        s->preview_running = 1;
        if (pthread_create(&s->preview_tid, NULL, preview_thread, s) == 0) {
            s->preview_thread_alive = 1;
        } else {
            s->preview_running = 0;
            pthread_mutex_unlock(&s->mu);
            return -ENOMEM;
        }
    }
    pthread_mutex_unlock(&s->mu);
    return 0;
}

static void cam_stop_preview(struct camera_device* d) {
    struct banyan_cam_state* s = cam_state(d);
    pthread_t tid;
    int join_it = 0;
    int fd = -1;
    pthread_mutex_lock(&s->mu);
    s->preview_running = 0;
    fd = s->sock_fd;
    if (s->preview_thread_alive) {
        tid = s->preview_tid;
        s->preview_thread_alive = 0;
        join_it = 1;
    }
    pthread_mutex_unlock(&s->mu);
    if (fd >= 0) shutdown(fd, SHUT_RDWR);
    if (join_it) pthread_join(tid, NULL);
}

static int cam_preview_enabled(struct camera_device* d) {
    struct banyan_cam_state* s = cam_state(d);
    pthread_mutex_lock(&s->mu);
    int r = s->preview_running;
    pthread_mutex_unlock(&s->mu);
    return r;
}

static int cam_store_meta_data_in_buffers(struct camera_device* d, int enable) {
    (void)d; (void)enable;
    return -ENOSYS;
}

static int cam_start_recording(struct camera_device* d) {
    struct banyan_cam_state* s = cam_state(d);
    pthread_mutex_lock(&s->mu);
    s->recording_running = 1;
    pthread_mutex_unlock(&s->mu);
    return 0;
}

static void cam_stop_recording(struct camera_device* d) {
    struct banyan_cam_state* s = cam_state(d);
    pthread_mutex_lock(&s->mu);
    s->recording_running = 0;
    pthread_mutex_unlock(&s->mu);
}

static int cam_recording_enabled(struct camera_device* d) {
    struct banyan_cam_state* s = cam_state(d);
    pthread_mutex_lock(&s->mu);
    int r = s->recording_running;
    pthread_mutex_unlock(&s->mu);
    return r;
}

static void cam_release_recording_frame(struct camera_device* d, const void* opaque) {
    (void)d; (void)opaque;
}

static int cam_auto_focus(struct camera_device* d) {
    struct banyan_cam_state* s = cam_state(d);
    pthread_mutex_lock(&s->mu);
    camera_notify_callback ncb = s->notify_cb;
    int enabled = (s->msg_enabled & CAMERA_MSG_FOCUS) != 0;
    void* user = s->user;
    pthread_mutex_unlock(&s->mu);
    if (enabled && ncb) ncb(CAMERA_MSG_FOCUS, 1, 0, user);
    return 0;
}

static int cam_cancel_auto_focus(struct camera_device* d) {
    (void)d;
    return 0;
}

static int cam_take_picture(struct camera_device* d) {
    struct banyan_cam_state* s = cam_state(d);
    pthread_mutex_lock(&s->mu);
    int fd = s->sock_fd;
    camera_notify_callback ncb = s->notify_cb;
    camera_data_callback dcb = s->data_cb;
    camera_request_memory req_mem = s->get_memory;
    int32_t mask = s->msg_enabled;
    void* user = s->user;
    pthread_mutex_unlock(&s->mu);

    if (fd >= 0 && send_cam_cmd(fd, BCAM_OP_CAPTURE, 0u, 0u) == 0) {
        return 0; /* Real JPEG arrives asynchronously on preview_thread() from host Camera2. */
    }
    if ((mask & CAMERA_MSG_SHUTTER) && ncb) ncb(CAMERA_MSG_SHUTTER, 0, 0, user);
    if ((mask & CAMERA_MSG_COMPRESSED_IMAGE) && dcb && req_mem) {
        struct camera_memory* mem = req_mem(-1, sizeof(kTinyJpeg), 1u, user);
        if (mem && mem->data) {
            memcpy(mem->data, kTinyJpeg, sizeof(kTinyJpeg));
            dcb(CAMERA_MSG_COMPRESSED_IMAGE, mem, 0u, NULL, user);
            if (mem->release) mem->release(mem);
        }
    }
    return 0;
}

static int cam_cancel_picture(struct camera_device* d) {
    (void)d;
    return 0;
}

static int cam_set_parameters(struct camera_device* d, const char* parms) {
    struct banyan_cam_state* s = cam_state(d);
    if (!parms) return -EINVAL;
    pthread_mutex_lock(&s->mu);
    snprintf(s->params, sizeof(s->params), "%s", parms);
    pthread_mutex_unlock(&s->mu);
    return 0;
}

static char* cam_get_parameters(struct camera_device* d) {
    struct banyan_cam_state* s = cam_state(d);
    pthread_mutex_lock(&s->mu);
    char* copy = strdup(s->params);
    pthread_mutex_unlock(&s->mu);
    return copy;
}

static void cam_put_parameters(struct camera_device* d, char* parms) {
    (void)d;
    free(parms);
}

static int cam_send_command(struct camera_device* d, int32_t cmd, int32_t arg1, int32_t arg2) {
    (void)d; (void)cmd; (void)arg1; (void)arg2;
    return 0;
}

static void cam_release(struct camera_device* d) {
    cam_stop_preview(d);
    cam_stop_recording(d);
}

static int cam_dump(struct camera_device* d, int fd) {
    (void)d; (void)fd;
    return 0;
}

static int cam_close(struct hw_device_t* dev) {
    if (!dev) return 0;
    struct camera_device* cd = (struct camera_device*)dev;
    struct banyan_cam_state* s = cam_state(cd);
    cam_stop_preview(cd);
    pthread_mutex_destroy(&s->mu);
    free(s);
    return 0;
}

static struct camera_device_ops g_cam_ops = {
    .set_preview_window = cam_set_preview_window,
    .set_callbacks = cam_set_callbacks,
    .enable_msg_type = cam_enable_msg_type,
    .disable_msg_type = cam_disable_msg_type,
    .msg_type_enabled = cam_msg_type_enabled,
    .start_preview = cam_start_preview,
    .stop_preview = cam_stop_preview,
    .preview_enabled = cam_preview_enabled,
    .store_meta_data_in_buffers = cam_store_meta_data_in_buffers,
    .start_recording = cam_start_recording,
    .stop_recording = cam_stop_recording,
    .recording_enabled = cam_recording_enabled,
    .release_recording_frame = cam_release_recording_frame,
    .auto_focus = cam_auto_focus,
    .cancel_auto_focus = cam_cancel_auto_focus,
    .take_picture = cam_take_picture,
    .cancel_picture = cam_cancel_picture,
    .set_parameters = cam_set_parameters,
    .get_parameters = cam_get_parameters,
    .put_parameters = cam_put_parameters,
    .send_command = cam_send_command,
    .release = cam_release,
    .dump = cam_dump,
};

static int cam_device_open(const struct hw_module_t* module, const char* id, struct hw_device_t** device) {
    if (!device || !id || strcmp(id, "0") != 0) return -EINVAL;
    struct banyan_cam_state* s = (struct banyan_cam_state*)calloc(1, sizeof(*s));
    if (!s) return -ENOMEM;
    pthread_mutex_init(&s->mu, NULL);
    s->sock_fd = -1;
    s->width = 640;
    s->height = 480;
    snprintf(s->params, sizeof(s->params), "%s", kDefaultParams);
    s->dev.common.tag = HARDWARE_DEVICE_TAG;
    s->dev.common.version = CAMERA_DEVICE_API_VERSION_1_0;
    s->dev.common.module = (struct hw_module_t*)module;
    s->dev.common.close = cam_close;
    s->dev.ops = &g_cam_ops;
    s->dev.priv = s;
    *device = &s->dev.common;
    return 0;
}

static int cam_get_number_of_cameras(void) {
    return 1;
}

static int cam_get_camera_info(int camera_id, struct camera_info* info) {
    if (camera_id != 0 || !info) return -EINVAL;
    info->facing = CAMERA_FACING_BACK;
    info->orientation = 90;
    info->device_version = CAMERA_DEVICE_API_VERSION_1_0;
    info->static_camera_characteristics = NULL;
    return 0;
}

static int cam_set_module_callbacks(const void* callbacks) {
    (void)callbacks;
    return 0;
}

static struct hw_module_methods_t g_cam_module_methods = {
    .open = cam_device_open,
};

struct camera_module_t __attribute__((visibility("default"))) HMI = {
    .common = {
        .tag = HARDWARE_MODULE_TAG,
        .module_api_version = CAMERA_MODULE_API_VERSION_1_0,
        .hal_api_version = CAMERA_HAL_API_VERSION_NORMAL_CONNECT,
        .id = "camera",
        .name = "BanyanOS Camera2 Bridge HAL",
        .author = "BanyanOS",
        .methods = &g_cam_module_methods,
        .dso = NULL,
        .reserved = {0},
    },
    .get_number_of_cameras = cam_get_number_of_cameras,
    .get_camera_info = cam_get_camera_info,
    .set_callbacks = cam_set_module_callbacks,
    .reserved = {0},
};
