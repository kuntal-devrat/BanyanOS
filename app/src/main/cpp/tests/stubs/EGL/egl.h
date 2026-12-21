#pragma once
// Just enough of EGL to compile display/gles_presenter.cpp on the host. The real header comes from the NDK.
#include <cstdint>
#include "../android/native_window.h"

typedef int32_t EGLint;
typedef unsigned int EGLBoolean;
typedef void* EGLDisplay;
typedef void* EGLSurface;
typedef void* EGLContext;
typedef void* EGLConfig;
typedef void* EGLNativeDisplayType;

#define EGL_NO_DISPLAY ((EGLDisplay)0)
#define EGL_NO_SURFACE ((EGLSurface)0)
#define EGL_NO_CONTEXT ((EGLContext)0)
#define EGL_DEFAULT_DISPLAY ((EGLNativeDisplayType)0)
#define EGL_NONE 0x3038
#define EGL_RENDERABLE_TYPE 0x3040
#define EGL_OPENGL_ES2_BIT 0x0004
#define EGL_SURFACE_TYPE 0x3033
#define EGL_WINDOW_BIT 0x0004
#define EGL_RED_SIZE 0x3024
#define EGL_GREEN_SIZE 0x3023
#define EGL_BLUE_SIZE 0x3022
#define EGL_NATIVE_VISUAL_ID 0x302E
#define EGL_CONTEXT_CLIENT_VERSION 0x3098
#define EGL_WIDTH 0x3057
#define EGL_HEIGHT 0x3056

inline EGLDisplay eglGetDisplay(EGLNativeDisplayType) { return EGL_NO_DISPLAY; }
inline EGLBoolean eglInitialize(EGLDisplay, EGLint*, EGLint*) { return 0; }
inline EGLBoolean eglChooseConfig(EGLDisplay, const EGLint*, EGLConfig*, EGLint, EGLint*) { return 0; }
inline EGLBoolean eglGetConfigAttrib(EGLDisplay, EGLConfig, EGLint, EGLint*) { return 0; }
inline EGLSurface eglCreateWindowSurface(EGLDisplay, EGLConfig, ANativeWindow*, const EGLint*) { return EGL_NO_SURFACE; }
inline EGLContext eglCreateContext(EGLDisplay, EGLConfig, EGLContext, const EGLint*) { return EGL_NO_CONTEXT; }
inline EGLBoolean eglMakeCurrent(EGLDisplay, EGLSurface, EGLSurface, EGLContext) { return 0; }
inline EGLBoolean eglSwapInterval(EGLDisplay, EGLint) { return 0; }
inline EGLBoolean eglSwapBuffers(EGLDisplay, EGLSurface) { return 0; }
inline EGLBoolean eglDestroySurface(EGLDisplay, EGLSurface) { return 0; }
inline EGLBoolean eglDestroyContext(EGLDisplay, EGLContext) { return 0; }
inline EGLBoolean eglQuerySurface(EGLDisplay, EGLSurface, EGLint, EGLint*) { return 0; }
inline EGLint eglGetError() { return 0x3000; }
