#ifndef BANYAN_GPU_SERVER_H
#define BANYAN_GPU_SERVER_H

#include "banyan_gpu_proto.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <mutex>
#include <string>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <vector>

#if defined(__ANDROID__)
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <android/log.h>
#include <android/native_window.h>
#define BGPU_LOGI(...) __android_log_print(ANDROID_LOG_INFO, "BanyanGpu", __VA_ARGS__)
#define BGPU_LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "BanyanGpu", __VA_ARGS__)
#else
#define BGPU_LOGI(...) do {} while (0)
#define BGPU_LOGE(...) do {} while (0)
#endif

namespace banyan::gpu {

inline bool send_all_gpu(int fd, const void* buf, size_t len) {
    const auto* p = static_cast<const uint8_t*>(buf);
    while (len > 0) {
        const ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n <= 0) return false;
        p += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

inline bool recv_all_gpu(int fd, void* buf, size_t len) {
    auto* p = static_cast<uint8_t*>(buf);
    while (len > 0) {
        const ssize_t n = recv(fd, p, len, 0);
        if (n <= 0) return false;
        p += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

// Receives exact byte count while capturing an optional SCM_RIGHTS FD attached to the message.
inline bool recv_all_gpu_with_fd(int fd, void* buf, size_t len, int* out_fd) {
    if (out_fd) *out_fd = -1;
    auto* p = static_cast<uint8_t*>(buf);
    while (len > 0) {
        struct iovec iov{};
        iov.iov_base = p;
        iov.iov_len = len;
        union {
            struct cmsghdr align;
            char cbuf[CMSG_SPACE(sizeof(int) * 4)];
        } u{};
        struct msghdr mh{};
        mh.msg_iov = &iov;
        mh.msg_iovlen = 1;
        mh.msg_control = u.cbuf;
        mh.msg_controllen = sizeof(u.cbuf);
        const ssize_t n = recvmsg(fd, &mh, MSG_CMSG_CLOEXEC);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return false;
        }
        for (struct cmsghdr* cm = CMSG_FIRSTHDR(&mh); cm != nullptr; cm = CMSG_NXTHDR(&mh, cm)) {
            if (cm->cmsg_level == SOL_SOCKET && cm->cmsg_type == SCM_RIGHTS &&
                cm->cmsg_len >= CMSG_LEN(sizeof(int))) {
                const size_t n_fds = (cm->cmsg_len - CMSG_LEN(0)) / sizeof(int);
                const auto* fds = reinterpret_cast<const int*>(CMSG_DATA(cm));
                for (size_t i = 0; i < n_fds; ++i) {
                    if (out_fd && *out_fd < 0) *out_fd = fds[i];
                    else close(fds[i]);
                }
            }
        }
        p += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

inline void probe_vulkan_caps(GpuCapsPayload& caps) {
    caps.has_vulkan = 0;
    caps.vulkan_api_version = 0;
    void* vk = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    if (!vk) vk = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!vk) return;
    using PfnEnumVer = int (*)(uint32_t*);
    auto enum_ver = reinterpret_cast<PfnEnumVer>(dlsym(vk, "vkEnumerateInstanceVersion"));
    if (enum_ver) {
        uint32_t ver = 0;
        if (enum_ver(&ver) == 0) {
            caps.has_vulkan = 1;
            caps.vulkan_api_version = ver;
        }
    } else if (dlsym(vk, "vkCreateInstance") != nullptr) {
        caps.has_vulkan = 1;
        caps.vulkan_api_version = (1u << 22);  // Vulkan 1.0
    }
    dlclose(vk);
}

// Host EGL/GLES2 command-stream server + zero-copy ANativeWindow presenter.
// Forwards guest GLES/EGL commands directly to the host phone's GPU (e.g. Mali-G615).
class HostGpuServer {
public:
    bool start(const std::string& abstract_name) {
        stop();
        const int srv = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (srv < 0) return false;
        struct sockaddr_un au{};
        au.sun_family = AF_UNIX;
        au.sun_path[0] = '\0';
        const size_t n = (abstract_name.size() < sizeof(au.sun_path) - 2) ? abstract_name.size() : (sizeof(au.sun_path) - 2);
        std::memcpy(au.sun_path + 1, abstract_name.data(), n);
        const socklen_t len = static_cast<socklen_t>(offsetof(struct sockaddr_un, sun_path) + 1 + n);
        if (bind(srv, reinterpret_cast<struct sockaddr*>(&au), len) != 0 || listen(srv, 16) != 0) {
            close(srv);
            return false;
        }
        srv_fd_.store(srv);
        stop_flag_.store(false);
        hw_surface_active_.store(false);
        BGPU_LOGI("HostGpuServer listening on @%s", abstract_name.c_str());
        worker_ = std::thread([this, srv]() { accept_loop(srv); });
        return true;
    }

    void stop() {
        stop_flag_.store(true);
        const int srv = srv_fd_.exchange(-1);
        if (srv >= 0) {
            shutdown(srv, SHUT_RDWR);
            close(srv);
        }
        if (worker_.joinable()) worker_.join();
        // Join all client threads
        std::vector<std::thread> to_join;
        {
            std::lock_guard<std::mutex> lk(client_threads_mu_);
            to_join = std::move(client_threads_);
        }
        for (auto& t : to_join) if (t.joinable()) t.join();
#if defined(__ANDROID__)
        {
            std::lock_guard<std::mutex> slk(shared_tex_mu_);
            shared_gpu_tex_.clear();
            EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
            if (root_share_ctx_ != EGL_NO_CONTEXT && dpy != EGL_NO_DISPLAY) {
                eglDestroyContext(dpy, root_share_ctx_);
                root_share_ctx_ = EGL_NO_CONTEXT;
            }
        }
#endif
        hw_surface_active_.store(false);
    }

    bool is_hw_surface_active() const { return hw_surface_active_.load(); }

    std::string probe_summary() const {
        GpuCapsPayload caps{};
        probe_vulkan_caps(caps);
#if defined(__ANDROID__)
        EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        EGLint maj = 0, min = 0;
        if (dpy != EGL_NO_DISPLAY && eglInitialize(dpy, &maj, &min)) {
            caps.egl_major = static_cast<uint32_t>(maj);
            caps.egl_minor = static_cast<uint32_t>(min);
            const char* v = eglQueryString(dpy, EGL_VENDOR);
            if (v) std::strncpy(caps.vendor, v, sizeof(caps.vendor) - 1);
            EGLint attribs[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE};
            EGLConfig cfg{};
            EGLint ncfg = 0;
            if (eglChooseConfig(dpy, attribs, &cfg, 1, &ncfg) && ncfg > 0) {
                EGLint ctx_attr[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
                EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
                EGLint pb_attr[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
                EGLSurface pb = eglCreatePbufferSurface(dpy, cfg, pb_attr);
                if (ctx != EGL_NO_CONTEXT && pb != EGL_NO_SURFACE && eglMakeCurrent(dpy, pb, pb, ctx)) {
                    const char* r = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
                    if (r) std::strncpy(caps.renderer, r, sizeof(caps.renderer) - 1);
                    caps.gles_major = 2;
                    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
                }
                if (pb != EGL_NO_SURFACE) eglDestroySurface(dpy, pb);
                if (ctx != EGL_NO_CONTEXT) eglDestroyContext(dpy, ctx);
            }
        }
#else
        std::strncpy(caps.renderer, "Host GLES/Vulkan unavailable (non-Android)", sizeof(caps.renderer) - 1);
#endif
        char buf[384];
        std::snprintf(buf, sizeof(buf),
                      "EGL %u.%u | GLES %u.x | renderer=%s | vendor=%s | Vulkan=%s (%u.%u.%u)",
                      caps.egl_major, caps.egl_minor, caps.gles_major,
                      caps.renderer[0] ? caps.renderer : "unknown",
                      caps.vendor[0] ? caps.vendor : "unknown",
                      caps.has_vulkan ? "yes" : "no",
                      (caps.vulkan_api_version >> 22) & 0x7fu,
                      (caps.vulkan_api_version >> 12) & 0x3ffu,
                      caps.vulkan_api_version & 0xfffu);
        return std::string(buf);
    }

#if defined(__ANDROID__)
    void set_native_window(ANativeWindow* win) {
        std::lock_guard<std::mutex> lk(win_mu_);
        if (native_win_ == win) return;
        destroy_presenter_egl_locked();
        if (native_win_) ANativeWindow_release(native_win_);
        native_win_ = win;
        if (native_win_) {
            ANativeWindow_acquire(native_win_);
            const int32_t gw = default_w_.load();
            const int32_t gh = default_h_.load();
            ANativeWindow_setBuffersGeometry(native_win_, gw > 0 ? gw : 720, gh > 0 ? gh : 1280, WINDOW_FORMAT_RGBA_8888);
        }
        win_gen_.fetch_add(1u);
    }

    // Hardware GLES2 texture-quad presenter for raw 1080x1920 RGBA frames (hybrid fallback when guest ICD inactive).
    bool present_rgba_on_gpu(const uint8_t* rgba, uint32_t width, uint32_t height) {
        if (hw_surface_active_.load()) return true;
        if (!rgba || width == 0 || height == 0) return false;
        std::lock_guard<std::mutex> lk(win_mu_);
        if (hw_surface_active_.load()) return true;
        if (!native_win_) return false;
        const size_t total = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
        // Fast dense 64-bit FNV-1a hash to skip redundant 8.3 MB GPU uploads when idle.
        uint64_t h = 14695981039346656037ull;
        const size_t step = (total > 4096u) ? 512u : 8u;
        for (size_t i = 0; i + 8u <= total; i += step) {
            uint64_t q = 0;
            std::memcpy(&q, rgba + i, 8);
            h ^= q;
            h *= 1099511628211ull;
        }
        const size_t clock_off = (24u * width + (width > 256u ? width - 256u : 0u)) * 4u;
        if (clock_off + 1024u <= total) {
            for (size_t i = clock_off; i + 8u <= clock_off + 1024u; i += 64u) {
                uint64_t q = 0;
                std::memcpy(&q, rgba + i, 8);
                h ^= q;
                h *= 1099511628211ull;
            }
        }
        if (pres_tex_w_ == width && pres_tex_h_ == height && h == last_frame_hash_) {
            return true;
        }
        if (!ensure_presenter_egl_locked()) return false;
        last_frame_hash_ = h;
        glViewport(0, 0, pres_w_, pres_h_);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, pres_tex_);
        if (pres_tex_w_ != width || pres_tex_h_ != height) {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, static_cast<GLsizei>(width), static_cast<GLsizei>(height),
                         0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
            pres_tex_w_ = width;
            pres_tex_h_ = height;
        } else {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height),
                            GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        }
        static const float kQuad[] = {
            -1.f, -1.f, 0.f, 1.f,
             1.f, -1.f, 1.f, 1.f,
            -1.f,  1.f, 0.f, 0.f,
             1.f,  1.f, 1.f, 0.f,
        };
        glUseProgram(pres_prog_);
        glUniform1i(pres_sampler_, 0);
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, kQuad);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, kQuad + 2);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        const EGLBoolean swapped = eglSwapBuffers(pres_dpy_, pres_surf_);
        eglMakeCurrent(pres_dpy_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        return swapped == EGL_TRUE;
    }

    void release_presenter() {
        std::lock_guard<std::mutex> lk(win_mu_);
        destroy_presenter_egl_locked();
        if (native_win_) {
            ANativeWindow_release(native_win_);
            native_win_ = nullptr;
        }
        win_gen_.fetch_add(1u);
    }
#endif

    ~HostGpuServer() {
        stop();
#if defined(__ANDROID__)
        release_presenter();
#endif
    }

private:
    void accept_loop(int srv) {
        while (!stop_flag_.load()) {
            const int cfd = accept(srv, nullptr, nullptr);
            if (cfd < 0) {
                if (stop_flag_.load()) break;
                continue;
            }
            // Track client threads so stop() can join them
            {
                std::lock_guard<std::mutex> lk(client_threads_mu_);
                // Reap any finished threads first
                client_threads_.erase(
                    std::remove_if(client_threads_.begin(), client_threads_.end(),
                                   [](std::thread& t) { return !t.joinable(); }),
                    client_threads_.end());
                client_threads_.emplace_back([this, cfd]() { handle_client(cfd); });
            }
        }
    }

    struct ClientSurf {
#if defined(__ANDROID__)
        EGLSurface egl_surf = EGL_NO_SURFACE;
#endif
        bool is_window = false;
        bool is_primary_win = false;
        bool is_real_win = false;
        uint32_t win_gen = 0;
        int32_t w = 1080;
        int32_t h = 1920;
    };

    struct ShmEntry {
        int fd = -1;
        void* base = nullptr;
        size_t size = 0;
        uint64_t dev_ino = 0;
    };
    struct SharedGpuTex {
        GLuint tex = 0;
        int32_t w = 0;
        int32_t h = 0;
    };
    struct FlipResources {
        GLuint raw_tex = 0;
        GLuint fbo = 0;
        GLuint prog = 0;
        GLint pos_loc = -1;
        GLint uv_loc = -1;
        GLint tex_loc = -1;
        int32_t raw_w = 0;
        int32_t raw_h = 0;
    };

    void handle_client(int cfd) {
        GpuCmdHeader hdr{};
        std::vector<uint8_t> payload;
        std::vector<uint8_t> out_payload;
        std::unordered_map<uint32_t, ShmEntry> shm_pool;
        std::vector<uint8_t> shm_scratch;
        auto close_shm = [](ShmEntry& e) {
            if (e.base && e.base != MAP_FAILED && e.size > 0) munmap(e.base, e.size);
            if (e.fd >= 0) close(e.fd);
            e.base = nullptr;
            e.fd = -1;
            e.size = 0;
        };
#if defined(__ANDROID__)
        FlipResources flip_res{};
        auto cleanup_flip = [&]() {
            if (flip_res.raw_tex) { glDeleteTextures(1, &flip_res.raw_tex); flip_res.raw_tex = 0; }
            if (flip_res.fbo) { glDeleteFramebuffers(1, &flip_res.fbo); flip_res.fbo = 0; }
            if (flip_res.prog) { glDeleteProgram(flip_res.prog); flip_res.prog = 0; }
            flip_res.raw_w = flip_res.raw_h = 0;
        };
        auto ensure_flip_prog = [&]() -> bool {
            if (flip_res.prog != 0) return true;
            static const char* kVS =
                "attribute vec2 aPos; attribute vec2 aUv; varying vec2 vUv;"
                "void main() { vUv = aUv; gl_Position = vec4(aPos, 0.0, 1.0); }";
            static const char* kFS =
                "precision mediump float; varying vec2 vUv; uniform sampler2D uTex;"
                "void main() { gl_FragColor = texture2D(uTex, vUv); }";
            auto compile = [](GLenum type, const char* src) -> GLuint {
                GLuint s = glCreateShader(type);
                glShaderSource(s, 1, &src, nullptr);
                glCompileShader(s);
                GLint ok = 0;
                glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
                if (!ok) { glDeleteShader(s); return 0; }
                return s;
            };
            GLuint vs = compile(GL_VERTEX_SHADER, kVS);
            GLuint fs = compile(GL_FRAGMENT_SHADER, kFS);
            if (!vs || !fs) { if (vs) glDeleteShader(vs); if (fs) glDeleteShader(fs); return false; }
            GLuint p = glCreateProgram();
            glAttachShader(p, vs);
            glAttachShader(p, fs);
            glLinkProgram(p);
            glDeleteShader(vs);
            glDeleteShader(fs);
            GLint ok = 0;
            glGetProgramiv(p, GL_LINK_STATUS, &ok);
            if (!ok) { glDeleteProgram(p); return false; }
            flip_res.prog = p;
            flip_res.pos_loc = glGetAttribLocation(p, "aPos");
            flip_res.uv_loc = glGetAttribLocation(p, "aUv");
            flip_res.tex_loc = glGetUniformLocation(p, "uTex");
            glGenFramebuffers(1, &flip_res.fbo);
            glGenTextures(1, &flip_res.raw_tex);
            glBindTexture(GL_TEXTURE_2D, flip_res.raw_tex);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            return true;
        };
#endif

#if defined(__ANDROID__)
        EGLDisplay dpy = EGL_NO_DISPLAY;
        EGLConfig cfg{};
        std::unordered_map<uint32_t, EGLContext> ctxs;
        std::unordered_map<uint32_t, ClientSurf> surfs;
        uint32_t cur_draw_id = 0, cur_read_id = 0, cur_ctx_id = 0;
        uint32_t cur_array_buf = 0;
        GLint cur_unpack_align = 4;
        uint32_t next_id = 1;
        bool client_owns_hw_win = false;
        uint32_t swap_count = 0;

        auto bind_client_window_surf = [&](ClientSurf& cs) -> bool {
            std::lock_guard<std::mutex> lk(win_mu_);
            const uint32_t g = win_gen_.load();
            if (cs.is_real_win && cs.win_gen == g && cs.egl_surf != EGL_NO_SURFACE) return true;
            if (!native_win_) return false;
            if (cur_draw_id != 0 || cur_read_id != 0) {
                eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            }
            // Release hybrid fb0 presenter surface before claiming native_win_ for direct Mali-G615 compositing.
            destroy_presenter_egl_locked();
            if (cs.egl_surf != EGL_NO_SURFACE) {
                eglDestroySurface(dpy, cs.egl_surf);
                cs.egl_surf = EGL_NO_SURFACE;
            }
            ANativeWindow_setBuffersGeometry(native_win_, cs.w > 0 ? cs.w : 1080, cs.h > 0 ? cs.h : 1920,
                                             WINDOW_FORMAT_RGBA_8888);
            EGLSurface ws = eglCreateWindowSurface(dpy, cfg, native_win_, nullptr);
            if (ws == EGL_NO_SURFACE) {
                BGPU_LOGE("eglCreateWindowSurface failed: 0x%x", eglGetError());
                return false;
            }
            cs.egl_surf = ws;
            cs.is_real_win = true;
            cs.win_gen = g;
            hw_surface_active_.store(true);
            client_owns_hw_win = true;
            BGPU_LOGI("Guest hardware window surface bound to Mali-G615 (%dx%d, gen=%u)", cs.w, cs.h, g);
            return true;
        };

        auto ensure_pbuffer_surf = [&](ClientSurf& cs) -> bool {
            if (cs.egl_surf != EGL_NO_SURFACE) return true;
            EGLint pattr[] = {EGL_WIDTH, cs.w > 0 ? cs.w : 16, EGL_HEIGHT, cs.h > 0 ? cs.h : 16, EGL_NONE};
            cs.egl_surf = eglCreatePbufferSurface(dpy, cfg, pattr);
            cs.is_real_win = false;
            return cs.egl_surf != EGL_NO_SURFACE;
        };

        auto apply_draw_attribs = [&](const uint8_t* p, size_t plen, uint32_t attrib_count,
                                      uint32_t index_bytes, const void** out_idx_ptr) -> bool {
            const size_t desc_bytes = static_cast<size_t>(attrib_count) * sizeof(GpuDrawAttrib);
            if (desc_bytes + index_bytes > plen) return false;
            const uint8_t* blob = p + desc_bytes + index_bytes;
            const size_t blob_len = plen - desc_bytes - index_bytes;
            if (out_idx_ptr) *out_idx_ptr = (index_bytes > 0) ? (p + desc_bytes) : nullptr;
            for (uint32_t i = 0; i < attrib_count; ++i) {
                GpuDrawAttrib a{};
                std::memcpy(&a, p + i * sizeof(GpuDrawAttrib), sizeof(a));
                if (a.vbo != 0) {
                    glBindBuffer(GL_ARRAY_BUFFER, a.vbo);
                    glVertexAttribPointer(a.index, a.size, a.type, static_cast<GLboolean>(a.normalized),
                                          a.stride, reinterpret_cast<const void*>(static_cast<uintptr_t>(a.byte_offset)));
                } else {
                    if (a.byte_offset + a.data_len > blob_len) return false;
                    glBindBuffer(GL_ARRAY_BUFFER, 0);
                    glVertexAttribPointer(a.index, a.size, a.type, static_cast<GLboolean>(a.normalized),
                                          a.stride, blob + a.byte_offset);
                }
                glEnableVertexAttribArray(a.index);
            }
            return true;
        };
#endif

        BGPU_LOGI("GPU client connected (fd=%d)", cfd);
        int recv_fd = -1;
        while (!stop_flag_.load() && recv_all_gpu_with_fd(cfd, &hdr, sizeof(hdr), &recv_fd)) {
            if (hdr.magic != BANYAN_GPU_PROTO_MAGIC || hdr.payload_len > BANYAN_GPU_MAX_PAYLOAD) {
                BGPU_LOGE("Invalid GPU cmd header magic=0x%x len=%u", hdr.magic, hdr.payload_len);
                if (recv_fd >= 0) { close(recv_fd); recv_fd = -1; }
                break;
            }
            payload.resize(hdr.payload_len);
            if (hdr.payload_len > 0 && !recv_all_gpu(cfd, payload.data(), hdr.payload_len)) {
                if (recv_fd >= 0) { close(recv_fd); recv_fd = -1; }
                break;
            }
            out_payload.clear();

            const bool no_reply = (hdr.op & BANYAN_GPU_FLAG_NO_REPLY) != 0;
            const uint32_t op = hdr.op & ~BANYAN_GPU_FLAG_NO_REPLY;
            if (op != BGPU_OP_SHM_REGISTER && recv_fd >= 0) {
                close(recv_fd);
                recv_fd = -1;
            }

            GpuReplyHeader rep{};
            rep.magic = BANYAN_GPU_PROTO_MAGIC;
            rep.seq = hdr.seq;
            rep.status = 0;
            rep.result = 0;

            if (op == BGPU_OP_PING) {
                rep.result = BANYAN_GPU_PROTO_VERSION;
            } else if (op == BGPU_OP_SHM_REGISTER) {
                const uint32_t shm_id = hdr.args[0];
                const size_t sz = static_cast<size_t>(hdr.args[1]);
                if (shm_id == 0 || sz == 0 || sz > (128u * 1024u * 1024u) || recv_fd < 0) {
                    if (recv_fd >= 0) { close(recv_fd); recv_fd = -1; }
                    rep.status = -22;
                } else {
                    void* base = mmap(nullptr, sz, PROT_READ, MAP_SHARED, recv_fd, 0);
                    if (base == MAP_FAILED) {
                        close(recv_fd);
                        recv_fd = -1;
                        rep.status = -12;
                    } else {
                        auto old_it = shm_pool.find(shm_id);
                        if (old_it != shm_pool.end()) close_shm(old_it->second);
                        struct stat sst{};
                        uint64_t key = 0;
                        if (fstat(recv_fd, &sst) == 0) {
                            key = (static_cast<uint64_t>(sst.st_dev) << 32) ^ static_cast<uint64_t>(sst.st_ino);
                        }
                        shm_pool[shm_id] = ShmEntry{recv_fd, base, sz, key};
                        recv_fd = -1;
                        rep.result = shm_id;
                    }
                }
            } else if (op == BGPU_OP_SHM_UNREGISTER) {
                auto it = shm_pool.find(hdr.args[0]);
                if (it != shm_pool.end()) {
                    close_shm(it->second);
                    shm_pool.erase(it);
                }
            } else if (op == BGPU_OP_PROBE_CAPS) {
                GpuCapsPayload caps{};
                probe_vulkan_caps(caps);
#if defined(__ANDROID__)
                if (dpy == EGL_NO_DISPLAY) dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
                EGLint maj = 0, min = 0;
                if (dpy != EGL_NO_DISPLAY && eglInitialize(dpy, &maj, &min)) {
                    caps.egl_major = static_cast<uint32_t>(maj);
                    caps.egl_minor = static_cast<uint32_t>(min);
                    caps.gles_major = 2;
                    const char* v = eglQueryString(dpy, EGL_VENDOR);
                    if (v) std::strncpy(caps.vendor, v, sizeof(caps.vendor) - 1);
                    const char* r = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
                    if (r) std::strncpy(caps.renderer, r, sizeof(caps.renderer) - 1);
                }
#endif
                out_payload.resize(sizeof(caps));
                std::memcpy(out_payload.data(), &caps, sizeof(caps));
            }
#if defined(__ANDROID__)
            else if (op == BGPU_OP_EGL_INITIALIZE) {
                dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
                EGLint maj = 0, min = 0;
                if (dpy != EGL_NO_DISPLAY && eglInitialize(dpy, &maj, &min)) {
                    EGLint attribs[] = {
                        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
                        EGL_SURFACE_TYPE, EGL_WINDOW_BIT | EGL_PBUFFER_BIT,
                        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                        EGL_NONE,
                    };
                    EGLint ncfg = 0;
                    eglChooseConfig(dpy, attribs, &cfg, 1, &ncfg);
                    rep.result = (static_cast<uint32_t>(maj) << 16) | static_cast<uint32_t>(min);
                    BGPU_LOGI("EGL initialized %d.%d (ncfg=%d)", maj, min, ncfg);
                } else {
                    rep.status = -1;
                }
            } else if (op == BGPU_OP_EGL_CHOOSE_CONFIG) {
                EGLint attribs[] = {
                    EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
                    EGL_SURFACE_TYPE, EGL_WINDOW_BIT | EGL_PBUFFER_BIT,
                    EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                    EGL_NONE,
                };
                EGLint ncfg = 0;
                if (dpy != EGL_NO_DISPLAY && eglChooseConfig(dpy, attribs, &cfg, 1, &ncfg) && ncfg > 0) {
                    rep.result = 1;
                } else {
                    rep.status = -1;
                }
            } else if (op == BGPU_OP_EGL_CREATE_CONTEXT) {
                EGLint ver = hdr.args[0] >= 3 ? 3 : 2;
                EGLint cattr[] = {EGL_CONTEXT_CLIENT_VERSION, ver, EGL_NONE};
                EGLContext share = EGL_NO_CONTEXT;
                if (hdr.args[1] != 0 && ctxs.count(hdr.args[1])) {
                    share = ctxs[hdr.args[1]];
                } else {
                    std::lock_guard<std::mutex> slk(shared_tex_mu_);
                    if (root_share_ctx_ == EGL_NO_CONTEXT) {
                        EGLint rattr[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
                        root_share_ctx_ = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, rattr);
                    }
                    share = root_share_ctx_;
                }
                EGLContext ctx = eglCreateContext(dpy, cfg, share, cattr);
                if (ctx == EGL_NO_CONTEXT && ver == 3) {
                    cattr[1] = 2;
                    ctx = eglCreateContext(dpy, cfg, share, cattr);
                }
                if (ctx != EGL_NO_CONTEXT) {
                    const uint32_t id = next_id++;
                    ctxs[id] = ctx;
                    rep.result = id;
                    BGPU_LOGI("EGL context created id=%u (GLES %d)", id, cattr[1]);
                } else {
                    rep.status = -1;
                }
            } else if (op == BGPU_OP_EGL_CREATE_PBUFFER_SURFACE) {
                ClientSurf cs{};
                cs.is_window = false;
                cs.w = static_cast<int32_t>(hdr.args[0] ? hdr.args[0] : 1);
                cs.h = static_cast<int32_t>(hdr.args[1] ? hdr.args[1] : 1);
                if (ensure_pbuffer_surf(cs)) {
                    const uint32_t id = next_id++;
                    surfs[id] = cs;
                    rep.result = id;
                } else {
                    rep.status = -1;
                }
            } else if (op == BGPU_OP_EGL_CREATE_WINDOW_SURFACE) {
                ClientSurf cs{};
                cs.is_window = true;
                cs.is_primary_win = (hdr.args[2] == 1u);
                cs.w = static_cast<int32_t>(hdr.args[0] ? hdr.args[0] : default_w_.load());
                cs.h = static_cast<int32_t>(hdr.args[1] ? hdr.args[1] : default_h_.load());
                if (cs.is_primary_win) {
                    default_w_.store(cs.w);
                    default_h_.store(cs.h);
                }
                bool expected_hw = false;
                const bool bound = (cs.is_primary_win && !client_owns_hw_win &&
                                    hw_surface_active_.compare_exchange_strong(expected_hw, true) &&
                                    bind_client_window_surf(cs));
                if (cs.is_primary_win && !bound && !client_owns_hw_win && !cs.is_real_win) {
                    hw_surface_active_.store(false);
                }
                if (!bound) {
                    ensure_pbuffer_surf(cs);
                }
                if (cs.egl_surf != EGL_NO_SURFACE) {
                    const uint32_t id = next_id++;
                    surfs[id] = cs;
                    rep.result = id;
                } else {
                    rep.status = -1;
                }
            } else if (op == BGPU_OP_EGL_DESTROY_CONTEXT) {
                auto it = ctxs.find(hdr.args[0]);
                if (it != ctxs.end()) {
                    if (cur_ctx_id == hdr.args[0]) {
                        eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
                        cur_ctx_id = cur_draw_id = cur_read_id = 0;
                    }
                    eglDestroyContext(dpy, it->second);
                    ctxs.erase(it);
                }
            } else if (op == BGPU_OP_EGL_DESTROY_SURFACE) {
                auto it = surfs.find(hdr.args[0]);
                if (it != surfs.end()) {
                    if (cur_draw_id == hdr.args[0] || cur_read_id == hdr.args[0]) {
                        eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
                        cur_draw_id = cur_read_id = 0;
                    }
                    if (it->second.is_real_win) {
                        hw_surface_active_.store(false);
                        client_owns_hw_win = false;
                    }
                    if (it->second.egl_surf != EGL_NO_SURFACE) {
                        eglDestroySurface(dpy, it->second.egl_surf);
                    }
                    surfs.erase(it);
                }
            } else if (op == BGPU_OP_EGL_TERMINATE) {
                cleanup_flip();
                eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
                for (auto& [id, cs] : surfs) {
                    if (cs.egl_surf != EGL_NO_SURFACE) eglDestroySurface(dpy, cs.egl_surf);
                }
                for (auto& [id, cx] : ctxs) eglDestroyContext(dpy, cx);
                surfs.clear();
                ctxs.clear();
                if (client_owns_hw_win) {
                    hw_surface_active_.store(false);
                    client_owns_hw_win = false;
                }
                cur_ctx_id = cur_draw_id = cur_read_id = 0;
            } else if (op == BGPU_OP_EGL_QUERY_SURFACE) {
                auto it = surfs.find(hdr.args[0]);
                if (it != surfs.end()) {
                    const uint32_t attr = hdr.args[1];
                    if (attr == EGL_WIDTH) rep.result = static_cast<uint32_t>(it->second.w);
                    else if (attr == EGL_HEIGHT) rep.result = static_cast<uint32_t>(it->second.h);
                    else {
                        EGLint val = 0;
                        if (eglQuerySurface(dpy, it->second.egl_surf, static_cast<EGLint>(attr), &val)) {
                            rep.result = static_cast<uint32_t>(val);
                        } else {
                            rep.status = -1;
                        }
                    }
                } else {
                    rep.status = -1;
                }
            } else if (op == BGPU_OP_EGL_MAKE_CURRENT) {
                auto dit = surfs.find(hdr.args[0]);
                auto rit = surfs.find(hdr.args[1]);
                auto cit = ctxs.find(hdr.args[2]);
                if (dit != surfs.end() && dit->second.is_window && dit->second.is_real_win &&
                    dit->second.win_gen != win_gen_.load()) {
                    if (!bind_client_window_surf(dit->second)) ensure_pbuffer_surf(dit->second);
                }
                EGLSurface ds = (dit != surfs.end()) ? dit->second.egl_surf : EGL_NO_SURFACE;
                EGLSurface rs = (rit != surfs.end()) ? rit->second.egl_surf : EGL_NO_SURFACE;
                EGLContext cx = (cit != ctxs.end()) ? cit->second : EGL_NO_CONTEXT;
                if (eglMakeCurrent(dpy, ds, rs, cx) == EGL_TRUE) {
                    cur_draw_id = (ds != EGL_NO_SURFACE) ? hdr.args[0] : 0;
                    cur_read_id = (rs != EGL_NO_SURFACE) ? hdr.args[1] : 0;
                    cur_ctx_id = (cx != EGL_NO_CONTEXT) ? hdr.args[2] : 0;
                    rep.status = 0;
                } else {
                    BGPU_LOGE("eglMakeCurrent failed: 0x%x", eglGetError());
                    rep.status = -1;
                }
            } else if (op == BGPU_OP_EGL_SWAP_BUFFERS) {
                auto it = surfs.find(hdr.args[0]);
                if (it != surfs.end()) {
                    ClientSurf& cs = it->second;
                    bool swapped = false;
                    if (cs.is_window) {
                        if (cs.is_primary_win && (!cs.is_real_win || cs.win_gen != win_gen_.load())) {
                            if (bind_client_window_surf(cs) && cur_ctx_id && ctxs.count(cur_ctx_id)) {
                                eglMakeCurrent(dpy, cs.egl_surf, cs.egl_surf, ctxs[cur_ctx_id]);
                            }
                        }
                        if (cs.is_real_win && cs.egl_surf != EGL_NO_SURFACE) {
                            swapped = (eglSwapBuffers(dpy, cs.egl_surf) == EGL_TRUE);
                            if (swapped) {
                                ++swap_count;
                                if (swap_count <= 20 || (swap_count % 30u) == 0u) {
                                    BGPU_LOGI("Mali-G615 hardware frame #%u swapped (%dx%d) glErr=0x%x",
                                              swap_count, cs.w, cs.h, glGetError());
                                }
                            }
                        } else {
                            // Headless / backgrounded window: succeed cleanly without stalling guest.
                            glFlush();
                            swapped = true;
                        }
                    } else {
                        swapped = (eglSwapBuffers(dpy, cs.egl_surf) == EGL_TRUE);
                    }
                    rep.status = swapped ? 0 : -1;
                } else {
                    rep.status = -1;
                }
            } else if (op == BGPU_OP_GL_VIEWPORT) {
                glViewport(static_cast<GLint>(hdr.args[0]), static_cast<GLint>(hdr.args[1]),
                           static_cast<GLsizei>(hdr.args[2]), static_cast<GLsizei>(hdr.args[3]));
            } else if (op == BGPU_OP_GL_CLEAR_COLOR) {
                float c[4]{};
                std::memcpy(c, hdr.args, 16);
                glClearColor(c[0], c[1], c[2], c[3]);
            } else if (op == BGPU_OP_GL_CLEAR) {
                glClear(hdr.args[0]);
            } else if (op == BGPU_OP_GL_ENABLE) {
                glEnable(hdr.args[0]);
            } else if (op == BGPU_OP_GL_DISABLE) {
                glDisable(hdr.args[0]);
            } else if (op == BGPU_OP_GL_BLEND_FUNC) {
                glBlendFunc(hdr.args[0], hdr.args[1]);
            } else if (op == BGPU_OP_GL_BLEND_FUNC_SEPARATE) {
                glBlendFuncSeparate(hdr.args[0], hdr.args[1], hdr.args[2], hdr.args[3]);
            } else if (op == BGPU_OP_GL_BLEND_COLOR) {
                float c[4]{};
                std::memcpy(c, hdr.args, 16);
                glBlendColor(c[0], c[1], c[2], c[3]);
            } else if (op == BGPU_OP_GL_BLEND_EQUATION_SEPARATE) {
                glBlendEquationSeparate(hdr.args[0], hdr.args[1]);
            } else if (op == BGPU_OP_GL_COLOR_MASK) {
                glColorMask(static_cast<GLboolean>(hdr.args[0]), static_cast<GLboolean>(hdr.args[1]),
                            static_cast<GLboolean>(hdr.args[2]), static_cast<GLboolean>(hdr.args[3]));
            } else if (op == BGPU_OP_GL_DEPTH_MASK) {
                glDepthMask(static_cast<GLboolean>(hdr.args[0]));
            } else if (op == BGPU_OP_GL_DEPTH_FUNC) {
                glDepthFunc(hdr.args[0]);
            } else if (op == BGPU_OP_GL_CULL_FACE) {
                glCullFace(hdr.args[0]);
            } else if (op == BGPU_OP_GL_PIXEL_STOREI) {
                if (hdr.args[0] == GL_UNPACK_ALIGNMENT && hdr.args[1] >= 1 && hdr.args[1] <= 8) {
                    cur_unpack_align = static_cast<GLint>(hdr.args[1]);
                }
                glPixelStorei(hdr.args[0], static_cast<GLint>(hdr.args[1]));
            } else if (op == BGPU_OP_GL_SCISSOR) {
                glScissor(static_cast<GLint>(hdr.args[0]), static_cast<GLint>(hdr.args[1]),
                          static_cast<GLsizei>(hdr.args[2]), static_cast<GLsizei>(hdr.args[3]));
            } else if (op == BGPU_OP_GL_FLUSH) {
                glFlush();
            } else if (op == BGPU_OP_GL_FINISH) {
                glFinish();
            } else if (op == BGPU_OP_GL_GET_ERROR) {
                rep.result = static_cast<uint32_t>(glGetError());
            } else if (op == BGPU_OP_GL_GET_STRING) {
                const GLenum name = hdr.args[0];
                const char* s = "";
                if (name == GL_EXTENSIONS) {
                    s = "GL_OES_EGL_image GL_OES_depth24 GL_OES_packed_depth_stencil "
                        "GL_OES_rgb8_rgba8 GL_OES_texture_npot GL_EXT_texture_format_BGRA8888";
                } else {
                    const char* raw = reinterpret_cast<const char*>(glGetString(name));
                    if (raw) s = raw;
                }
                const size_t slen = std::strlen(s) + 1;
                out_payload.resize(slen);
                std::memcpy(out_payload.data(), s, slen);
            } else if (op == BGPU_OP_GL_GET_INTEGERV) {
                GLint vals[4]{0, 0, 0, 0};
                glGetIntegerv(hdr.args[0], vals);
                const uint32_t cnt = (hdr.args[1] >= 1 && hdr.args[1] <= 4) ? hdr.args[1] : 1u;
                out_payload.resize(cnt * 4u);
                std::memcpy(out_payload.data(), vals, cnt * 4u);
            } else if (op == BGPU_OP_GL_CREATE_SHADER) {
                rep.result = glCreateShader(hdr.args[0]);
            } else if (op == BGPU_OP_GL_DELETE_SHADER) {
                glDeleteShader(hdr.args[0]);
            } else if (op == BGPU_OP_GL_SHADER_SOURCE && !payload.empty()) {
                std::string s(reinterpret_cast<const char*>(payload.data()), payload.size());
                // Translate samplerExternalOES -> sampler2D cleanly if any legacy shader references it.
                for (size_t pos = 0; (pos = s.find("#extension GL_OES_EGL_image_external", pos)) != std::string::npos;) {
                    const size_t eol = s.find('\n', pos);
                    s.erase(pos, (eol == std::string::npos) ? s.size() - pos : (eol - pos + 1));
                }
                for (size_t pos = 0; (pos = s.find("samplerExternalOES", pos)) != std::string::npos;) {
                    s.replace(pos, 18, "sampler2D");
                    pos += 9;
                }
                const char* src = s.c_str();
                const GLint len = static_cast<GLint>(s.size());
                glShaderSource(hdr.args[0], 1, &src, &len);
            } else if (op == BGPU_OP_GL_COMPILE_SHADER) {
                glCompileShader(hdr.args[0]);
                GLint ok = 0;
                glGetShaderiv(hdr.args[0], GL_COMPILE_STATUS, &ok);
                rep.result = static_cast<uint32_t>(ok);
            } else if (op == BGPU_OP_GL_GET_SHADERIV) {
                GLint val = 0;
                glGetShaderiv(hdr.args[0], hdr.args[1], &val);
                rep.result = static_cast<uint32_t>(val);
            } else if (op == BGPU_OP_GL_GET_SHADER_INFO_LOG) {
                GLint len = 0;
                glGetShaderiv(hdr.args[0], GL_INFO_LOG_LENGTH, &len);
                if (len > 0 && len < 65536) {
                    out_payload.resize(static_cast<size_t>(len));
                    GLsizei out_len = 0;
                    glGetShaderInfoLog(hdr.args[0], len, &out_len, reinterpret_cast<char*>(out_payload.data()));
                    out_payload.resize(static_cast<size_t>(out_len) + 1u);
                    out_payload.back() = 0;
                }
            } else if (op == BGPU_OP_GL_GET_SHADER_SOURCE) {
                GLint len = 0;
                glGetShaderiv(hdr.args[0], GL_SHADER_SOURCE_LENGTH, &len);
                if (len > 0 && len < 65536) {
                    out_payload.resize(static_cast<size_t>(len));
                    GLsizei out_len = 0;
                    glGetShaderSource(hdr.args[0], len, &out_len, reinterpret_cast<char*>(out_payload.data()));
                    out_payload.resize(static_cast<size_t>(out_len) + 1u);
                    out_payload.back() = 0;
                }
            } else if (op == BGPU_OP_GL_CREATE_PROGRAM) {
                rep.result = glCreateProgram();
            } else if (op == BGPU_OP_GL_DELETE_PROGRAM) {
                glDeleteProgram(hdr.args[0]);
            } else if (op == BGPU_OP_GL_ATTACH_SHADER) {
                glAttachShader(hdr.args[0], hdr.args[1]);
            } else if (op == BGPU_OP_GL_DETACH_SHADER) {
                glDetachShader(hdr.args[0], hdr.args[1]);
            } else if (op == BGPU_OP_GL_BIND_ATTRIB_LOCATION && !payload.empty()) {
                std::string name(reinterpret_cast<const char*>(payload.data()), payload.size());
                glBindAttribLocation(hdr.args[0], hdr.args[1], name.c_str());
            } else if (op == BGPU_OP_GL_LINK_PROGRAM) {
                glLinkProgram(hdr.args[0]);
                GLint ok = 0;
                glGetProgramiv(hdr.args[0], GL_LINK_STATUS, &ok);
                rep.result = static_cast<uint32_t>(ok);
            } else if (op == BGPU_OP_GL_GET_PROGRAMIV) {
                GLint val = 0;
                glGetProgramiv(hdr.args[0], hdr.args[1], &val);
                rep.result = static_cast<uint32_t>(val);
            } else if (op == BGPU_OP_GL_GET_PROGRAM_INFO_LOG) {
                GLint len = 0;
                glGetProgramiv(hdr.args[0], GL_INFO_LOG_LENGTH, &len);
                if (len > 0 && len < 65536) {
                    out_payload.resize(static_cast<size_t>(len));
                    GLsizei out_len = 0;
                    glGetProgramInfoLog(hdr.args[0], len, &out_len, reinterpret_cast<char*>(out_payload.data()));
                    out_payload.resize(static_cast<size_t>(out_len) + 1u);
                    out_payload.back() = 0;
                }
            } else if (op == BGPU_OP_GL_USE_PROGRAM) {
                glUseProgram(hdr.args[0]);
            } else if (op == BGPU_OP_GL_GET_UNIFORM_LOCATION && !payload.empty()) {
                std::string name(reinterpret_cast<const char*>(payload.data()), payload.size());
                rep.result = static_cast<uint32_t>(glGetUniformLocation(hdr.args[0], name.c_str()));
            } else if (op == BGPU_OP_GL_GET_ATTRIB_LOCATION && !payload.empty()) {
                std::string name(reinterpret_cast<const char*>(payload.data()), payload.size());
                rep.result = static_cast<uint32_t>(glGetAttribLocation(hdr.args[0], name.c_str()));
            } else if (op == BGPU_OP_GL_UNIFORM1I) {
                glUniform1i(static_cast<GLint>(hdr.args[0]), static_cast<GLint>(hdr.args[1]));
            } else if (op == BGPU_OP_GL_UNIFORM1F) {
                float v = 0.f;
                std::memcpy(&v, &hdr.args[1], 4);
                glUniform1f(static_cast<GLint>(hdr.args[0]), v);
            } else if (op == BGPU_OP_GL_UNIFORM2F) {
                float v[2]{};
                std::memcpy(v, &hdr.args[1], 8);
                glUniform2f(static_cast<GLint>(hdr.args[0]), v[0], v[1]);
            } else if (op == BGPU_OP_GL_UNIFORM3F) {
                float v[3]{};
                std::memcpy(v, &hdr.args[1], 12);
                glUniform3f(static_cast<GLint>(hdr.args[0]), v[0], v[1], v[2]);
            } else if (op == BGPU_OP_GL_UNIFORM4F) {
                float v[4]{};
                std::memcpy(v, &hdr.args[1], 16);
                glUniform4f(static_cast<GLint>(hdr.args[0]), v[0], v[1], v[2], v[3]);
            } else if (op == BGPU_OP_GL_UNIFORM4FV && payload.size() >= hdr.args[1] * 16u) {
                glUniform4fv(static_cast<GLint>(hdr.args[0]), static_cast<GLsizei>(hdr.args[1]),
                             reinterpret_cast<const GLfloat*>(payload.data()));
            } else if (op == BGPU_OP_GL_UNIFORM1IV && payload.size() >= hdr.args[1] * 4u) {
                glUniform1iv(static_cast<GLint>(hdr.args[0]), static_cast<GLsizei>(hdr.args[1]),
                             reinterpret_cast<const GLint*>(payload.data()));
            } else if (op == BGPU_OP_GL_UNIFORM1FV && payload.size() >= hdr.args[1] * 4u) {
                glUniform1fv(static_cast<GLint>(hdr.args[0]), static_cast<GLsizei>(hdr.args[1]),
                             reinterpret_cast<const GLfloat*>(payload.data()));
            } else if (op == BGPU_OP_GL_UNIFORM_MATRIX4FV && payload.size() >= hdr.args[1] * 64u) {
                glUniformMatrix4fv(static_cast<GLint>(hdr.args[0]), static_cast<GLsizei>(hdr.args[1]),
                                   static_cast<GLboolean>(hdr.args[2]),
                                   reinterpret_cast<const GLfloat*>(payload.data()));
            } else if (op == BGPU_OP_GL_VERTEX_ATTRIB_4F) {
                float v[4]{};
                std::memcpy(v, &hdr.args[1], 16);
                glVertexAttrib4f(hdr.args[0], v[0], v[1], v[2], v[3]);
            } else if (op == BGPU_OP_GL_GEN_BUFFERS) {
                const uint32_t cnt = hdr.args[0] ? hdr.args[0] : 1u;
                std::vector<GLuint> ids(cnt, 0);
                glGenBuffers(static_cast<GLsizei>(cnt), ids.data());
                out_payload.resize(cnt * 4u);
                std::memcpy(out_payload.data(), ids.data(), cnt * 4u);
            } else if (op == BGPU_OP_GL_DELETE_BUFFERS && payload.size() >= 4u) {
                glDeleteBuffers(static_cast<GLsizei>(payload.size() / 4u),
                                reinterpret_cast<const GLuint*>(payload.data()));
            } else if (op == BGPU_OP_GL_BIND_BUFFER) {
                glBindBuffer(hdr.args[0], hdr.args[1]);
                if (hdr.args[0] == GL_ARRAY_BUFFER) cur_array_buf = hdr.args[1];
            } else if (op == BGPU_OP_GL_BUFFER_DATA) {
                const GLsizeiptr sz = static_cast<GLsizeiptr>(hdr.args[2]);
                if (sz < 0 || static_cast<size_t>(sz) > BANYAN_GPU_MAX_PAYLOAD) {
                    rep.status = -22;
                } else if (!payload.empty() && payload.size() != static_cast<size_t>(sz)) {
                    rep.status = -22;
                } else {
                    const void* data = payload.empty() ? nullptr : payload.data();
                    glBufferData(hdr.args[0], sz, data, hdr.args[1]);
                }
            } else if (op == BGPU_OP_GL_BUFFER_SUB_DATA) {
                glBufferSubData(hdr.args[0], static_cast<GLintptr>(hdr.args[1]),
                                static_cast<GLsizeiptr>(payload.size()), payload.data());
            } else if (op == BGPU_OP_GL_GEN_TEXTURES) {
                const uint32_t cnt = hdr.args[0] ? hdr.args[0] : 1u;
                std::vector<GLuint> ids(cnt, 0);
                glGenTextures(static_cast<GLsizei>(cnt), ids.data());
                out_payload.resize(cnt * 4u);
                std::memcpy(out_payload.data(), ids.data(), cnt * 4u);
            } else if (op == BGPU_OP_GL_DELETE_TEXTURES && payload.size() >= 4u) {
                glDeleteTextures(static_cast<GLsizei>(payload.size() / 4u),
                                 reinterpret_cast<const GLuint*>(payload.data()));
            } else if (op == BGPU_OP_GL_BIND_TEXTURE) {
                const GLenum tgt = (hdr.args[0] == 0x8D65u) ? GL_TEXTURE_2D : hdr.args[0];
                glBindTexture(tgt, hdr.args[1]);
            } else if (op == BGPU_OP_GL_TEX_PARAMETERI) {
                const GLenum tgt = (hdr.args[0] == 0x8D65u) ? GL_TEXTURE_2D : hdr.args[0];
                glTexParameteri(tgt, hdr.args[1], static_cast<GLint>(hdr.args[2]));
            } else if (op == BGPU_OP_GL_TEX_IMAGE_2D || op == BGPU_OP_GL_TEX_SUB_IMAGE_2D) {
                if (payload.size() < sizeof(GpuTexHeader)) {
                    rep.status = -22;
                } else {
                    GpuTexHeader th{};
                    std::memcpy(&th, payload.data(), sizeof(th));
                    const size_t provided = payload.size() - sizeof(th);
                    size_t bpp = 4;
                    if (th.type == GL_UNSIGNED_SHORT_5_6_5 || th.type == GL_UNSIGNED_SHORT_4_4_4_4 ||
                        th.type == GL_UNSIGNED_SHORT_5_5_5_1) {
                        bpp = 2;
                    } else if (th.format == GL_ALPHA || th.format == GL_LUMINANCE) {
                        bpp = 1;
                    } else if (th.format == GL_LUMINANCE_ALPHA) {
                        bpp = 2;
                    } else if (th.format == GL_RGB) {
                        bpp = 3;
                    } else if (th.format != GL_RGBA) {
                        bpp = 0;
                    }
                    const int32_t xoffset = (op == BGPU_OP_GL_TEX_SUB_IMAGE_2D) ? th.internal_format : 0;
                    bool ok = bpp != 0 && th.width > 0 && th.height > 0 &&
                              th.width <= 8192 && th.height <= 8192 && th.level >= 0 &&
                              xoffset >= 0 && th.yoffset >= 0;
                    size_t needed = 0;
                    if (ok) {
                        const GLint align = (cur_unpack_align >= 1 && cur_unpack_align <= 8) ? cur_unpack_align : 4;
                        const size_t row = static_cast<size_t>(th.width) * bpp;
                        const size_t padded = (row + align - 1u) / align * align;
                        needed = static_cast<size_t>(th.height - 1) * padded + row;
                        if (op == BGPU_OP_GL_TEX_SUB_IMAGE_2D) ok = provided >= needed;
                        else ok = provided == 0 || provided >= needed;
                    }
                    if (!ok) {
                        rep.status = -22;
                    } else {
                        const GLenum tgt = (th.target == 0x8D65u) ? GL_TEXTURE_2D : th.target;
                        const uint8_t* px = (provided > 0) ? (payload.data() + sizeof(th)) : nullptr;
                        if (op == BGPU_OP_GL_TEX_IMAGE_2D) {
                            glTexImage2D(tgt, th.level, th.internal_format, th.width, th.height, 0,
                                         th.format, th.type, px);
                        } else {
                            glTexSubImage2D(tgt, th.level, xoffset, th.yoffset,
                                            th.width, th.height, th.format, th.type, px);
                        }
                    }
                }
            } else if (op == BGPU_OP_GL_TEX_IMAGE_SHM) {
                const uint32_t shm_id = hdr.args[0];
                const size_t byte_off = static_cast<size_t>(hdr.args[1]);
                const uint32_t stride_px = hdr.args[2];
                const uint32_t flags = hdr.args[3];
                const bool swap_rb = (flags & 1u) != 0;
                const bool force_opaque = (flags & 2u) != 0;
                auto sit = shm_pool.find(shm_id);
                if (sit == shm_pool.end() || payload.size() < sizeof(GpuTexHeader)) {
                    rep.status = -22;
                } else {
                    GpuTexHeader th{};
                    std::memcpy(&th, payload.data(), sizeof(th));
                    size_t bpp = 4;
                    if (th.type == GL_UNSIGNED_SHORT_5_6_5 || th.type == GL_UNSIGNED_SHORT_4_4_4_4 ||
                        th.type == GL_UNSIGNED_SHORT_5_5_5_1) {
                        bpp = 2;
                    } else if (th.format == GL_ALPHA || th.format == GL_LUMINANCE) {
                        bpp = 1;
                    } else if (th.format == GL_LUMINANCE_ALPHA) {
                        bpp = 2;
                    } else if (th.format == GL_RGB) {
                        bpp = 3;
                    } else if (th.format != GL_RGBA) {
                        bpp = 0;
                    }
                    const int32_t w = th.width;
                    const int32_t h = th.height;
                    const uint32_t eff_stride = (stride_px > 0) ? stride_px : static_cast<uint32_t>(w);
                    if (bpp == 0 || w <= 0 || h <= 0 || w > 8192 || h > 8192 ||
                        eff_stride < static_cast<uint32_t>(w)) {
                        rep.status = -22;
                    } else {
                        const size_t src_stride_bytes = static_cast<size_t>(eff_stride) * bpp;
                        const size_t needed = static_cast<size_t>(h) * src_stride_bytes;
                        if (byte_off > sit->second.size || needed > sit->second.size - byte_off) {
                            rep.status = -22;
                        } else {
                            const uint8_t* src = static_cast<const uint8_t*>(sit->second.base) + byte_off;
                            const GLenum tgt = (th.target == 0x8D65u) ? GL_TEXTURE_2D : th.target;
                            // Zero-copy Mali-G615 fast path: if an app published this memfd inode via
                            // BGPU_OP_EGL_PUBLISH_SHM_SURF, copy GPU-to-GPU straight from the shared texture.
                            GLuint shared_tex = 0;
                            int32_t stw = 0, sth = 0;
                            if (sit->second.dev_ino != 0) {
                                std::lock_guard<std::mutex> slk(shared_tex_mu_);
                                auto git = shared_gpu_tex_.find(sit->second.dev_ino);
                                if (git != shared_gpu_tex_.end() && git->second.tex != 0) {
                                    shared_tex = git->second.tex;
                                    stw = git->second.w;
                                    sth = git->second.h;
                                }
                            }
                            if (shared_tex != 0 && stw == w && sth == h) {
                                GLint prev_fb = 0;
                                glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fb);
                                GLuint tmp_fb = 0;
                                glGenFramebuffers(1, &tmp_fb);
                                glBindFramebuffer(GL_FRAMEBUFFER, tmp_fb);
                                glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, shared_tex, 0);
                                if (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
                                    glCopyTexImage2D(tgt, th.level, GL_RGBA, 0, 0, w, h, 0);
                                }
                                glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prev_fb));
                                glDeleteFramebuffers(1, &tmp_fb);
                            } else if (eff_stride == static_cast<uint32_t>(w) && !swap_rb && !force_opaque) {
                                // Fast path: Mali-G615 reads directly from guest memfd pages — zero memcpy!
                                glTexImage2D(tgt, th.level, th.internal_format, w, h, 0,
                                             th.format, th.type, src);
                            } else {
                                const size_t row_bytes = static_cast<size_t>(w) * bpp;
                                shm_scratch.resize(row_bytes * static_cast<size_t>(h));
                                uint8_t* dst = shm_scratch.data();
                                for (int32_t y = 0; y < h; ++y) {
                                    const uint8_t* srow = src + static_cast<size_t>(y) * src_stride_bytes;
                                    uint8_t* drow = dst + static_cast<size_t>(y) * row_bytes;
                                    if (swap_rb && bpp == 4u) {
                                        for (int32_t x = 0; x < w; ++x) {
                                            drow[x * 4 + 0] = srow[x * 4 + 2];
                                            drow[x * 4 + 1] = srow[x * 4 + 1];
                                            drow[x * 4 + 2] = srow[x * 4 + 0];
                                            drow[x * 4 + 3] = srow[x * 4 + 3];
                                        }
                                    } else if (force_opaque && bpp == 4u) {
                                        for (int32_t x = 0; x < w; ++x) {
                                            drow[x * 4 + 0] = srow[x * 4 + 0];
                                            drow[x * 4 + 1] = srow[x * 4 + 1];
                                            drow[x * 4 + 2] = srow[x * 4 + 2];
                                            drow[x * 4 + 3] = 0xFF;
                                        }
                                    } else {
                                        std::memcpy(drow, srow, row_bytes);
                                    }
                                }
                                glTexImage2D(tgt, th.level, th.internal_format, w, h, 0,
                                             th.format, th.type, dst);
                            }
                        }
                    }
                }
            } else if (op == BGPU_OP_EGL_PUBLISH_SHM_SURF) {
                const uint32_t shm_id = hdr.args[0];
                const int32_t w = static_cast<int32_t>(hdr.args[1]);
                const int32_t h = static_cast<int32_t>(hdr.args[2]);
                auto sit = shm_pool.find(shm_id);
                if (sit == shm_pool.end() || sit->second.dev_ino == 0 || w <= 0 || h <= 0 || w > 4096 || h > 4096) {
                    rep.status = -22;
                } else {
                    GLint prev_tex = 0, prev_fb = 0, prev_prog = 0, prev_vp[4] = {0, 0, 0, 0};
                    GLint prev_abuf = 0, prev_act = 0;
                    GLboolean prev_blend = glIsEnabled(GL_BLEND);
                    GLboolean prev_scissor = glIsEnabled(GL_SCISSOR_TEST);
                    GLboolean prev_depth = glIsEnabled(GL_DEPTH_TEST);
                    GLboolean prev_cull = glIsEnabled(GL_CULL_FACE);
                    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev_tex);
                    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fb);
                    glGetIntegerv(GL_CURRENT_PROGRAM, &prev_prog);
                    glGetIntegerv(GL_VIEWPORT, prev_vp);
                    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prev_abuf);
                    glGetIntegerv(GL_ACTIVE_TEXTURE, &prev_act);
                    GLuint tex = 0;
                    int32_t tw = 0, th = 0;
                    {
                        std::lock_guard<std::mutex> slk(shared_tex_mu_);
                        if (shared_gpu_tex_.size() >= 64u && shared_gpu_tex_.find(sit->second.dev_ino) == shared_gpu_tex_.end()) {
                            auto oldest = shared_gpu_tex_.begin();
                            if (oldest->second.tex != 0) glDeleteTextures(1, &oldest->second.tex);
                            shared_gpu_tex_.erase(oldest);
                        }
                        auto& entry = shared_gpu_tex_[sit->second.dev_ino];
                        if (entry.tex == 0) {
                            glGenTextures(1, &entry.tex);
                            glBindTexture(GL_TEXTURE_2D, entry.tex);
                            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                        }
                        tex = entry.tex;
                        tw = entry.w;
                        th = entry.h;
                        entry.w = w;
                        entry.h = h;
                    }
                    // Copy app backbuffer GPU-to-GPU + 1-quad Y-flip on Mali-G615 (GL bottom-left -> Android top-left).
                    glActiveTexture(GL_TEXTURE0);
                    glBindFramebuffer(GL_FRAMEBUFFER, 0);
                    if (ensure_flip_prog()) {
                        glBindTexture(GL_TEXTURE_2D, flip_res.raw_tex);
                        if (flip_res.raw_w == w && flip_res.raw_h == h) {
                            glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, w, h);
                        } else {
                            glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 0, 0, w, h, 0);
                            flip_res.raw_w = w;
                            flip_res.raw_h = h;
                        }
                        glBindTexture(GL_TEXTURE_2D, tex);
                        if (tw != w || th != h) {
                            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
                        }
                        glBindFramebuffer(GL_FRAMEBUFFER, flip_res.fbo);
                        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
                        glViewport(0, 0, w, h);
                        glDisable(GL_BLEND);
                        glDisable(GL_SCISSOR_TEST);
                        glDisable(GL_DEPTH_TEST);
                        glDisable(GL_CULL_FACE);
                        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                        glUseProgram(flip_res.prog);
                        glUniform1i(flip_res.tex_loc, 0);
                        glBindTexture(GL_TEXTURE_2D, flip_res.raw_tex);
                        glBindBuffer(GL_ARRAY_BUFFER, 0);
                        static const GLfloat kPos[8] = {-1.f, -1.f, 1.f, -1.f, -1.f, 1.f, 1.f, 1.f};
                        // Inverted V flips OpenGL bottom-left origin to Android top-left row order.
                        static const GLfloat kUv[8]  = { 0.f,  1.f, 1.f,  1.f,  0.f, 0.f, 1.f, 0.f};
                        glEnableVertexAttribArray(static_cast<GLuint>(flip_res.pos_loc));
                        glEnableVertexAttribArray(static_cast<GLuint>(flip_res.uv_loc));
                        glVertexAttribPointer(static_cast<GLuint>(flip_res.pos_loc), 2, GL_FLOAT, GL_FALSE, 0, kPos);
                        glVertexAttribPointer(static_cast<GLuint>(flip_res.uv_loc), 2, GL_FLOAT, GL_FALSE, 0, kUv);
                        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                        glDisableVertexAttribArray(static_cast<GLuint>(flip_res.pos_loc));
                        glDisableVertexAttribArray(static_cast<GLuint>(flip_res.uv_loc));
                        if (prev_blend) glEnable(GL_BLEND);
                        if (prev_scissor) glEnable(GL_SCISSOR_TEST);
                        if (prev_depth) glEnable(GL_DEPTH_TEST);
                        if (prev_cull) glEnable(GL_CULL_FACE);
                    } else {
                        glBindTexture(GL_TEXTURE_2D, tex);
                        if (tw == w && th == h) glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, w, h);
                        else glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 0, 0, w, h, 0);
                    }
                    glFlush();
                    static std::atomic<uint32_t> s_pub_log{0};
                    const uint32_t pn = ++s_pub_log;
                    if (pn <= 5 || (pn % 60u) == 0u) {
                        BGPU_LOGI("GPU-to-GPU PUBLISH_SHM_SURF #%u (%dx%d tex=%u, Y-flipped, 0 CPU copy)", pn, w, h, tex);
                    }
                    glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(prev_abuf));
                    glUseProgram(static_cast<GLuint>(prev_prog));
                    glViewport(prev_vp[0], prev_vp[1], prev_vp[2], prev_vp[3]);
                    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prev_tex));
                    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prev_fb));
                    glActiveTexture(static_cast<GLenum>(prev_act));
                    rep.status = 0;
                }
            } else if (op == BGPU_OP_GL_GEN_FRAMEBUFFERS) {
                const uint32_t cnt = hdr.args[0] ? hdr.args[0] : 1u;
                std::vector<GLuint> ids(cnt, 0);
                glGenFramebuffers(static_cast<GLsizei>(cnt), ids.data());
                out_payload.resize(cnt * 4u);
                std::memcpy(out_payload.data(), ids.data(), cnt * 4u);
            } else if (op == BGPU_OP_GL_DELETE_FRAMEBUFFERS && payload.size() >= 4u) {
                glDeleteFramebuffers(static_cast<GLsizei>(payload.size() / 4u),
                                     reinterpret_cast<const GLuint*>(payload.data()));
            } else if (op == BGPU_OP_GL_BIND_FRAMEBUFFER) {
                glBindFramebuffer(hdr.args[0], hdr.args[1]);
            } else if (op == BGPU_OP_GL_FRAMEBUFFER_TEXTURE_2D) {
                glFramebufferTexture2D(hdr.args[0], hdr.args[1], hdr.args[2], hdr.args[3], static_cast<GLint>(hdr.args[4]));
            } else if (op == BGPU_OP_GL_CHECK_FRAMEBUFFER_STATUS) {
                rep.result = glCheckFramebufferStatus(hdr.args[0]);
            } else if (op == BGPU_OP_GL_ACTIVE_TEXTURE) {
                glActiveTexture(hdr.args[0]);
            } else if (op == BGPU_OP_GL_ENABLE_VERTEX_ATTRIB_ARRAY) {
                glEnableVertexAttribArray(hdr.args[0]);
            } else if (op == BGPU_OP_GL_DISABLE_VERTEX_ATTRIB_ARRAY) {
                glDisableVertexAttribArray(hdr.args[0]);
            } else if (op == BGPU_OP_GL_VERTEX_ATTRIB_POINTER) {
                glVertexAttribPointer(hdr.args[0], static_cast<GLint>(hdr.args[1]), hdr.args[2],
                                      static_cast<GLboolean>(hdr.args[3]), static_cast<GLsizei>(hdr.args[4]),
                                      reinterpret_cast<const void*>(static_cast<uintptr_t>(hdr.args[5])));
            } else if (op == BGPU_OP_GL_DRAW_ARRAYS) {
                const uint32_t attrib_count = hdr.args[3];
                if (attrib_count > 0 && !payload.empty()) {
                    if (apply_draw_attribs(payload.data(), payload.size(), attrib_count, 0, nullptr)) {
                        glDrawArrays(hdr.args[0], static_cast<GLint>(hdr.args[1]), static_cast<GLsizei>(hdr.args[2]));
                    }
                    glBindBuffer(GL_ARRAY_BUFFER, cur_array_buf);
                } else {
                    glDrawArrays(hdr.args[0], static_cast<GLint>(hdr.args[1]), static_cast<GLsizei>(hdr.args[2]));
                }
            } else if (op == BGPU_OP_GL_DRAW_ELEMENTS) {
                const uint32_t attrib_count = hdr.args[3];
                const uint32_t idx_bytes = hdr.args[4];
                const void* idx_ptr = reinterpret_cast<const void*>(static_cast<uintptr_t>(hdr.args[5]));
                if (!payload.empty()) {
                    const void* inline_idx = nullptr;
                    if (apply_draw_attribs(payload.data(), payload.size(), attrib_count, idx_bytes, &inline_idx)) {
                        glDrawElements(hdr.args[0], static_cast<GLsizei>(hdr.args[1]), hdr.args[2],
                                       idx_bytes > 0 ? inline_idx : idx_ptr);
                    }
                    glBindBuffer(GL_ARRAY_BUFFER, cur_array_buf);
                } else {
                    glDrawElements(hdr.args[0], static_cast<GLsizei>(hdr.args[1]), hdr.args[2], idx_ptr);
                }
            } else if (op == BGPU_OP_GL_READ_PIXELS) {
                const uint32_t w = hdr.args[2], h = hdr.args[3];
                const GLenum fmt = hdr.args[4] ? hdr.args[4] : GL_RGBA;
                const GLenum typ = hdr.args[5] ? hdr.args[5] : GL_UNSIGNED_BYTE;
                const size_t bpp = (fmt == GL_RGB && typ == GL_UNSIGNED_SHORT_5_6_5) ? 2u :
                                   (fmt == GL_RGB && typ == GL_UNSIGNED_BYTE) ? 3u : 4u;
                const size_t bytes = static_cast<size_t>(w) * static_cast<size_t>(h) * bpp;
                if (bytes <= BANYAN_GPU_MAX_PAYLOAD) {
                    out_payload.resize(bytes);
                    glReadPixels(static_cast<GLint>(hdr.args[0]), static_cast<GLint>(hdr.args[1]),
                                 static_cast<GLsizei>(w), static_cast<GLsizei>(h),
                                 fmt, typ, out_payload.data());
                } else {
                    rep.status = -1;
                }
            } else if (op == BGPU_OP_PRESENT_RGBA_FRAME) {
                const uint32_t w = hdr.args[0], h = hdr.args[1];
                if (payload.size() == static_cast<size_t>(w) * static_cast<size_t>(h) * 4u) {
                    rep.status = present_rgba_on_gpu(payload.data(), w, h) ? 0 : -1;
                } else {
                    rep.status = -1;
                }
            } else if (op == BGPU_OP_GL_STENCIL_FUNC) {
                glStencilFunc(hdr.args[0], static_cast<GLint>(hdr.args[1]), hdr.args[2]);
            } else if (op == BGPU_OP_GL_STENCIL_OP) {
                glStencilOp(hdr.args[0], hdr.args[1], hdr.args[2]);
            } else if (op == BGPU_OP_GL_CLEAR_STENCIL) {
                glClearStencil(static_cast<GLint>(hdr.args[0]));
            } else if (op == BGPU_OP_GL_BLEND_EQUATION) {
                glBlendEquation(hdr.args[0]);
            } else if (op == BGPU_OP_GL_GENERATE_MIPMAP) {
                glGenerateMipmap(hdr.args[0]);
            } else if (op == BGPU_OP_GL_COPY_TEX_SUB_IMAGE_2D) {
                glCopyTexSubImage2D(hdr.args[0], static_cast<GLint>(hdr.args[1]),
                                    static_cast<GLint>(hdr.args[2]), static_cast<GLint>(hdr.args[3]),
                                    static_cast<GLint>(hdr.args[4] & 0xFFFFu), static_cast<GLint>(hdr.args[4] >> 16),
                                    static_cast<GLsizei>(hdr.args[5] & 0xFFFFu), static_cast<GLsizei>(hdr.args[5] >> 16));
            } else if (op == BGPU_OP_GL_IS_ENABLED) {
                rep.result = glIsEnabled(hdr.args[0]) ? 1u : 0u;
            } else if (op == BGPU_OP_GL_GEN_RENDERBUFFERS) {
                const uint32_t cnt = hdr.args[0] ? hdr.args[0] : 1u;
                std::vector<GLuint> ids(cnt, 0);
                glGenRenderbuffers(static_cast<GLsizei>(cnt), ids.data());
                out_payload.resize(cnt * 4u);
                std::memcpy(out_payload.data(), ids.data(), cnt * 4u);
            } else if (op == BGPU_OP_GL_DELETE_RENDERBUFFERS && payload.size() >= 4u) {
                glDeleteRenderbuffers(static_cast<GLsizei>(payload.size() / 4u),
                                      reinterpret_cast<const GLuint*>(payload.data()));
            } else if (op == BGPU_OP_GL_BIND_RENDERBUFFER) {
                glBindRenderbuffer(hdr.args[0], hdr.args[1]);
            } else if (op == BGPU_OP_GL_RENDERBUFFER_STORAGE) {
                glRenderbufferStorage(hdr.args[0], hdr.args[1],
                                      static_cast<GLsizei>(hdr.args[2]), static_cast<GLsizei>(hdr.args[3]));
            } else if (op == BGPU_OP_GL_FRAMEBUFFER_RENDERBUFFER) {
                glFramebufferRenderbuffer(hdr.args[0], hdr.args[1], hdr.args[2], hdr.args[3]);
            }
#endif
            else {
                rep.status = -38;  // -ENOSYS
            }

            if (!no_reply) {
                rep.payload_len = static_cast<uint32_t>(out_payload.size());
                if (!send_all_gpu(cfd, &rep, sizeof(rep))) break;
                if (!out_payload.empty() && !send_all_gpu(cfd, out_payload.data(), out_payload.size())) break;
            }
        }
#if defined(__ANDROID__)
        if (dpy != EGL_NO_DISPLAY) {
            eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            for (auto& [id, cx] : ctxs) eglDestroyContext(dpy, cx);
            for (auto& [id, cs] : surfs) {
                if (cs.egl_surf != EGL_NO_SURFACE) eglDestroySurface(dpy, cs.egl_surf);
            }
        }
        if (client_owns_hw_win) hw_surface_active_.store(false);
#endif
        if (recv_fd >= 0) close(recv_fd);
        for (auto& [id, se] : shm_pool) close_shm(se);
        shm_pool.clear();
        BGPU_LOGI("GPU client disconnected (fd=%d)", cfd);
        close(cfd);
    }

#if defined(__ANDROID__)
    bool ensure_presenter_egl_locked() {
        if (!native_win_) return false;
        const int32_t nw = ANativeWindow_getWidth(native_win_);
        const int32_t nh = ANativeWindow_getHeight(native_win_);
        if (pres_dpy_ != EGL_NO_DISPLAY && pres_surf_ != EGL_NO_SURFACE && pres_ctx_ != EGL_NO_CONTEXT) {
            eglMakeCurrent(pres_dpy_, pres_surf_, pres_surf_, pres_ctx_);
            pres_w_ = nw > 0 ? nw : pres_w_;
            pres_h_ = nh > 0 ? nh : pres_h_;
            if (eglGetCurrentContext() != pres_ctx_ || eglGetCurrentSurface(EGL_DRAW) != pres_surf_) {
                if (!eglMakeCurrent(pres_dpy_, pres_surf_, pres_surf_, pres_ctx_)) {
                    destroy_presenter_egl_locked();
                    return false;
                }
            }
            EGLint sw = 0, sh = 0;
            if (eglQuerySurface(pres_dpy_, pres_surf_, EGL_WIDTH, &sw) && sw > 0) pres_w_ = sw;
            if (eglQuerySurface(pres_dpy_, pres_surf_, EGL_HEIGHT, &sh) && sh > 0) pres_h_ = sh;
            return true;
        }
        pres_dpy_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        EGLint maj = 0, min = 0;
        if (pres_dpy_ == EGL_NO_DISPLAY || !eglInitialize(pres_dpy_, &maj, &min)) return false;
        EGLint attr[] = {
            EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
            EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
            EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
            EGL_NONE,
        };
        EGLConfig cfg{};
        EGLint ncfg = 0;
        if (!eglChooseConfig(pres_dpy_, attr, &cfg, 1, &ncfg) || ncfg == 0) return false;
        pres_surf_ = eglCreateWindowSurface(pres_dpy_, cfg, native_win_, nullptr);
        EGLint cattr[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
        pres_ctx_ = eglCreateContext(pres_dpy_, cfg, EGL_NO_CONTEXT, cattr);
        if (pres_surf_ == EGL_NO_SURFACE || pres_ctx_ == EGL_NO_CONTEXT) {
            destroy_presenter_egl_locked();
            return false;
        }
        if (!eglMakeCurrent(pres_dpy_, pres_surf_, pres_surf_, pres_ctx_)) {
            destroy_presenter_egl_locked();
            return false;
        }
        static const char* kVs =
            "attribute vec2 aPos; attribute vec2 aUv; varying vec2 vUv;"
            "void main(){ vUv = aUv; gl_Position = vec4(aPos, 0.0, 1.0); }";
        static const char* kFs =
            "precision mediump float; varying vec2 vUv; uniform sampler2D uTex;"
            "void main(){ vec4 c = texture2D(uTex, vUv); gl_FragColor = vec4(c.rgb, 1.0); }";
        auto compile = [](GLenum type, const char* src) -> GLuint {
            GLuint sh = glCreateShader(type);
            glShaderSource(sh, 1, &src, nullptr);
            glCompileShader(sh);
            return sh;
        };
        GLuint vs = compile(GL_VERTEX_SHADER, kVs);
        GLuint fs = compile(GL_FRAGMENT_SHADER, kFs);
        pres_prog_ = glCreateProgram();
        glAttachShader(pres_prog_, vs);
        glAttachShader(pres_prog_, fs);
        glBindAttribLocation(pres_prog_, 0, "aPos");
        glBindAttribLocation(pres_prog_, 1, "aUv");
        glLinkProgram(pres_prog_);
        glDeleteShader(vs);
        glDeleteShader(fs);
        pres_sampler_ = glGetUniformLocation(pres_prog_, "uTex");
        glGenTextures(1, &pres_tex_);
        glBindTexture(GL_TEXTURE_2D, pres_tex_);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        pres_w_ = nw > 0 ? nw : 1080;
        pres_h_ = nh > 0 ? nh : 1920;
        pres_tex_w_ = pres_tex_h_ = 0;
        return true;
    }

    void destroy_presenter_egl_locked() {
        if (pres_dpy_ != EGL_NO_DISPLAY) {
            eglMakeCurrent(pres_dpy_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            if (pres_tex_) { glDeleteTextures(1, &pres_tex_); pres_tex_ = 0; }
            if (pres_prog_) { glDeleteProgram(pres_prog_); pres_prog_ = 0; }
            if (pres_surf_ != EGL_NO_SURFACE) { eglDestroySurface(pres_dpy_, pres_surf_); pres_surf_ = EGL_NO_SURFACE; }
            if (pres_ctx_ != EGL_NO_CONTEXT) { eglDestroyContext(pres_dpy_, pres_ctx_); pres_ctx_ = EGL_NO_CONTEXT; }
        }
        pres_tex_w_ = pres_tex_h_ = 0;
        last_frame_hash_ = 0;
    }

    std::mutex win_mu_;
    ANativeWindow* native_win_ = nullptr;
    std::atomic<uint32_t> win_gen_{1};
    std::atomic<int32_t> default_w_{720};
    std::atomic<int32_t> default_h_{1280};
    EGLDisplay pres_dpy_ = EGL_NO_DISPLAY;
    EGLSurface pres_surf_ = EGL_NO_SURFACE;
    EGLContext pres_ctx_ = EGL_NO_CONTEXT;
    GLuint pres_prog_ = 0;
    GLuint pres_tex_ = 0;
    GLint pres_sampler_ = -1;
    int32_t pres_w_ = 0, pres_h_ = 0;
    uint32_t pres_tex_w_ = 0, pres_tex_h_ = 0;
    uint64_t last_frame_hash_ = 0;
#endif

    std::mutex shared_tex_mu_;
    EGLContext root_share_ctx_ = EGL_NO_CONTEXT;
    std::unordered_map<uint64_t, SharedGpuTex> shared_gpu_tex_;
    std::atomic<bool> hw_surface_active_{false};
    std::atomic<int> srv_fd_{-1};
    std::atomic<bool> stop_flag_{false};
    std::thread worker_;
    std::mutex client_threads_mu_;
    std::vector<std::thread> client_threads_;
};

}  // namespace banyan::gpu

#endif  // BANYAN_GPU_SERVER_H
