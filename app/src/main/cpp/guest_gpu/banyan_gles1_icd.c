/* Minimal GLES 1.1 CM shim for KitKat libEGL.so loader compatibility.
 * SurfaceFlinger uses GLES20RenderEngine (libGLESv2_banyan.so) whenever
 * EGL_OPENGL_ES2_BIT is advertised by libEGL_banyan.so. */
#include <stdint.h>

typedef unsigned int GLenum;
typedef unsigned char GLubyte;
typedef int GLint;
typedef int GLsizei;
typedef float GLfloat;

const GLubyte* glGetString(GLenum name) {
    switch (name) {
        case 0x1F00: return (const GLubyte*)"BanyanOS";
        case 0x1F01: return (const GLubyte*)"Mali-G615 (Banyan GLES2)";
        case 0x1F02: return (const GLubyte*)"OpenGL ES-CM 1.1 Banyan";
        default:     return (const GLubyte*)"";
    }
}
GLenum glGetError(void) { return 0; }
void glViewport(GLint x, GLint y, GLsizei w, GLsizei h) { (void)x; (void)y; (void)w; (void)h; }
void glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { (void)r; (void)g; (void)b; (void)a; }
void glClear(unsigned int mask) { (void)mask; }
void glEnable(GLenum cap) { (void)cap; }
void glDisable(GLenum cap) { (void)cap; }
void glEnableClientState(GLenum arr) { (void)arr; }
void glDisableClientState(GLenum arr) { (void)arr; }
void glMatrixMode(GLenum mode) { (void)mode; }
void glLoadIdentity(void) {}
void glLoadMatrixf(const GLfloat* m) { (void)m; }
void glOrthof(GLfloat l, GLfloat r, GLfloat b, GLfloat t, GLfloat n, GLfloat f) {
    (void)l; (void)r; (void)b; (void)t; (void)n; (void)f;
}
void glColor4f(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { (void)r; (void)g; (void)b; (void)a; }
void glShadeModel(GLenum mode) { (void)mode; }
void glTexEnvi(GLenum t, GLenum p, GLint v) { (void)t; (void)p; (void)v; }
void glTexEnvx(GLenum t, GLenum p, GLint v) { (void)t; (void)p; (void)v; }
void glTexEnvfv(GLenum t, GLenum p, const GLfloat* v) { (void)t; (void)p; (void)v; }
void glTexParameterx(GLenum t, GLenum p, GLint v) { (void)t; (void)p; (void)v; }
void glVertexPointer(GLint s, GLenum t, GLsizei st, const void* p) { (void)s; (void)t; (void)st; (void)p; }
void glTexCoordPointer(GLint s, GLenum t, GLsizei st, const void* p) { (void)s; (void)t; (void)st; (void)p; }
