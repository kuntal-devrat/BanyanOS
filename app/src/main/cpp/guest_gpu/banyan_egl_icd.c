#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <android/log.h>

#include "banyan_gpu_icd.h"

#define LOG_TAG "BanyanEGL"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

/* Minimal EGL 1.4 types & constants (zero dependency on host NDK C++ headers) */
typedef int32_t EGLint;
typedef unsigned int EGLBoolean;
typedef unsigned int EGLenum;
typedef void* EGLDisplay;
typedef void* EGLConfig;
typedef void* EGLSurface;
typedef void* EGLContext;
typedef void* EGLClientBuffer;
typedef void* EGLImageKHR;
typedef void* EGLSyncKHR;
typedef int64_t EGLTimeKHR;
typedef void (*__eglMustCastToProperFunctionPointerType)(void);

#define EGL_FALSE 0
#define EGL_TRUE  1
#define EGL_DEFAULT_DISPLAY ((void*)0)
#define EGL_NO_DISPLAY ((EGLDisplay)0)
#define EGL_NO_SURFACE ((EGLSurface)0)
#define EGL_NO_CONTEXT ((EGLContext)0)
#define EGL_NO_IMAGE_KHR ((EGLImageKHR)0)
#define EGL_NO_SYNC_KHR  ((EGLSyncKHR)0)
#define EGL_DONT_CARE (-1)

#define EGL_SUCCESS             0x3000
#define EGL_NOT_INITIALIZED     0x3001
#define EGL_BAD_ATTRIBUTE       0x3004
#define EGL_BAD_CONFIG          0x3005
#define EGL_BAD_CONTEXT         0x3006
#define EGL_BAD_DISPLAY         0x3008
#define EGL_BAD_PARAMETER       0x300C
#define EGL_BAD_SURFACE         0x300D

#define EGL_BUFFER_SIZE         0x3020
#define EGL_ALPHA_SIZE          0x3021
#define EGL_BLUE_SIZE           0x3022
#define EGL_GREEN_SIZE          0x3023
#define EGL_RED_SIZE            0x3024
#define EGL_DEPTH_SIZE          0x3025
#define EGL_STENCIL_SIZE        0x3026
#define EGL_CONFIG_CAVEAT       0x3027
#define EGL_CONFIG_ID           0x3028
#define EGL_LEVEL               0x3029
#define EGL_MAX_PBUFFER_HEIGHT  0x302A
#define EGL_MAX_PBUFFER_PIXELS  0x302B
#define EGL_MAX_PBUFFER_WIDTH   0x302C
#define EGL_NATIVE_RENDERABLE   0x302D
#define EGL_NATIVE_VISUAL_ID    0x302E
#define EGL_NATIVE_VISUAL_TYPE  0x302F
#define EGL_SAMPLES             0x3031
#define EGL_SAMPLE_BUFFERS      0x3032
#define EGL_SURFACE_TYPE        0x3033
#define EGL_TRANSPARENT_TYPE    0x3034
#define EGL_NONE                0x3038
#define EGL_BIND_TO_TEXTURE_RGB 0x3039
#define EGL_BIND_TO_TEXTURE_RGBA 0x303A
#define EGL_MIN_SWAP_INTERVAL   0x303B
#define EGL_MAX_SWAP_INTERVAL   0x303C
#define EGL_RENDERABLE_TYPE     0x3040
#define EGL_CONFORMANT          0x3042
#define EGL_VENDOR              0x3053
#define EGL_VERSION             0x3054
#define EGL_EXTENSIONS          0x3055
#define EGL_CLIENT_APIS         0x308D
#define EGL_HEIGHT              0x3056
#define EGL_WIDTH               0x3057
#define EGL_RENDER_BUFFER       0x3086
#define EGL_BACK_BUFFER         0x3084
#define EGL_DRAW                0x3059
#define EGL_READ                0x305A
#define EGL_SWAP_BEHAVIOR       0x3093
#define EGL_BUFFER_DESTROYED    0x3095
#define EGL_CONTEXT_CLIENT_VERSION 0x3098
#define EGL_CONTEXT_CLIENT_TYPE 0x3097
#define EGL_CONFIG_ID_ATTR      0x3028
#define EGL_OPENGL_ES_API       0x30A0
#define EGL_OPENGL_ES_BIT       0x0001
#define EGL_OPENGL_ES2_BIT      0x0004
#define EGL_PBUFFER_BIT         0x0001
#define EGL_PIXMAP_BIT          0x0002
#define EGL_WINDOW_BIT          0x0004
#define EGL_NONE_CAVEAT         0x3038
#define EGL_SYNC_STATUS_KHR     0x30F1
#define EGL_SIGNALED_KHR        0x30F2
#define EGL_CONDITION_SATISFIED_KHR 0x30F6
#define EGL_FRAMEBUFFER_TARGET_ANDROID 0x3147
#define EGL_RECORDABLE_ANDROID  0x3142

static pthread_mutex_t g_sock_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_sock_fd = -1;
static uint32_t g_seq = 1;
static int g_initialized = 0;
static EGLint g_last_error = EGL_SUCCESS;
static EGLenum g_bound_api = EGL_OPENGL_ES_API;

static __thread struct {
    EGLSurface draw;
    EGLSurface read;
    EGLContext ctx;
} g_cur = {EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT};

static int g_def_w = 720;
static int g_def_h = 1280;
static int g_is_sf = -1;

static int is_surfaceflinger(void) {
    if (g_is_sf >= 0) return g_is_sf;
    const char* env_sf = getenv("BANYAN_IS_SF");
    if (env_sf && env_sf[0]) {
        g_is_sf = (env_sf[0] == '1') ? 1 : 0;
        LOGI("Process BANYAN_IS_SF=%d", g_is_sf);
        return g_is_sf;
    }
    g_is_sf = 0;
    return 0;
}

typedef int (*pfn_anw_query)(const void* win, int what, int* value);
typedef int (*pfn_anw_dequeue)(void* win, struct banyan_native_window_buffer** buf, int* fence_fd);
typedef int (*pfn_anw_queue)(void* win, struct banyan_native_window_buffer* buf, int fence_fd);

static inline int anw_is_valid(const void* win) {
    if (!win) return 0;
    uint32_t magic = 0;
    memcpy(&magic, win, 4);
    /* ANDROID_NATIVE_WINDOW_MAGIC = '_wnd' = 0x5f776e64 */
    return magic == 0x5f776e64u;
}
#if defined(__LP64__)
#define BANYAN_ANW_OFF_QUERY   0x90
#define BANYAN_ANW_OFF_DEQUEUE 0xa8
#define BANYAN_ANW_OFF_QUEUE   0xb0
#else
#define BANYAN_ANW_OFF_QUERY   0x54
#define BANYAN_ANW_OFF_DEQUEUE 0x60
#define BANYAN_ANW_OFF_QUEUE   0x64
#endif
static inline pfn_anw_query anw_query_fn(const void* win) {
    pfn_anw_query fn = NULL;
    memcpy(&fn, (const uint8_t*)win + BANYAN_ANW_OFF_QUERY, sizeof(fn));
    return fn;
}
static inline pfn_anw_dequeue anw_dequeue_fn(void* win) {
    pfn_anw_dequeue fn = NULL;
    memcpy(&fn, (const uint8_t*)win + BANYAN_ANW_OFF_DEQUEUE, sizeof(fn));
    return fn;
}
static inline pfn_anw_queue anw_queue_fn(void* win) {
    pfn_anw_queue fn = NULL;
    memcpy(&fn, (const uint8_t*)win + BANYAN_ANW_OFF_QUEUE, sizeof(fn));
    return fn;
}

typedef struct {
    uint32_t host_id;
    int32_t w;
    int32_t h;
    int32_t is_window;
    int32_t is_primary;
    int32_t last_shm_fd;
    uint32_t last_shm_id;
    int32_t last_shm_size;
    void* win;
    uint8_t* read_buf;
    size_t read_cap;
} BanyanSurfObj;

typedef struct {
    uint32_t host_id;
    int32_t version;
} BanyanCtxObj;

static int get_default_dim(const char* env_name, int fallback) {
    const char* s = getenv(env_name);
    if (!s || !s[0]) return fallback;
    int v = atoi(s);
    return (v >= 64 && v <= 4096) ? v : fallback;
}

static int send_all(int fd, const void* buf, size_t len) {
    const uint8_t* p = (const uint8_t*)buf;
    while (len > 0) {
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return -1;
        }
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

static int recv_all(int fd, void* buf, size_t len) {
    uint8_t* p = (uint8_t*)buf;
    while (len > 0) {
        ssize_t n = recv(fd, p, len, 0);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return -1;
        }
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

static int ensure_conn_locked(void) {
    if (g_sock_fd >= 0) return g_sock_fd;
    const char* sid = getenv("BANYAN_SESSION_ID");
    char name[108];
    if (sid && sid[0]) {
        /* match HostGpuServer abstract socket name */
        size_t pfx = strlen("banyan_gpu_");
        size_t slen = strlen(sid);
        if (pfx + slen >= sizeof(name) - 1) slen = sizeof(name) - 2 - pfx;
        memcpy(name, "banyan_gpu_", pfx);
        memcpy(name + pfx, sid, slen);
        name[pfx + slen] = '\0';
    } else {
        strcpy(name, "banyan_gpu");
    }

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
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
        LOGE("connect(@%s) failed errno=%d", name, errno);
        close(fd);
        return -1;
    }
    g_sock_fd = fd;
    LOGI("Connected to HostGpuServer @%s (fd=%d)", name, fd);
    return fd;
}

/* 64 KiB command batching buffer: collapses ~50-100 void GL send() syscalls per frame into 1. */
#define BGPU_TX_BUF_CAP (64u * 1024u)
static uint8_t g_tx_buf[BGPU_TX_BUF_CAP];
static size_t g_tx_len = 0;
static uint32_t g_next_shm_id = 1;

static int flush_tx_locked(void) {
    if (g_tx_len == 0) return 0;
    int fd = ensure_conn_locked();
    if (fd < 0) {
        g_tx_len = 0;
        return -1;
    }
    int rc = send_all(fd, g_tx_buf, g_tx_len);
    g_tx_len = 0;
    if (rc != 0) {
        close(fd);
        g_sock_fd = -1;
    }
    return rc;
}

static int send_fd_with_header_locked(int sock, const void* hdr, size_t hdr_len, int share_fd) {
    struct iovec iov;
    iov.iov_base = (void*)hdr;
    iov.iov_len = hdr_len;
    union {
        struct cmsghdr align;
        char buf[CMSG_SPACE(sizeof(int))];
    } u;
    memset(&u, 0, sizeof(u));
    struct msghdr mh;
    memset(&mh, 0, sizeof(mh));
    mh.msg_iov = &iov;
    mh.msg_iovlen = 1;
    mh.msg_control = u.buf;
    mh.msg_controllen = sizeof(u.buf);
    struct cmsghdr* cmsg = CMSG_FIRSTHDR(&mh);
    cmsg->cmsg_level = SOL_SOCKET;
    cmsg->cmsg_type = SCM_RIGHTS;
    cmsg->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(cmsg), &share_fd, sizeof(int));
    ssize_t n;
    do {
        n = sendmsg(sock, &mh, MSG_NOSIGNAL);
    } while (n < 0 && errno == EINTR);
    return (n == (ssize_t)hdr_len) ? 0 : -1;
}

void banyan_gpu_flush(void) {
    pthread_mutex_lock(&g_sock_mu);
    flush_tx_locked();
    pthread_mutex_unlock(&g_sock_mu);
}

int banyan_gpu_register_shm(int share_fd, uint32_t size, uint32_t* out_shm_id) {
    if (share_fd < 0 || size == 0 || !out_shm_id) return -1;
    pthread_mutex_lock(&g_sock_mu);
    if (flush_tx_locked() != 0) {
        pthread_mutex_unlock(&g_sock_mu);
        return -1;
    }
    int fd = ensure_conn_locked();
    if (fd < 0) {
        pthread_mutex_unlock(&g_sock_mu);
        return -1;
    }
    uint32_t shm_id = g_next_shm_id++;
    if (shm_id == 0) shm_id = g_next_shm_id++;
    struct BanyanGpuCmdHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = BANYAN_GPU_PROTO_MAGIC;
    hdr.op = BGPU_OP_SHM_REGISTER;
    hdr.seq = g_seq++;
    hdr.payload_len = 0;
    hdr.args[0] = shm_id;
    hdr.args[1] = size;
    struct BanyanGpuReplyHeader rep;
    memset(&rep, 0, sizeof(rep));
    int io_fail = (send_fd_with_header_locked(fd, &hdr, sizeof(hdr), share_fd) != 0 ||
                   recv_all(fd, &rep, sizeof(rep)) != 0);
    if (io_fail || rep.status != 0) {
        if (io_fail) {
            close(fd);
            g_sock_fd = -1;
        }
        pthread_mutex_unlock(&g_sock_mu);
        return -1;
    }
    *out_shm_id = shm_id;
    pthread_mutex_unlock(&g_sock_mu);
    return 0;
}

int banyan_gpu_send_async(uint32_t op, const uint32_t args[6],
                          const void* payload, uint32_t payload_len);

int banyan_gpu_unregister_shm(uint32_t shm_id) {
    uint32_t args[6] = {shm_id, 0, 0, 0, 0, 0};
    return banyan_gpu_send_async(BGPU_OP_SHM_UNREGISTER, args, NULL, 0);
}

int banyan_gpu_send_async(uint32_t op, const uint32_t args[6],
                          const void* payload, uint32_t payload_len) {
    pthread_mutex_lock(&g_sock_mu);
    int fd = ensure_conn_locked();
    if (fd < 0) {
        pthread_mutex_unlock(&g_sock_mu);
        return -1;
    }
    struct BanyanGpuCmdHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = BANYAN_GPU_PROTO_MAGIC;
    hdr.op = op | BANYAN_GPU_FLAG_NO_REPLY;
    hdr.seq = g_seq++;
    hdr.payload_len = payload_len;
    if (args) memcpy(hdr.args, args, sizeof(hdr.args));
    size_t total = sizeof(hdr) + (size_t)payload_len;
    if (total <= BGPU_TX_BUF_CAP) {
        if (g_tx_len + total > BGPU_TX_BUF_CAP && flush_tx_locked() != 0) {
            pthread_mutex_unlock(&g_sock_mu);
            return -1;
        }
        memcpy(g_tx_buf + g_tx_len, &hdr, sizeof(hdr));
        g_tx_len += sizeof(hdr);
        if (payload_len > 0 && payload) {
            memcpy(g_tx_buf + g_tx_len, payload, payload_len);
            g_tx_len += payload_len;
        }
        pthread_mutex_unlock(&g_sock_mu);
        return 0;
    }
    int rc = flush_tx_locked();
    if (rc == 0) {
        fd = ensure_conn_locked();
        if (fd < 0 || send_all(fd, &hdr, sizeof(hdr)) != 0 ||
            (payload_len > 0 && payload && send_all(fd, payload, payload_len) != 0)) {
            if (fd >= 0) close(fd);
            g_sock_fd = -1;
            rc = -1;
        }
    }
    pthread_mutex_unlock(&g_sock_mu);
    return rc;
}

int banyan_gpu_send_async_iov(uint32_t op, const uint32_t args[6],
                              const void* hdr_part, uint32_t hdr_len,
                              const void* body_part, uint32_t body_len) {
    pthread_mutex_lock(&g_sock_mu);
    int fd = ensure_conn_locked();
    if (fd < 0) {
        pthread_mutex_unlock(&g_sock_mu);
        return -1;
    }
    struct BanyanGpuCmdHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = BANYAN_GPU_PROTO_MAGIC;
    hdr.op = op | BANYAN_GPU_FLAG_NO_REPLY;
    hdr.seq = g_seq++;
    hdr.payload_len = hdr_len + body_len;
    if (args) memcpy(hdr.args, args, sizeof(hdr.args));
    size_t total = sizeof(hdr) + (size_t)hdr_len + (size_t)body_len;
    if (total <= BGPU_TX_BUF_CAP) {
        if (g_tx_len + total > BGPU_TX_BUF_CAP && flush_tx_locked() != 0) {
            pthread_mutex_unlock(&g_sock_mu);
            return -1;
        }
        memcpy(g_tx_buf + g_tx_len, &hdr, sizeof(hdr));
        g_tx_len += sizeof(hdr);
        if (hdr_len > 0 && hdr_part) {
            memcpy(g_tx_buf + g_tx_len, hdr_part, hdr_len);
            g_tx_len += hdr_len;
        }
        if (body_len > 0 && body_part) {
            memcpy(g_tx_buf + g_tx_len, body_part, body_len);
            g_tx_len += body_len;
        }
        pthread_mutex_unlock(&g_sock_mu);
        return 0;
    }
    int rc = flush_tx_locked();
    if (rc == 0) {
        fd = ensure_conn_locked();
        if (fd < 0 || send_all(fd, &hdr, sizeof(hdr)) != 0 ||
            (hdr_len > 0 && hdr_part && send_all(fd, hdr_part, hdr_len) != 0) ||
            (body_len > 0 && body_part && send_all(fd, body_part, body_len) != 0)) {
            if (fd >= 0) close(fd);
            g_sock_fd = -1;
            rc = -1;
        }
    }
    pthread_mutex_unlock(&g_sock_mu);
    return rc;
}

int banyan_gpu_send_sync(uint32_t op, const uint32_t args[6],
                         const void* payload, uint32_t payload_len,
                         struct BanyanGpuReplyHeader* out_rep,
                         void* out_buf, uint32_t out_cap) {
    pthread_mutex_lock(&g_sock_mu);
    if (flush_tx_locked() != 0) {
        pthread_mutex_unlock(&g_sock_mu);
        return -1;
    }
    int fd = ensure_conn_locked();
    if (fd < 0) {
        pthread_mutex_unlock(&g_sock_mu);
        return -1;
    }
    struct BanyanGpuCmdHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = BANYAN_GPU_PROTO_MAGIC;
    hdr.op = op;
    hdr.seq = g_seq++;
    hdr.payload_len = payload_len;
    if (args) memcpy(hdr.args, args, sizeof(hdr.args));
    struct BanyanGpuReplyHeader rep;
    memset(&rep, 0, sizeof(rep));
    if (send_all(fd, &hdr, sizeof(hdr)) != 0 ||
        (payload_len > 0 && payload && send_all(fd, payload, payload_len) != 0) ||
        recv_all(fd, &rep, sizeof(rep)) != 0) {
        close(fd);
        g_sock_fd = -1;
        pthread_mutex_unlock(&g_sock_mu);
        return -1;
    }
    if (rep.payload_len > 0) {
        uint32_t to_read = (out_buf && rep.payload_len <= out_cap) ? rep.payload_len : 0;
        if (to_read > 0 && recv_all(fd, out_buf, to_read) != 0) {
            close(fd);
            g_sock_fd = -1;
            pthread_mutex_unlock(&g_sock_mu);
            return -1;
        }
        uint32_t drain = rep.payload_len - to_read;
        uint8_t sink[256];
        while (drain > 0) {
            uint32_t chunk = drain > sizeof(sink) ? (uint32_t)sizeof(sink) : drain;
            if (recv_all(fd, sink, chunk) != 0) {
                close(fd);
                g_sock_fd = -1;
                pthread_mutex_unlock(&g_sock_mu);
                return -1;
            }
            drain -= chunk;
        }
    }
    pthread_mutex_unlock(&g_sock_mu);
    if (out_rep) *out_rep = rep;
    return rep.status;
}

/* Exposed helper for eglGetProcAddress to forward GLES2 extension symbols cleanly */
static void* lookup_gles2_ext(const char* name) {
    static void* g_gles2_handle = NULL;
    if (!g_gles2_handle) {
#if defined(__LP64__)
        const char* kGles2Path = "/system/lib64/egl/libGLESv2_banyan.so";
#else
        const char* kGles2Path = "/system/lib/egl/libGLESv2_banyan.so";
#endif
        g_gles2_handle = dlopen(kGles2Path, RTLD_NOLOAD | RTLD_LAZY);
        if (!g_gles2_handle) {
            g_gles2_handle = dlopen(kGles2Path, RTLD_LAZY);
        }
    }
    return g_gles2_handle ? dlsym(g_gles2_handle, name) : NULL;
}

/* ---- Standard EGL 1.4 entry points ---- */

EGLint eglGetError(void) {
    EGLint e = g_last_error;
    g_last_error = EGL_SUCCESS;
    return e;
}

EGLDisplay eglGetDisplay(void* display_id) {
    (void)display_id;
    return (EGLDisplay)(uintptr_t)1;
}

EGLBoolean eglInitialize(EGLDisplay dpy, EGLint* major, EGLint* minor) {
    if (!dpy) { g_last_error = EGL_BAD_DISPLAY; return EGL_FALSE; }
    g_def_w = get_default_dim("BANYAN_WIDTH", 720);
    g_def_h = get_default_dim("BANYAN_HEIGHT", 1280);
    struct BanyanGpuReplyHeader rep;
    if (banyan_gpu_send_sync(BGPU_OP_EGL_INITIALIZE, NULL, NULL, 0, &rep, NULL, 0) != 0) {
        LOGE("BGPU_OP_EGL_INITIALIZE failed");
        g_last_error = EGL_NOT_INITIALIZED;
        return EGL_FALSE;
    }
    g_initialized = 1;
    if (major) *major = (EGLint)(rep.result >> 16);
    if (minor) *minor = (EGLint)(rep.result & 0xFFFFu);
    LOGI("eglInitialize OK (%d.%d) target=%dx%d",
         (int)(rep.result >> 16), (int)(rep.result & 0xFFFFu), g_def_w, g_def_h);
    g_last_error = EGL_SUCCESS;
    return EGL_TRUE;
}

EGLBoolean eglTerminate(EGLDisplay dpy) {
    if (!dpy) { g_last_error = EGL_BAD_DISPLAY; return EGL_FALSE; }
    if (g_initialized) {
        banyan_gpu_send_async(BGPU_OP_EGL_TERMINATE, NULL, NULL, 0);
        g_initialized = 0;
    }
    g_cur.draw = EGL_NO_SURFACE;
    g_cur.read = EGL_NO_SURFACE;
    g_cur.ctx = EGL_NO_CONTEXT;
    return EGL_TRUE;
}

const char* eglQueryString(EGLDisplay dpy, EGLint name) {
    (void)dpy;
    switch (name) {
        case EGL_VENDOR:      return "BanyanOS (Host Mali-G615 Passthrough)";
        case EGL_VERSION:     return "1.4 Banyan-GLES2";
        case EGL_CLIENT_APIS: return "OpenGL_ES";
        case EGL_EXTENSIONS:
            return "EGL_KHR_image_base EGL_KHR_fence_sync EGL_ANDROID_native_fence_sync "
                   "EGL_ANDROID_image_native_buffer EGL_KHR_get_all_proc_addresses "
                   "EGL_ANDROID_recordable";
        default:
            g_last_error = EGL_BAD_PARAMETER;
            return NULL;
    }
}

EGLBoolean eglGetConfigs(EGLDisplay dpy, EGLConfig* configs, EGLint config_size, EGLint* num_config) {
    if (!dpy || !num_config) { g_last_error = EGL_BAD_PARAMETER; return EGL_FALSE; }
    if (configs && config_size > 0) {
        configs[0] = (EGLConfig)(uintptr_t)1;
    }
    *num_config = 1;
    return EGL_TRUE;
}

EGLBoolean eglChooseConfig(EGLDisplay dpy, const EGLint* attrib_list,
                           EGLConfig* configs, EGLint config_size, EGLint* num_config) {
    (void)attrib_list;
    if (!dpy || !num_config) { g_last_error = EGL_BAD_PARAMETER; return EGL_FALSE; }
    if (configs && config_size > 0) {
        configs[0] = (EGLConfig)(uintptr_t)1;
    }
    *num_config = 1;
    return EGL_TRUE;
}

EGLBoolean eglGetConfigAttrib(EGLDisplay dpy, EGLConfig config, EGLint attribute, EGLint* value) {
    if (!dpy || !config || !value) { g_last_error = EGL_BAD_PARAMETER; return EGL_FALSE; }
    switch (attribute) {
        case EGL_CONFIG_ID:          *value = 1; break;
        case EGL_BUFFER_SIZE:        *value = 32; break;
        case EGL_RED_SIZE:           *value = 8; break;
        case EGL_GREEN_SIZE:         *value = 8; break;
        case EGL_BLUE_SIZE:          *value = 8; break;
        case EGL_ALPHA_SIZE:         *value = 8; break;
        case EGL_DEPTH_SIZE:         *value = 24; break;
        case EGL_STENCIL_SIZE:       *value = 8; break;
        case EGL_CONFIG_CAVEAT:      *value = EGL_NONE_CAVEAT; break;
        case EGL_LEVEL:              *value = 0; break;
        case EGL_MAX_PBUFFER_WIDTH:  *value = 4096; break;
        case EGL_MAX_PBUFFER_HEIGHT: *value = 4096; break;
        case EGL_MAX_PBUFFER_PIXELS: *value = 4096 * 4096; break;
        case EGL_NATIVE_RENDERABLE:  *value = EGL_TRUE; break;
        case EGL_NATIVE_VISUAL_ID:   *value = BANYAN_HAL_PIXEL_FORMAT_RGBA_8888; break;
        case EGL_NATIVE_VISUAL_TYPE: *value = 0; break;
        case EGL_SAMPLES:            *value = 0; break;
        case EGL_SAMPLE_BUFFERS:     *value = 0; break;
        case EGL_SURFACE_TYPE:       *value = EGL_WINDOW_BIT | EGL_PBUFFER_BIT | EGL_PIXMAP_BIT; break;
        case EGL_TRANSPARENT_TYPE:   *value = EGL_NONE; break;
        case EGL_BIND_TO_TEXTURE_RGB:  *value = EGL_TRUE; break;
        case EGL_BIND_TO_TEXTURE_RGBA: *value = EGL_TRUE; break;
        case EGL_MIN_SWAP_INTERVAL:  *value = 0; break;
        case EGL_MAX_SWAP_INTERVAL:  *value = 1; break;
        case EGL_RENDERABLE_TYPE:    *value = EGL_OPENGL_ES_BIT | EGL_OPENGL_ES2_BIT; break;
        case EGL_CONFORMANT:         *value = EGL_OPENGL_ES2_BIT; break;
        case EGL_FRAMEBUFFER_TARGET_ANDROID: *value = EGL_TRUE; break;
        case EGL_RECORDABLE_ANDROID: *value = EGL_TRUE; break;
        default:                     *value = 0; break;
    }
    return EGL_TRUE;
}

EGLSurface eglCreateWindowSurface(EGLDisplay dpy, EGLConfig config, void* win, const EGLint* attrib_list) {
    (void)config; (void)attrib_list;
    if (!dpy) { g_last_error = EGL_BAD_DISPLAY; return EGL_NO_SURFACE; }
    int is_prim = is_surfaceflinger();
    int w = g_def_w;
    int h = g_def_h;
    if (!is_prim && anw_is_valid(win)) {
        pfn_anw_query qfn = anw_query_fn(win);
        int qw = 0, qh = 0;
        if (qfn) {
            if (qfn(win, 0 /* NATIVE_WINDOW_WIDTH */, &qw) == 0 && qw > 0 && qw <= 4096) w = qw;
            if (qfn(win, 1 /* NATIVE_WINDOW_HEIGHT */, &qh) == 0 && qh > 0 && qh <= 4096) h = qh;
        }
    }
    uint32_t args[6] = {(uint32_t)w, (uint32_t)h, (uint32_t)is_prim, 0, 0, 0};
    struct BanyanGpuReplyHeader rep;
    if (banyan_gpu_send_sync(BGPU_OP_EGL_CREATE_WINDOW_SURFACE, args, NULL, 0, &rep, NULL, 0) != 0 || rep.result == 0) {
        g_last_error = EGL_BAD_SURFACE;
        return EGL_NO_SURFACE;
    }
    BanyanSurfObj* s = (BanyanSurfObj*)calloc(1, sizeof(BanyanSurfObj));
    if (!s) return EGL_NO_SURFACE;
    s->host_id = rep.result;
    s->w = w;
    s->h = h;
    s->is_window = 1;
    s->is_primary = is_prim;
    s->win = win;
    LOGI("eglCreateWindowSurface id=%u (%dx%d primary=%d)", s->host_id, s->w, s->h, s->is_primary);
    return (EGLSurface)s;
}

EGLSurface eglCreatePbufferSurface(EGLDisplay dpy, EGLConfig config, const EGLint* attrib_list) {
    (void)config;
    if (!dpy) { g_last_error = EGL_BAD_DISPLAY; return EGL_NO_SURFACE; }
    int w = 16, h = 16;
    if (attrib_list) {
        for (int i = 0; attrib_list[i] != EGL_NONE; i += 2) {
            if (attrib_list[i] == EGL_WIDTH) w = attrib_list[i + 1];
            else if (attrib_list[i] == EGL_HEIGHT) h = attrib_list[i + 1];
        }
    }
    uint32_t args[6] = {(uint32_t)(w > 0 ? w : 1), (uint32_t)(h > 0 ? h : 1), 0, 0, 0, 0};
    struct BanyanGpuReplyHeader rep;
    if (banyan_gpu_send_sync(BGPU_OP_EGL_CREATE_PBUFFER_SURFACE, args, NULL, 0, &rep, NULL, 0) != 0 || rep.result == 0) {
        g_last_error = EGL_BAD_SURFACE;
        return EGL_NO_SURFACE;
    }
    BanyanSurfObj* s = (BanyanSurfObj*)calloc(1, sizeof(BanyanSurfObj));
    if (!s) return EGL_NO_SURFACE;
    s->host_id = rep.result;
    s->w = w > 0 ? w : 1;
    s->h = h > 0 ? h : 1;
    s->is_window = 0;
    return (EGLSurface)s;
}

EGLSurface eglCreatePixmapSurface(EGLDisplay dpy, EGLConfig config, void* pixmap, const EGLint* attrib_list) {
    (void)pixmap;
    return eglCreatePbufferSurface(dpy, config, attrib_list);
}

EGLBoolean eglDestroySurface(EGLDisplay dpy, EGLSurface surface) {
    (void)dpy;
    if (!surface) return EGL_FALSE;
    BanyanSurfObj* s = (BanyanSurfObj*)surface;
    uint32_t args[6] = {s->host_id, 0, 0, 0, 0, 0};
    banyan_gpu_send_async(BGPU_OP_EGL_DESTROY_SURFACE, args, NULL, 0);
    if (g_cur.draw == surface) g_cur.draw = EGL_NO_SURFACE;
    if (g_cur.read == surface) g_cur.read = EGL_NO_SURFACE;
    free(s->read_buf);
    free(s);
    return EGL_TRUE;
}

EGLBoolean eglQuerySurface(EGLDisplay dpy, EGLSurface surface, EGLint attribute, EGLint* value) {
    (void)dpy;
    if (!surface || !value) { g_last_error = EGL_BAD_PARAMETER; return EGL_FALSE; }
    BanyanSurfObj* s = (BanyanSurfObj*)surface;
    switch (attribute) {
        case EGL_WIDTH:         *value = s->w; return EGL_TRUE;
        case EGL_HEIGHT:        *value = s->h; return EGL_TRUE;
        case EGL_CONFIG_ID:     *value = 1; return EGL_TRUE;
        case EGL_RENDER_BUFFER: *value = EGL_BACK_BUFFER; return EGL_TRUE;
        case EGL_SWAP_BEHAVIOR: *value = EGL_BUFFER_DESTROYED; return EGL_TRUE;
        default: {
            uint32_t args[6] = {s->host_id, (uint32_t)attribute, 0, 0, 0, 0};
            struct BanyanGpuReplyHeader rep;
            if (banyan_gpu_send_sync(BGPU_OP_EGL_QUERY_SURFACE, args, NULL, 0, &rep, NULL, 0) == 0) {
                *value = (EGLint)rep.result;
                return EGL_TRUE;
            }
            *value = 0;
            return EGL_TRUE;
        }
    }
}

EGLBoolean eglSurfaceAttrib(EGLDisplay dpy, EGLSurface surface, EGLint attribute, EGLint value) {
    (void)dpy; (void)surface; (void)attribute; (void)value;
    return EGL_TRUE;
}

EGLContext eglCreateContext(EGLDisplay dpy, EGLConfig config, EGLContext share_context, const EGLint* attrib_list) {
    (void)config;
    if (!dpy) { g_last_error = EGL_BAD_DISPLAY; return EGL_NO_CONTEXT; }
    int ver = 2;
    if (attrib_list) {
        for (int i = 0; attrib_list[i] != EGL_NONE; i += 2) {
            if (attrib_list[i] == EGL_CONTEXT_CLIENT_VERSION) ver = attrib_list[i + 1];
        }
    }
    if (ver < 2) ver = 2; /* SurfaceFlinger upgrades to GLES20RenderEngine cleanly */
    uint32_t share_id = share_context ? ((BanyanCtxObj*)share_context)->host_id : 0;
    uint32_t args[6] = {(uint32_t)ver, share_id, 0, 0, 0, 0};
    struct BanyanGpuReplyHeader rep;
    if (banyan_gpu_send_sync(BGPU_OP_EGL_CREATE_CONTEXT, args, NULL, 0, &rep, NULL, 0) != 0 || rep.result == 0) {
        g_last_error = EGL_BAD_CONTEXT;
        return EGL_NO_CONTEXT;
    }
    BanyanCtxObj* c = (BanyanCtxObj*)calloc(1, sizeof(BanyanCtxObj));
    if (!c) return EGL_NO_CONTEXT;
    c->host_id = rep.result;
    c->version = ver;
    LOGI("eglCreateContext id=%u (GLES %d)", c->host_id, ver);
    return (EGLContext)c;
}

EGLBoolean eglDestroyContext(EGLDisplay dpy, EGLContext ctx) {
    (void)dpy;
    if (!ctx) return EGL_FALSE;
    BanyanCtxObj* c = (BanyanCtxObj*)ctx;
    uint32_t args[6] = {c->host_id, 0, 0, 0, 0, 0};
    banyan_gpu_send_async(BGPU_OP_EGL_DESTROY_CONTEXT, args, NULL, 0);
    if (g_cur.ctx == ctx) g_cur.ctx = EGL_NO_CONTEXT;
    free(c);
    return EGL_TRUE;
}

EGLBoolean eglQueryContext(EGLDisplay dpy, EGLContext ctx, EGLint attribute, EGLint* value) {
    (void)dpy;
    if (!ctx || !value) return EGL_FALSE;
    BanyanCtxObj* c = (BanyanCtxObj*)ctx;
    switch (attribute) {
        case EGL_CONFIG_ID:              *value = 1; return EGL_TRUE;
        case EGL_CONTEXT_CLIENT_TYPE:    *value = EGL_OPENGL_ES_API; return EGL_TRUE;
        case EGL_CONTEXT_CLIENT_VERSION: *value = c->version; return EGL_TRUE;
        default:                         *value = 0; return EGL_TRUE;
    }
}

EGLBoolean eglMakeCurrent(EGLDisplay dpy, EGLSurface draw, EGLSurface read, EGLContext ctx) {
    if (!dpy) { g_last_error = EGL_BAD_DISPLAY; return EGL_FALSE; }
    uint32_t args[6] = {
        draw ? ((BanyanSurfObj*)draw)->host_id : 0u,
        read ? ((BanyanSurfObj*)read)->host_id : 0u,
        ctx ? ((BanyanCtxObj*)ctx)->host_id : 0u,
        0, 0, 0
    };
    struct BanyanGpuReplyHeader rep;
    if (banyan_gpu_send_sync(BGPU_OP_EGL_MAKE_CURRENT, args, NULL, 0, &rep, NULL, 0) != 0) {
        g_last_error = EGL_BAD_CONTEXT;
        return EGL_FALSE;
    }
    g_cur.draw = draw;
    g_cur.read = read;
    g_cur.ctx = ctx;
    return EGL_TRUE;
}

EGLContext eglGetCurrentContext(void) { return g_cur.ctx; }
EGLSurface eglGetCurrentSurface(EGLint readdraw) { return readdraw == EGL_READ ? g_cur.read : g_cur.draw; }
EGLDisplay eglGetCurrentDisplay(void) { return g_initialized ? (EGLDisplay)(uintptr_t)1 : EGL_NO_DISPLAY; }

EGLBoolean eglSwapBuffers(EGLDisplay dpy, EGLSurface surface) {
    (void)dpy;
    if (!surface) { g_last_error = EGL_BAD_SURFACE; return EGL_FALSE; }
    BanyanSurfObj* s = (BanyanSurfObj*)surface;
    /* For non-primary app windows (HWUI / WebView / ImageWallpaper), read the GPU-rendered
     * pbuffer back into the dequeued gralloc ANativeWindowBuffer and queue it to SurfaceFlinger. */
    if (s->is_window && !s->is_primary) {
        static int s_swap_dbg = 0;
        int valid = anw_is_valid(s->win);
        pfn_anw_dequeue dq = valid ? anw_dequeue_fn(s->win) : NULL;
        pfn_anw_queue q = valid ? anw_queue_fn(s->win) : NULL;
        if (s_swap_dbg == 0) {
            LOGI("non-primary eglSwapBuffers #1 win=%p valid=%d (%dx%d)",
                 s->win, valid, s->w, s->h);
            s_swap_dbg = 1;
        }
        if (dq && q) {
            struct banyan_native_window_buffer* nwb = NULL;
            int fence_fd = -1;
            int drc = dq(s->win, &nwb, &fence_fd);
            if (drc == 0 && nwb) {
                if (fence_fd >= 0) close(fence_fd);
                int ok_pub = 0;
                if (nwb->handle && nwb->handle->magic == BANYAN_GRALLOC_MAGIC && nwb->handle->fd >= 0 && nwb->handle->size > 0) {
                    int w = (nwb->width > 0 && nwb->width < s->w) ? nwb->width : s->w;
                    int h = (nwb->height > 0 && nwb->height < s->h) ? nwb->height : s->h;
                    if (w > 0 && h > 0) {
                        uint32_t shm_id = 0;
                        if (s->last_shm_fd == nwb->handle->fd && s->last_shm_size == nwb->handle->size && s->last_shm_id != 0) {
                            shm_id = s->last_shm_id;
                        } else if (banyan_gpu_register_shm(nwb->handle->fd, (uint32_t)nwb->handle->size, &shm_id) == 0) {
                            s->last_shm_fd = nwb->handle->fd;
                            s->last_shm_size = nwb->handle->size;
                            s->last_shm_id = shm_id;
                        }
                        if (shm_id != 0) {
                            /* Zero-copy Mali-G615 publish: copies backbuffer into shared GPU texture keyed by memfd inode. */
                            uint32_t pargs[6] = {shm_id, (uint32_t)w, (uint32_t)h, 0u, 0u, 0u};
                            struct BanyanGpuReplyHeader prep;
                            if (banyan_gpu_send_sync(BGPU_OP_EGL_PUBLISH_SHM_SURF, pargs, NULL, 0, &prep, NULL, 0) == 0 && prep.status == 0) {
                                ok_pub = 1;
                            }
                        }
                    }
                }
                if (!ok_pub) {
                    LOGE("non-primary PUBLISH failed handle=%p magic=0x%x fd=%d sz=%d",
                         (void*)nwb->handle, nwb->handle ? nwb->handle->magic : 0,
                         nwb->handle ? nwb->handle->fd : -1, nwb->handle ? nwb->handle->size : -1);
                }
                q(s->win, nwb, -1);
                return EGL_TRUE;
            } else {
                LOGE("non-primary dequeueBuffer failed rc=%d nwb=%p", drc, (void*)nwb);
            }
        }
    }
    uint32_t args[6] = {s->host_id, 0, 0, 0, 0, 0};
    struct BanyanGpuReplyHeader rep;
    if (banyan_gpu_send_sync(BGPU_OP_EGL_SWAP_BUFFERS, args, NULL, 0, &rep, NULL, 0) != 0) {
        return EGL_FALSE;
    }
    return EGL_TRUE;
}

EGLBoolean eglSwapInterval(EGLDisplay dpy, EGLint interval) {
    (void)dpy; (void)interval;
    return EGL_TRUE;
}

EGLBoolean eglWaitGL(void) {
    banyan_gpu_send_async(BGPU_OP_GL_FINISH, NULL, NULL, 0);
    return EGL_TRUE;
}

EGLBoolean eglWaitNative(EGLint engine) {
    (void)engine;
    return EGL_TRUE;
}

EGLBoolean eglWaitClient(void) { return eglWaitGL(); }
EGLBoolean eglBindAPI(EGLenum api) { g_bound_api = api; return EGL_TRUE; }
EGLenum eglQueryAPI(void) { return g_bound_api; }
EGLBoolean eglReleaseThread(void) { return EGL_TRUE; }
EGLBoolean eglCopyBuffers(EGLDisplay dpy, EGLSurface surface, void* target) {
    (void)dpy; (void)surface; (void)target;
    return EGL_FALSE;
}
EGLBoolean eglBindTexImage(EGLDisplay dpy, EGLSurface surface, EGLint buffer) {
    (void)dpy; (void)surface; (void)buffer;
    return EGL_TRUE;
}
EGLBoolean eglReleaseTexImage(EGLDisplay dpy, EGLSurface surface, EGLint buffer) {
    (void)dpy; (void)surface; (void)buffer;
    return EGL_TRUE;
}

/* ---- KHR Image / Android native buffer support ---- */

EGLImageKHR eglCreateImageKHR(EGLDisplay dpy, EGLContext ctx, EGLenum target,
                              EGLClientBuffer buffer, const EGLint* attrib_list) {
    (void)dpy; (void)ctx; (void)target; (void)attrib_list;
    if (!buffer) return EGL_NO_IMAGE_KHR;
    const struct banyan_native_window_buffer* nwb = (const struct banyan_native_window_buffer*)buffer;
    if (!nwb->handle || nwb->handle->magic != BANYAN_GRALLOC_MAGIC) {
        LOGE("eglCreateImageKHR: invalid gralloc handle magic=0x%x",
             nwb->handle ? nwb->handle->magic : 0);
        return EGL_NO_IMAGE_KHR;
    }
    BanyanGuestImage* img = (BanyanGuestImage*)calloc(1, sizeof(BanyanGuestImage));
    if (!img) return EGL_NO_IMAGE_KHR;
    img->magic = BANYAN_GUEST_IMAGE_MAGIC;
    img->width = nwb->width;
    img->height = nwb->height;
    img->stride = nwb->stride > 0 ? nwb->stride : nwb->width;
    img->format = nwb->format;
    img->fd = nwb->handle->fd;
    img->size = nwb->handle->size;
    img->offset = nwb->handle->offset;
    img->base = (uintptr_t)nwb->handle->base;
    img->nwb = nwb;
    return (EGLImageKHR)img;
}

EGLBoolean eglDestroyImageKHR(EGLDisplay dpy, EGLImageKHR image) {
    (void)dpy;
    if (!image) return EGL_FALSE;
    BanyanGuestImage* img = (BanyanGuestImage*)image;
    if (img->magic == BANYAN_GUEST_IMAGE_MAGIC) {
        img->magic = 0;
        free(img);
    }
    return EGL_TRUE;
}

EGLSyncKHR eglCreateSyncKHR(EGLDisplay dpy, EGLenum type, const EGLint* attrib_list) {
    (void)dpy; (void)attrib_list;
    /* EGL_SYNC_NATIVE_FENCE_ANDROID (0x3144) is used by SurfaceFlinger::captureScreen()
     * for Recents thumbnails; flush active FBO readback before returning the signaled fence. */
    if (type == 0x3144u) {
        typedef void (*pfn_gl_finish)(void);
        pfn_gl_finish fin = (pfn_gl_finish)lookup_gles2_ext("glFinish");
        if (fin) fin();
    }
    return (EGLSyncKHR)(uintptr_t)1;
}

EGLint eglDupNativeFenceFDANDROID(EGLDisplay dpy, EGLSyncKHR sync) {
    (void)dpy; (void)sync;
    int fd = eventfd(1, EFD_CLOEXEC | EFD_NONBLOCK);
    return (fd >= 0) ? (EGLint)fd : -1;
}

EGLBoolean eglDestroySyncKHR(EGLDisplay dpy, EGLSyncKHR sync) {
    (void)dpy; (void)sync;
    return EGL_TRUE;
}

EGLint eglClientWaitSyncKHR(EGLDisplay dpy, EGLSyncKHR sync, EGLint flags, EGLTimeKHR timeout) {
    (void)dpy; (void)sync; (void)flags; (void)timeout;
    return EGL_CONDITION_SATISFIED_KHR;
}

EGLBoolean eglGetSyncAttribKHR(EGLDisplay dpy, EGLSyncKHR sync, EGLint attribute, EGLint* value) {
    (void)dpy; (void)sync;
    if (!value) return EGL_FALSE;
    if (attribute == EGL_SYNC_STATUS_KHR) *value = EGL_SIGNALED_KHR;
    else *value = 0;
    return EGL_TRUE;
}

__eglMustCastToProperFunctionPointerType eglGetProcAddress(const char* procname) {
    if (!procname) return NULL;
    if (strcmp(procname, "eglCreateImageKHR") == 0) return (__eglMustCastToProperFunctionPointerType)eglCreateImageKHR;
    if (strcmp(procname, "eglDestroyImageKHR") == 0) return (__eglMustCastToProperFunctionPointerType)eglDestroyImageKHR;
    if (strcmp(procname, "eglCreateSyncKHR") == 0) return (__eglMustCastToProperFunctionPointerType)eglCreateSyncKHR;
    if (strcmp(procname, "eglDupNativeFenceFDANDROID") == 0) return (__eglMustCastToProperFunctionPointerType)eglDupNativeFenceFDANDROID;
    if (strcmp(procname, "eglDestroySyncKHR") == 0) return (__eglMustCastToProperFunctionPointerType)eglDestroySyncKHR;
    if (strcmp(procname, "eglClientWaitSyncKHR") == 0) return (__eglMustCastToProperFunctionPointerType)eglClientWaitSyncKHR;
    if (strcmp(procname, "eglGetSyncAttribKHR") == 0) return (__eglMustCastToProperFunctionPointerType)eglGetSyncAttribKHR;
    void* p = lookup_gles2_ext(procname);
    if (p) return (__eglMustCastToProperFunctionPointerType)p;
    return NULL;
}
