/*
 * BanyanOS Guest Audio Primary HAL (audio.primary.default.so)
 * Targets Android 4.4.2 KitKat (AUDIO_DEVICE_API_VERSION_2_0 / hardware/audio.h ABI, ARM32).
 * Streams PCM_16_BIT frames directly over abstract Unix socket \0banyan_audio_<sid>
 * to the host AAudio server in app/src/main/cpp/userland/banyan_audio.h.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <dlfcn.h>
#include <stddef.h>

#define HARDWARE_MODULE_TAG 0x48574d54u  /* 'HWMT' */
#define HARDWARE_DEVICE_TAG 0x48574454u  /* 'HWDT' */
#define HARDWARE_MAKE_API_VERSION(maj, min) ((((maj) & 0xffu) << 8) | ((min) & 0xffu))
#define AUDIO_MODULE_API_VERSION_0_1 HARDWARE_MAKE_API_VERSION(0, 1)
#define AUDIO_DEVICE_API_VERSION_2_0 HARDWARE_MAKE_API_VERSION(2, 0)

#define AUDIO_FORMAT_PCM_16_BIT 0x1u
#define AUDIO_CHANNEL_OUT_MONO 0x1u
#define AUDIO_CHANNEL_OUT_STEREO 0x3u
#define AUDIO_OUTPUT_FLAG_PRIMARY 0x2u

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

struct audio_config {
    uint32_t sample_rate;
    uint32_t channel_mask;
    uint32_t format;
    uint8_t offload_info[64]; /* audio_offload_info_t (64 bytes in KitKat 4.4) */
    uint32_t frame_count;
};

struct audio_stream {
    uint32_t (*get_sample_rate)(const struct audio_stream* stream);
    int (*set_sample_rate)(struct audio_stream* stream, uint32_t rate);
    size_t (*get_buffer_size)(const struct audio_stream* stream);
    uint32_t (*get_channels)(const struct audio_stream* stream);
    uint32_t (*get_format)(const struct audio_stream* stream);
    int (*set_format)(struct audio_stream* stream, uint32_t format);
    int (*standby)(struct audio_stream* stream);
    int (*dump)(const struct audio_stream* stream, int fd);
    uint32_t (*get_device)(const struct audio_stream* stream);
    int (*set_device)(struct audio_stream* stream, uint32_t device);
    int (*set_parameters)(struct audio_stream* stream, const char* kv_pairs);
    char* (*get_parameters)(const struct audio_stream* stream, const char* keys);
    int (*add_audio_effect)(const struct audio_stream* stream, void* effect);
    int (*remove_audio_effect)(const struct audio_stream* stream, void* effect);
};

struct audio_stream_out {
    struct audio_stream common;
    uint32_t (*get_latency)(const struct audio_stream_out* stream);
    int (*set_volume)(struct audio_stream_out* stream, float left, float right);
    ssize_t (*write)(struct audio_stream_out* stream, const void* buffer, size_t bytes);
    int (*get_render_position)(const struct audio_stream_out* stream, uint32_t* dsp_frames);
    int (*get_next_write_timestamp)(const struct audio_stream_out* stream, int64_t* timestamp);
    int (*set_callback)(struct audio_stream_out* stream, void* callback, void* cookie);
    int (*pause)(struct audio_stream_out* stream);
    int (*resume)(struct audio_stream_out* stream);
    int (*drain)(struct audio_stream_out* stream, int type);
    int (*flush)(struct audio_stream_out* stream);
    int (*get_presentation_position)(const struct audio_stream_out* stream, uint64_t* frames, struct timespec* timestamp);
};

struct audio_hw_device {
    struct hw_device_t common;
    uint32_t (*get_supported_devices)(const struct audio_hw_device* dev);
    int (*init_check)(const struct audio_hw_device* dev);
    int (*set_voice_volume)(struct audio_hw_device* dev, float volume);
    int (*set_master_volume)(struct audio_hw_device* dev, float volume);
    int (*get_master_volume)(struct audio_hw_device* dev, float* volume);
    int (*set_mode)(struct audio_hw_device* dev, int mode);
    int (*set_mic_mute)(struct audio_hw_device* dev, int state);
    int (*get_mic_mute)(const struct audio_hw_device* dev, int* state);
    int (*set_parameters)(struct audio_hw_device* dev, const char* kv_pairs);
    char* (*get_parameters)(const struct audio_hw_device* dev, const char* keys);
    size_t (*get_input_buffer_size)(const struct audio_hw_device* dev, const struct audio_config* config);
    int (*open_output_stream)(struct audio_hw_device* dev,
                              int handle,
                              uint32_t devices,
                              uint32_t flags,
                              struct audio_config* config,
                              struct audio_stream_out** stream_out);
    void (*close_output_stream)(struct audio_hw_device* dev, struct audio_stream_out* stream_out);
    int (*open_input_stream)(struct audio_hw_device* dev,
                             int handle,
                             uint32_t devices,
                             struct audio_config* config,
                             void** stream_in);
    void (*close_input_stream)(struct audio_hw_device* dev, void* stream_in);
    int (*dump)(const struct audio_hw_device* dev, int fd);
    int (*set_master_mute)(struct audio_hw_device* dev, int mute);
    int (*get_master_mute)(struct audio_hw_device* dev, int* mute);
};

/* Wire header matching app/src/main/cpp/userland/banyan_audio.h */
struct banyan_audio_hdr {
    char magic[4];         /* "BAUD" */
    uint32_t sample_rate;
    uint32_t channels;
    uint32_t format;       /* 1 = PCM_I16 */
};

struct banyan_stream_out {
    struct audio_stream_out stream;
    pthread_mutex_t mu;
    int sock_fd;
    uint32_t sample_rate;
    uint32_t channels;
    uint64_t frames_written;
    int standby;
    int muted;
    float vol_l;
    float vol_r;
};

struct banyan_audio_dev {
    struct audio_hw_device device;
    pthread_mutex_t mu;
    int mic_mute;
    int master_mute;
    float master_vol;
};

typedef int (*pfn_property_get)(const char* key, char* value, const char* default_value);

static int get_audio_sock_name(char* out, size_t cap) {
    if (cap < 32) return -1;
    const char* sid = getenv("BANYAN_SESSION_ID");
    if (sid && sid[0]) {
        const char* pfx = "banyan_audio_";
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
        if (pg && pg("ro.banyan.audio_sock", out, "") > 0 && out[0] != '\0') {
            return 0;
        }
    }
    return -1;
}

static int connect_host_audio(uint32_t rate, uint32_t ch) {
    char name[108];
    memset(name, 0, sizeof(name));
    if (get_audio_sock_name(name, sizeof(name)) != 0) return -1;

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

    struct banyan_audio_hdr hdr;
    memcpy(hdr.magic, "BAUD", 4);
    hdr.sample_rate = rate;
    hdr.channels = ch;
    hdr.format = 1u;
    if (send(fd, &hdr, sizeof(hdr), MSG_NOSIGNAL) != (ssize_t)sizeof(hdr)) {
        close(fd);
        return -1;
    }
    return fd;
}

static uint32_t out_get_sample_rate(const struct audio_stream* s) {
    return ((const struct banyan_stream_out*)s)->sample_rate;
}
static int out_set_sample_rate(struct audio_stream* s, uint32_t rate) {
    (void)s; (void)rate;
    return -ENOSYS;
}
static size_t out_get_buffer_size(const struct audio_stream* s) {
    const struct banyan_stream_out* o = (const struct banyan_stream_out*)s;
    return 2048u * o->channels * 2u; /* 2048 frames PCM16 (~46 ms at 44.1 kHz, prevents JIT xruns) */
}
static uint32_t out_get_channels(const struct audio_stream* s) {
    const struct banyan_stream_out* o = (const struct banyan_stream_out*)s;
    return o->channels == 1u ? AUDIO_CHANNEL_OUT_MONO : AUDIO_CHANNEL_OUT_STEREO;
}
static uint32_t out_get_format(const struct audio_stream* s) {
    (void)s;
    return AUDIO_FORMAT_PCM_16_BIT;
}
static int out_set_format(struct audio_stream* s, uint32_t fmt) {
    (void)s; (void)fmt;
    return -ENOSYS;
}
static int out_standby(struct audio_stream* s) {
    struct banyan_stream_out* o = (struct banyan_stream_out*)s;
    pthread_mutex_lock(&o->mu);
    if (o->sock_fd >= 0) {
        close(o->sock_fd);
        o->sock_fd = -1;
    }
    o->standby = 1;
    pthread_mutex_unlock(&o->mu);
    return 0;
}
static int out_dump(const struct audio_stream* s, int fd) { (void)s; (void)fd; return 0; }
static uint32_t out_get_device(const struct audio_stream* s) { (void)s; return 0x2u; /* SPEAKER */ }
static int out_set_device(struct audio_stream* s, uint32_t d) { (void)s; (void)d; return 0; }
static int out_set_parameters(struct audio_stream* s, const char* kv) { (void)s; (void)kv; return 0; }
static char* out_get_parameters(const struct audio_stream* s, const char* k) { (void)s; (void)k; return strdup(""); }
static int out_add_audio_effect(const struct audio_stream* s, void* e) { (void)s; (void)e; return 0; }
static int out_remove_audio_effect(const struct audio_stream* s, void* e) { (void)s; (void)e; return 0; }

static uint32_t out_get_latency(const struct audio_stream_out* s) {
    (void)s;
    return 85u;
}
static int out_set_volume(struct audio_stream_out* s, float left, float right) {
    struct banyan_stream_out* o = (struct banyan_stream_out*)s;
    o->vol_l = left;
    o->vol_r = right;
    return 0;
}
static ssize_t out_write(struct audio_stream_out* s, const void* buffer, size_t bytes) {
    struct banyan_stream_out* o = (struct banyan_stream_out*)s;
    if (!buffer || bytes == 0) return 0;
    const size_t frame_bytes = o->channels * 2u;
    const uint64_t frames = bytes / frame_bytes;

    pthread_mutex_lock(&o->mu);
    if (o->standby || o->sock_fd < 0) {
        o->sock_fd = connect_host_audio(o->sample_rate, o->channels);
        o->standby = 0;
    }
    int fd = o->sock_fd;
    int sent_ok = 0;
    if (fd >= 0) {
        const uint8_t* p = (const uint8_t*)buffer;
        size_t rem = bytes;
        sent_ok = 1;
        while (rem > 0) {
            ssize_t w = send(fd, p, rem, MSG_NOSIGNAL);
            if (w <= 0) {
                close(o->sock_fd);
                o->sock_fd = -1;
                sent_ok = 0;
                break;
            }
            p += w;
            rem -= (size_t)w;
        }
    }
    o->frames_written += frames;
    pthread_mutex_unlock(&o->mu);

    if (!sent_ok && frames > 0 && o->sample_rate > 0) {
        /* Pace writes cleanly when host audio socket is unavailable so AudioFlinger never spins CPU. */
        struct timespec ts;
        uint64_t ns = (frames * 1000000000ULL) / o->sample_rate;
        ts.tv_sec = (time_t)(ns / 1000000000ULL);
        ts.tv_nsec = (long)(ns % 1000000000ULL);
        nanosleep(&ts, NULL);
    }
    return (ssize_t)bytes;
}
static int out_get_render_position(const struct audio_stream_out* s, uint32_t* dsp_frames) {
    const struct banyan_stream_out* o = (const struct banyan_stream_out*)s;
    if (dsp_frames) *dsp_frames = (uint32_t)o->frames_written;
    return 0;
}
static int out_get_next_write_timestamp(const struct audio_stream_out* s, int64_t* timestamp) {
    (void)s; (void)timestamp;
    return -ENOSYS;
}
static int out_get_presentation_position(const struct audio_stream_out* s, uint64_t* frames, struct timespec* ts) {
    const struct banyan_stream_out* o = (const struct banyan_stream_out*)s;
    if (frames) *frames = o->frames_written;
    if (ts) clock_gettime(CLOCK_MONOTONIC, ts);
    return 0;
}

static uint32_t adev_get_supported_devices(const struct audio_hw_device* dev) { (void)dev; return 0x2u; }
static int adev_init_check(const struct audio_hw_device* dev) { (void)dev; return 0; }
static int adev_set_voice_volume(struct audio_hw_device* dev, float v) { (void)dev; (void)v; return 0; }
static int adev_set_master_volume(struct audio_hw_device* dev, float v) {
    ((struct banyan_audio_dev*)dev)->master_vol = v;
    return 0;
}
static int adev_get_master_volume(struct audio_hw_device* dev, float* v) {
    if (v) *v = ((struct banyan_audio_dev*)dev)->master_vol;
    return 0;
}
static int adev_set_mode(struct audio_hw_device* dev, int mode) { (void)dev; (void)mode; return 0; }
static int adev_set_mic_mute(struct audio_hw_device* dev, int state) {
    ((struct banyan_audio_dev*)dev)->mic_mute = state;
    return 0;
}
static int adev_get_mic_mute(const struct audio_hw_device* dev, int* state) {
    if (state) *state = ((const struct banyan_audio_dev*)dev)->mic_mute;
    return 0;
}
static int adev_set_parameters(struct audio_hw_device* dev, const char* kv) { (void)dev; (void)kv; return 0; }
static char* adev_get_parameters(const struct audio_hw_device* dev, const char* k) { (void)dev; (void)k; return strdup(""); }
static size_t adev_get_input_buffer_size(const struct audio_hw_device* dev, const struct audio_config* cfg) {
    (void)dev;
    /* Return a realistic 20 ms mono PCM16 input frame size so Chromium AudioManagerAndroid
     * and AudioRecord probes get a valid non-zero buffer size instead of crashing. */
    uint32_t rate = (cfg && cfg->sample_rate >= 8000 && cfg->sample_rate <= 48000) ? cfg->sample_rate : 16000u;
    uint32_t frames = (rate / 50u + 15u) & ~15u;
    return (size_t)frames * 2u;
}
static int adev_open_output_stream(struct audio_hw_device* dev,
                                   int handle,
                                   uint32_t devices,
                                   uint32_t flags,
                                   struct audio_config* config,
                                   struct audio_stream_out** stream_out) {
    (void)dev; (void)handle; (void)devices; (void)flags;
    if (!stream_out) return -EINVAL;
    struct banyan_stream_out* o = (struct banyan_stream_out*)calloc(1, sizeof(struct banyan_stream_out));
    if (!o) return -ENOMEM;
    pthread_mutex_init(&o->mu, NULL);
    o->sock_fd = -1;
    o->standby = 1;
    o->sample_rate = (config && config->sample_rate >= 8000 && config->sample_rate <= 96000) ? config->sample_rate : 44100u;
    o->channels = 2u;
    if (config && config->channel_mask == AUDIO_CHANNEL_OUT_MONO) o->channels = 1u;
    o->vol_l = o->vol_r = 1.0f;

    if (config) {
        config->sample_rate = o->sample_rate;
        config->channel_mask = (o->channels == 1u) ? AUDIO_CHANNEL_OUT_MONO : AUDIO_CHANNEL_OUT_STEREO;
        config->format = AUDIO_FORMAT_PCM_16_BIT;
    }

    o->stream.common.get_sample_rate = out_get_sample_rate;
    o->stream.common.set_sample_rate = out_set_sample_rate;
    o->stream.common.get_buffer_size = out_get_buffer_size;
    o->stream.common.get_channels = out_get_channels;
    o->stream.common.get_format = out_get_format;
    o->stream.common.set_format = out_set_format;
    o->stream.common.standby = out_standby;
    o->stream.common.dump = out_dump;
    o->stream.common.get_device = out_get_device;
    o->stream.common.set_device = out_set_device;
    o->stream.common.set_parameters = out_set_parameters;
    o->stream.common.get_parameters = out_get_parameters;
    o->stream.common.add_audio_effect = out_add_audio_effect;
    o->stream.common.remove_audio_effect = out_remove_audio_effect;
    o->stream.get_latency = out_get_latency;
    o->stream.set_volume = out_set_volume;
    o->stream.write = out_write;
    o->stream.get_render_position = out_get_render_position;
    o->stream.get_next_write_timestamp = out_get_next_write_timestamp;
    o->stream.get_presentation_position = out_get_presentation_position;
    *stream_out = &o->stream;
    return 0;
}
static void adev_close_output_stream(struct audio_hw_device* dev, struct audio_stream_out* stream) {
    (void)dev;
    if (!stream) return;
    struct banyan_stream_out* o = (struct banyan_stream_out*)stream;
    out_standby(&o->stream.common);
    pthread_mutex_destroy(&o->mu);
    free(o);
}
static int adev_open_input_stream(struct audio_hw_device* dev, int handle, uint32_t devices,
                                  struct audio_config* config, void** stream_in) {
    (void)dev; (void)handle; (void)devices; (void)config;
    if (stream_in) *stream_in = NULL;
    return -ENOSYS;
}
static void adev_close_input_stream(struct audio_hw_device* dev, void* stream_in) {
    (void)dev; (void)stream_in;
}
static int adev_dump(const struct audio_hw_device* dev, int fd) { (void)dev; (void)fd; return 0; }
static int adev_set_master_mute(struct audio_hw_device* dev, int mute) {
    ((struct banyan_audio_dev*)dev)->master_mute = mute;
    return 0;
}
static int adev_get_master_mute(struct audio_hw_device* dev, int* mute) {
    if (mute) *mute = ((const struct banyan_audio_dev*)dev)->master_mute;
    return 0;
}
static int adev_close(struct hw_device_t* dev) {
    if (!dev) return 0;
    struct banyan_audio_dev* d = (struct banyan_audio_dev*)dev;
    pthread_mutex_destroy(&d->mu);
    free(d);
    return 0;
}

static int adev_open(const struct hw_module_t* module, const char* name, struct hw_device_t** device) {
    if (!name || strcmp(name, "audio_hw_if") != 0 || !device) return -EINVAL;
    struct banyan_audio_dev* d = (struct banyan_audio_dev*)calloc(1, sizeof(struct banyan_audio_dev));
    if (!d) return -ENOMEM;
    pthread_mutex_init(&d->mu, NULL);
    d->master_vol = 1.0f;
    d->device.common.tag = HARDWARE_DEVICE_TAG;
    d->device.common.version = AUDIO_DEVICE_API_VERSION_2_0;
    d->device.common.module = (struct hw_module_t*)module;
    d->device.common.close = adev_close;
    d->device.get_supported_devices = adev_get_supported_devices;
    d->device.init_check = adev_init_check;
    d->device.set_voice_volume = adev_set_voice_volume;
    d->device.set_master_volume = adev_set_master_volume;
    d->device.get_master_volume = adev_get_master_volume;
    d->device.set_mode = adev_set_mode;
    d->device.set_mic_mute = adev_set_mic_mute;
    d->device.get_mic_mute = adev_get_mic_mute;
    d->device.set_parameters = adev_set_parameters;
    d->device.get_parameters = adev_get_parameters;
    d->device.get_input_buffer_size = adev_get_input_buffer_size;
    d->device.open_output_stream = adev_open_output_stream;
    d->device.close_output_stream = adev_close_output_stream;
    d->device.open_input_stream = adev_open_input_stream;
    d->device.close_input_stream = adev_close_input_stream;
    d->device.dump = adev_dump;
    d->device.set_master_mute = adev_set_master_mute;
    d->device.get_master_mute = adev_get_master_mute;
    *device = &d->device.common;
    return 0;
}

static struct hw_module_methods_t g_hal_methods = {
    .open = adev_open,
};

struct hw_module_t __attribute__((visibility("default"))) HMI = {
    .tag = HARDWARE_MODULE_TAG,
    .module_api_version = AUDIO_MODULE_API_VERSION_0_1,
    .hal_api_version = 0,
    .id = "audio",
    .name = "BanyanOS AAudio Primary HAL",
    .author = "BanyanOS",
    .methods = &g_hal_methods,
};
