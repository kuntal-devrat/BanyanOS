#include "../utils/vine_log.h"
#include "presenter.h"
#include "pixel_convert.h"

#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <cstdio>
#include <vector>

namespace vine::display {

namespace {

// One textured quad covering the whole surface. The guest frame is stretched to the view, the same as the software path.
constexpr const char* kVertexShader =
    "attribute vec2 a_pos;\n"
    "attribute vec2 a_uv;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
    "    v_uv = a_uv;\n"
    "}\n";

// Alpha is forced to 1 so a guest that leaves it at 0 cannot make the view transparent
constexpr const char* kFragmentShader =
    "precision mediump float;\n"
    "varying vec2 v_uv;\n"
    "uniform sampler2D u_tex;\n"
    "void main() {\n"
    "    gl_FragColor = vec4(texture2D(u_tex, v_uv).rgb, 1.0);\n"
    "}\n";

// x, y, u, v. Row 0 of the guest frame is the top of the picture, so v runs downwards
constexpr GLsizei kQuadStride = 4 * sizeof(GLfloat);
constexpr GLfloat kQuad[] = {
    -1.f, -1.f, 0.f, 1.f,
    1.f,  -1.f, 1.f, 1.f,
    -1.f, 1.f,  0.f, 0.f,
    1.f,  1.f,  1.f, 0.f,
};

class GlesPresenter final : public Presenter {
public:
    ~GlesPresenter() override { detach(); }

    PresenterKind kind() const override { return PresenterKind::Gles; }

    bool attach(ANativeWindow* window, std::string* error) override {
        detach();
        auto fail = [&](const char* what) {
            if (error) *error = std::string(what) + " (egl error 0x" + hex(eglGetError()) + ")";
            detach();
            return false;
        };

        display_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (display_ == EGL_NO_DISPLAY) return fail("no EGL display");
        EGLint egl_major = 0, egl_minor = 0;
        if (!eglInitialize(display_, &egl_major, &egl_minor)) return fail("eglInitialize failed");

        const EGLint config_attribs[] = {
            EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
            EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
            EGL_RED_SIZE, 8,
            EGL_GREEN_SIZE, 8,
            EGL_BLUE_SIZE, 8,
            EGL_NONE,
        };
        EGLConfig config = nullptr;
        EGLint config_count = 0;
        if (!eglChooseConfig(display_, config_attribs, &config, 1, &config_count) || config_count < 1) {
            return fail("no RGB888 ES2 config");
        }

        EGLint visual = 0;
        if (eglGetConfigAttrib(display_, config, EGL_NATIVE_VISUAL_ID, &visual)) {
            ANativeWindow_setBuffersGeometry(window, 0, 0, visual);
        }
        surface_ = eglCreateWindowSurface(display_, config, window, nullptr);
        if (surface_ == EGL_NO_SURFACE) return fail("eglCreateWindowSurface failed");

        const EGLint context_attribs[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
        context_ = eglCreateContext(display_, config, EGL_NO_CONTEXT, context_attribs);
        if (context_ == EGL_NO_CONTEXT) return fail("eglCreateContext failed");
        if (!eglMakeCurrent(display_, surface_, surface_, context_)) return fail("eglMakeCurrent failed");

        // Pacing comes from the Choreographer, a swap interval of 1 would only add a second wait
        eglSwapInterval(display_, 0);

        if (!build_pipeline(error)) {
            detach();
            return false;
        }

        VINE_LOGI("display: OpenGL ES presenter ready (EGL %d.%d, %s)", egl_major, egl_minor,
                  reinterpret_cast<const char*>(glGetString(GL_RENDERER)));
        return true;
    }

    void detach() override {
        if (display_ != EGL_NO_DISPLAY && context_ != EGL_NO_CONTEXT && surface_ != EGL_NO_SURFACE) {
            if (eglMakeCurrent(display_, surface_, surface_, context_)) {
                if (texture_) glDeleteTextures(1, &texture_);
                if (program_) glDeleteProgram(program_);
                if (quad_vbo_) glDeleteBuffers(1, &quad_vbo_);
            }
        }
        texture_ = 0;
        program_ = 0;
        quad_vbo_ = 0;
        tex_loc_ = 0;
        if (display_ != EGL_NO_DISPLAY) {
            eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            if (context_ != EGL_NO_CONTEXT) eglDestroyContext(display_, context_);
            if (surface_ != EGL_NO_SURFACE) eglDestroySurface(display_, surface_);
        }
        // eglTerminate is left out on purpose: the display is shared with the rest of the process
        context_ = EGL_NO_CONTEXT;
        surface_ = EGL_NO_SURFACE;
        display_ = EGL_NO_DISPLAY;
        staging_.clear();
        staging_.shrink_to_fit();
        tex_width_ = tex_height_ = 0;
        last_presented_seq_ = 0;
    }

    Result present(VineFbReader& reader, const FrameInfo& hdr, FrameInfo* got) override {
        if (display_ == EGL_NO_DISPLAY) return Result::Failed;
        if (hdr.width == 0 || hdr.height == 0) return Result::NoFrame;
        if (hdr.width != tex_width_ || hdr.height != tex_height_) resize_texture(hdr.width, hdr.height);

        // ── Damage-aware upload ───────────────────────────────────────────────
        DamageRect dmg{};
        const bool have_damage = (last_presented_seq_ != 0) &&
                                 damage_since(reader.base_ptr(), last_presented_seq_, hdr.frame_seq, &dmg);

        FrameInfo frame;
        bool copied = false;

        if (have_damage && !dmg.empty()) {
            // Only convert and upload the dirty rectangle (tightly packed rows).
            const uint32_t dmg_w = dmg.x1 - dmg.x0;
            const uint32_t dmg_h = dmg.y1 - dmg.y0;
            if (!reader.copy_rect(staging_.data(), static_cast<size_t>(dmg_w) * 4,
                                  dmg.x0, dmg.y0, dmg.x1, dmg.y1, &frame))
                return Result::NoFrame;
            if (frame.width != tex_width_ || frame.height != tex_height_) return Result::NoFrame;

            glBindTexture(GL_TEXTURE_2D, texture_);
            glTexSubImage2D(GL_TEXTURE_2D, 0,
                            static_cast<GLint>(dmg.x0), static_cast<GLint>(dmg.y0),
                            static_cast<GLsizei>(dmg_w), static_cast<GLsizei>(dmg_h),
                            GL_RGBA, GL_UNSIGNED_BYTE, staging_.data());
            copied = true;
        } else {
            // Full-frame upload (first frame or damage ring gap)
            if (!reader.copy_frame(staging_.data(), static_cast<size_t>(tex_width_) * 4, tex_height_, &frame))
                return Result::NoFrame;
            if (frame.width != tex_width_ || frame.height != tex_height_) return Result::NoFrame;

            glBindTexture(GL_TEXTURE_2D, texture_);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0,
                            static_cast<GLsizei>(tex_width_), static_cast<GLsizei>(tex_height_),
                            GL_RGBA, GL_UNSIGNED_BYTE, staging_.data());
            copied = true;
        }
        (void)copied;

        // Query the current surface size each frame so a resize does not leave a stale viewport.
        EGLint surface_w = 0, surface_h = 0;
        eglQuerySurface(display_, surface_, EGL_WIDTH, &surface_w);
        eglQuerySurface(display_, surface_, EGL_HEIGHT, &surface_h);
        glViewport(0, 0, surface_w, surface_h);

        glUseProgram(program_);
        glActiveTexture(GL_TEXTURE0);
        glUniform1i(tex_loc_, 0);  // cached location, no driver round-trip

        glBindBuffer(GL_ARRAY_BUFFER, quad_vbo_);
        glVertexAttribPointer(pos_loc_, 2, GL_FLOAT, GL_FALSE, kQuadStride,
                              reinterpret_cast<const void*>(0));
        glVertexAttribPointer(uv_loc_, 2, GL_FLOAT, GL_FALSE, kQuadStride,
                              reinterpret_cast<const void*>(2 * sizeof(GLfloat)));
        glEnableVertexAttribArray(pos_loc_);
        glEnableVertexAttribArray(uv_loc_);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        glBindBuffer(GL_ARRAY_BUFFER, 0);

        if (!eglSwapBuffers(display_, surface_)) {
            const EGLint err = eglGetError();
            VINE_LOGW("display: eglSwapBuffers failed (0x%x)", static_cast<unsigned>(err));
            return Result::Failed;
        }
        last_presented_seq_ = frame.frame_seq;
        if (got) *got = frame;
        return Result::Shown;
    }

private:
    static std::string hex(EGLint value) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%x", static_cast<unsigned>(value));
        return buf;
    }

    static GLuint compile(GLenum type, const char* source, std::string* error) {
        GLuint shader = glCreateShader(type);
        glShaderSource(shader, 1, &source, nullptr);
        glCompileShader(shader);
        GLint ok = 0;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[256] = {0};
            glGetShaderInfoLog(shader, sizeof(log) - 1, nullptr, log);
            if (error) *error = std::string("shader compile failed: ") + log;
            glDeleteShader(shader);
            return 0;
        }
        return shader;
    }

    bool build_pipeline(std::string* error) {
        const GLuint vs = compile(GL_VERTEX_SHADER, kVertexShader, error);
        const GLuint fs = vs ? compile(GL_FRAGMENT_SHADER, kFragmentShader, error) : 0;
        if (!vs || !fs) {
            if (vs) glDeleteShader(vs);
            return false;
        }
        program_ = glCreateProgram();
        glAttachShader(program_, vs);
        glAttachShader(program_, fs);
        glLinkProgram(program_);
        glDeleteShader(vs);
        glDeleteShader(fs);
        GLint linked = 0;
        glGetProgramiv(program_, GL_LINK_STATUS, &linked);
        if (!linked) {
            if (error) *error = "shader link failed";
            return false;
        }
        pos_loc_ = static_cast<GLuint>(glGetAttribLocation(program_, "a_pos"));
        uv_loc_  = static_cast<GLuint>(glGetAttribLocation(program_, "a_uv"));
        // Cache uniform location once after linking — no per-frame driver round-trip
        tex_loc_ = glGetUniformLocation(program_, "u_tex");

        // Upload quad geometry into a persistent VBO so vertices stay on the GPU
        glGenBuffers(1, &quad_vbo_);
        glBindBuffer(GL_ARRAY_BUFFER, quad_vbo_);
        glBufferData(GL_ARRAY_BUFFER, sizeof(kQuad), kQuad, GL_STATIC_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, 0);

        glGenTextures(1, &texture_);
        glBindTexture(GL_TEXTURE_2D, texture_);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        return glGetError() == GL_NO_ERROR;
    }

    void resize_texture(uint32_t width, uint32_t height) {
        tex_width_ = width;
        tex_height_ = height;
        staging_.assign(static_cast<size_t>(width) * height * 4, 0);
        glBindTexture(GL_TEXTURE_2D, texture_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, static_cast<GLsizei>(width), static_cast<GLsizei>(height), 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, nullptr);
        last_presented_seq_ = 0;  // force full upload after resize
    }

    EGLDisplay display_ = EGL_NO_DISPLAY;
    EGLSurface surface_ = EGL_NO_SURFACE;
    EGLContext context_ = EGL_NO_CONTEXT;
    GLuint program_ = 0;
    GLuint texture_ = 0;
    GLuint quad_vbo_ = 0;
    GLuint pos_loc_ = 0;
    GLuint uv_loc_ = 0;
    GLint  tex_loc_ = 0;
    uint32_t tex_width_ = 0;
    uint32_t tex_height_ = 0;
    uint32_t last_presented_seq_ = 0;
    std::vector<uint8_t> staging_;
};

}  // namespace

std::unique_ptr<Presenter> make_gles_presenter() { return std::make_unique<GlesPresenter>(); }

}  // namespace vine::display
