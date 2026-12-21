#pragma once
// Just enough of OpenGL ES 2 to compile display/gles_presenter.cpp on the host. The real header comes from the NDK.
#include <cstddef>
#include <cstdint>

typedef unsigned int GLenum;
typedef unsigned char GLboolean;
typedef int GLint;
typedef int GLsizei;
typedef unsigned int GLuint;
typedef float GLfloat;
typedef char GLchar;
typedef unsigned char GLubyte;

#define GL_FLOAT 0x1406
#define GL_FALSE 0
#define GL_TRIANGLE_STRIP 0x0005
#define GL_TEXTURE_2D 0x0DE1
#define GL_TEXTURE0 0x84C0
#define GL_RGBA 0x1908
#define GL_UNSIGNED_BYTE 0x1401
#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_TEXTURE_WRAP_S 0x2802
#define GL_TEXTURE_WRAP_T 0x2803
#define GL_LINEAR 0x2601
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_UNPACK_ALIGNMENT 0x0CF5
#define GL_VERTEX_SHADER 0x8B31
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_NO_ERROR 0
#define GL_RENDERER 0x1F01
#define GL_ARRAY_BUFFER 0x8892
#define GL_STATIC_DRAW 0x88E4

inline GLuint glCreateShader(GLenum) { return 0; }
inline void glShaderSource(GLuint, GLsizei, const GLchar* const*, const GLint*) {}
inline void glCompileShader(GLuint) {}
inline void glGetShaderiv(GLuint, GLenum, GLint*) {}
inline void glGetShaderInfoLog(GLuint, GLsizei, GLsizei*, GLchar*) {}
inline void glDeleteShader(GLuint) {}
inline GLuint glCreateProgram() { return 0; }
inline void glAttachShader(GLuint, GLuint) {}
inline void glLinkProgram(GLuint) {}
inline void glGetProgramiv(GLuint, GLenum, GLint*) {}
inline void glDeleteProgram(GLuint) {}
inline GLint glGetAttribLocation(GLuint, const GLchar*) { return 0; }
inline GLint glGetUniformLocation(GLuint, const GLchar*) { return 0; }
inline void glGenTextures(GLsizei, GLuint*) {}
inline void glDeleteTextures(GLsizei, const GLuint*) {}
inline void glBindTexture(GLenum, GLuint) {}
inline void glTexParameteri(GLenum, GLenum, GLint) {}
inline void glPixelStorei(GLenum, GLint) {}
inline void glGenBuffers(GLsizei, GLuint*) {}
inline void glDeleteBuffers(GLsizei, const GLuint*) {}
inline void glBindBuffer(GLenum, GLuint) {}
inline void glBufferData(GLenum, std::ptrdiff_t, const void*, GLenum) {}
inline GLenum glGetError() { return 0; }
inline void glTexImage2D(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*) {}
inline void glTexSubImage2D(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*) {}
inline void glViewport(GLint, GLint, GLsizei, GLsizei) {}
inline void glUseProgram(GLuint) {}
inline void glActiveTexture(GLenum) {}
inline void glUniform1i(GLint, GLint) {}
inline void glVertexAttribPointer(GLuint, GLint, GLenum, GLboolean, GLsizei, const void*) {}
inline void glEnableVertexAttribArray(GLuint) {}
inline void glDrawArrays(GLenum, GLint, GLsizei) {}
inline const GLubyte* glGetString(GLenum) { return reinterpret_cast<const GLubyte*>(""); }
