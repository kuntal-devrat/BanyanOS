#ifndef BANYAN_GPU_PROTO_H
#define BANYAN_GPU_PROTO_H

#include <stdint.h>

#define BANYAN_GPU_PROTO_MAGIC   0x55504742u  /* "BGPU" */
#define BANYAN_GPU_PROTO_VERSION 2u
#define BANYAN_GPU_MAX_PAYLOAD   (32u * 1024u * 1024u)  /* 32 MiB cap per command */
#define BANYAN_GPU_FLAG_NO_REPLY 0x80000000u

enum {
    BGPU_OP_PING = 0,
    BGPU_OP_PROBE_CAPS = 1,

    /* EGL 1.4 core lifecycle */
    BGPU_OP_EGL_INITIALIZE = 10,
    BGPU_OP_EGL_CHOOSE_CONFIG = 11,
    BGPU_OP_EGL_CREATE_CONTEXT = 12,
    BGPU_OP_EGL_CREATE_WINDOW_SURFACE = 13,
    BGPU_OP_EGL_CREATE_PBUFFER_SURFACE = 14,
    BGPU_OP_EGL_MAKE_CURRENT = 15,
    BGPU_OP_EGL_SWAP_BUFFERS = 16,
    BGPU_OP_EGL_DESTROY_CONTEXT = 17,
    BGPU_OP_EGL_DESTROY_SURFACE = 18,
    BGPU_OP_EGL_TERMINATE = 19,
    BGPU_OP_EGL_QUERY_SURFACE = 20,

    /* GLES 2.0 core draw & state commands */
    BGPU_OP_GL_VIEWPORT = 40,
    BGPU_OP_GL_CLEAR_COLOR = 41,
    BGPU_OP_GL_CLEAR = 42,
    BGPU_OP_GL_ENABLE = 43,
    BGPU_OP_GL_DISABLE = 44,
    BGPU_OP_GL_BLEND_FUNC = 45,
    BGPU_OP_GL_SCISSOR = 46,
    BGPU_OP_GL_FLUSH = 47,
    BGPU_OP_GL_FINISH = 48,
    BGPU_OP_GL_GET_ERROR = 49,
    BGPU_OP_GL_BLEND_FUNC_SEPARATE = 50,
    BGPU_OP_GL_COLOR_MASK = 51,
    BGPU_OP_GL_PIXEL_STOREI = 52,
    BGPU_OP_GL_GET_STRING = 53,
    BGPU_OP_GL_GET_INTEGERV = 54,
    BGPU_OP_GL_BLEND_COLOR = 55,
    BGPU_OP_GL_BLEND_EQUATION_SEPARATE = 56,
    BGPU_OP_GL_DEPTH_MASK = 57,
    BGPU_OP_GL_DEPTH_FUNC = 58,
    BGPU_OP_GL_CULL_FACE = 59,

    /* Shaders & programs */
    BGPU_OP_GL_CREATE_SHADER = 60,
    BGPU_OP_GL_SHADER_SOURCE = 61,
    BGPU_OP_GL_COMPILE_SHADER = 62,
    BGPU_OP_GL_DELETE_SHADER = 63,
    BGPU_OP_GL_CREATE_PROGRAM = 64,
    BGPU_OP_GL_ATTACH_SHADER = 65,
    BGPU_OP_GL_LINK_PROGRAM = 66,
    BGPU_OP_GL_USE_PROGRAM = 67,
    BGPU_OP_GL_DELETE_PROGRAM = 68,
    BGPU_OP_GL_GET_UNIFORM_LOCATION = 69,
    BGPU_OP_GL_GET_ATTRIB_LOCATION = 70,
    BGPU_OP_GL_UNIFORM1I = 71,
    BGPU_OP_GL_UNIFORM1F = 72,
    BGPU_OP_GL_UNIFORM4F = 73,
    BGPU_OP_GL_UNIFORM_MATRIX4FV = 74,
    BGPU_OP_GL_BIND_ATTRIB_LOCATION = 75,
    BGPU_OP_GL_GET_SHADERIV = 76,
    BGPU_OP_GL_GET_SHADER_INFO_LOG = 77,
    BGPU_OP_GL_GET_PROGRAMIV = 78,
    BGPU_OP_GL_GET_PROGRAM_INFO_LOG = 79,
    BGPU_OP_GL_DETACH_SHADER = 100,
    BGPU_OP_GL_UNIFORM2F = 101,
    BGPU_OP_GL_UNIFORM3F = 102,
    BGPU_OP_GL_UNIFORM4FV = 103,
    BGPU_OP_GL_UNIFORM1IV = 104,
    BGPU_OP_GL_UNIFORM1FV = 105,
    BGPU_OP_GL_GET_SHADER_SOURCE = 106,

    /* Buffers, textures, FBOs, draw calls */
    BGPU_OP_GL_GEN_BUFFERS = 80,
    BGPU_OP_GL_BIND_BUFFER = 81,
    BGPU_OP_GL_BUFFER_DATA = 82,
    BGPU_OP_GL_GEN_TEXTURES = 83,
    BGPU_OP_GL_BIND_TEXTURE = 84,
    BGPU_OP_GL_TEX_PARAMETERI = 85,
    BGPU_OP_GL_TEX_IMAGE_2D = 86,
    BGPU_OP_GL_ACTIVE_TEXTURE = 87,
    BGPU_OP_GL_ENABLE_VERTEX_ATTRIB_ARRAY = 88,
    BGPU_OP_GL_VERTEX_ATTRIB_POINTER = 89,
    BGPU_OP_GL_DRAW_ARRAYS = 90,
    BGPU_OP_GL_DRAW_ELEMENTS = 91,
    BGPU_OP_GL_READ_PIXELS = 92,
    BGPU_OP_GL_DELETE_BUFFERS = 93,
    BGPU_OP_GL_DELETE_TEXTURES = 94,
    BGPU_OP_GL_TEX_SUB_IMAGE_2D = 95,
    BGPU_OP_GL_BUFFER_SUB_DATA = 96,
    BGPU_OP_GL_GEN_FRAMEBUFFERS = 97,
    BGPU_OP_GL_DELETE_FRAMEBUFFERS = 98,
    BGPU_OP_GL_BIND_FRAMEBUFFER = 99,
    BGPU_OP_GL_FRAMEBUFFER_TEXTURE_2D = 107,
    BGPU_OP_GL_CHECK_FRAMEBUFFER_STATUS = 108,
    BGPU_OP_GL_DISABLE_VERTEX_ATTRIB_ARRAY = 109,
    BGPU_OP_GL_VERTEX_ATTRIB_4F = 110,

    /* Phase 2 zero-copy shared-memory texture uploads (FD registered once via SCM_RIGHTS) */
    BGPU_OP_SHM_REGISTER = 111,
    BGPU_OP_SHM_UNREGISTER = 112,
    BGPU_OP_GL_TEX_IMAGE_SHM = 113,
    BGPU_OP_EGL_PUBLISH_SHM_SURF = 114,

    /* Raw framebuffer upload (hybrid fallback for software guests -> host GPU blit) */
    BGPU_OP_PRESENT_RGBA_FRAME = 120,

    /* Lollipop+ HWUI stencil, mipmap, blend equation, renderbuffer, and query ops */
    BGPU_OP_GL_STENCIL_FUNC = 121,
    BGPU_OP_GL_STENCIL_OP = 122,
    BGPU_OP_GL_CLEAR_STENCIL = 123,
    BGPU_OP_GL_BLEND_EQUATION = 124,
    BGPU_OP_GL_GENERATE_MIPMAP = 125,
    BGPU_OP_GL_COPY_TEX_SUB_IMAGE_2D = 126,
    BGPU_OP_GL_IS_ENABLED = 127,
    BGPU_OP_GL_GEN_RENDERBUFFERS = 128,
    BGPU_OP_GL_DELETE_RENDERBUFFERS = 129,
    BGPU_OP_GL_BIND_RENDERBUFFER = 130,
    BGPU_OP_GL_RENDERBUFFER_STORAGE = 131,
    BGPU_OP_GL_FRAMEBUFFER_RENDERBUFFER = 132,
};

struct BanyanGpuCmdHeader {
    uint32_t magic;
    uint32_t op;          /* low bits = opcode, bit 31 = BANYAN_GPU_FLAG_NO_REPLY */
    uint32_t seq;
    uint32_t payload_len;
    uint32_t args[6];
};

struct BanyanGpuReplyHeader {
    uint32_t magic;
    uint32_t seq;
    int32_t status;       /* 0 = OK, negative = errno / EGL error */
    uint32_t result;      /* object ID / handle / GL error */
    uint32_t payload_len;
};

struct BanyanGpuCapsPayload {
    uint32_t egl_major;
    uint32_t egl_minor;
    uint32_t gles_major;
    uint32_t has_vulkan;
    uint32_t vulkan_api_version;
    char renderer[128];
    char vendor[64];
};

/* Packed vertex attribute descriptor sent in draw-call payload */
struct BanyanGpuDrawAttrib {
    uint32_t index;
    int32_t size;
    uint32_t type;
    uint32_t normalized;
    int32_t stride;
    uint32_t vbo;         /* if != 0, offset is inside this VBO */
    uint32_t byte_offset; /* offset in VBO (vbo != 0) or in trailing vertex blob (vbo == 0) */
    uint32_t data_len;    /* inline vertex bytes length (vbo == 0) */
};

/* Payload header for BGPU_OP_GL_TEX_IMAGE_2D and BGPU_OP_GL_TEX_SUB_IMAGE_2D */
struct BanyanGpuTexHeader {
    uint32_t target;
    int32_t level;
    int32_t internal_format; /* used for TexImage2D; xoffset for TexSubImage2D */
    int32_t width;
    int32_t height;
    int32_t yoffset;         /* used for TexSubImage2D */
    uint32_t format;
    uint32_t type;
};

#ifdef __cplusplus
static_assert(sizeof(BanyanGpuCmdHeader) == 40, "BanyanGpuCmdHeader must be 40 bytes");
static_assert(sizeof(BanyanGpuReplyHeader) == 20, "BanyanGpuReplyHeader must be 20 bytes");
static_assert(sizeof(BanyanGpuCapsPayload) == 212, "BanyanGpuCapsPayload must be 212 bytes");
static_assert(sizeof(BanyanGpuDrawAttrib) == 32, "BanyanGpuDrawAttrib must be 32 bytes");
static_assert(sizeof(BanyanGpuTexHeader) == 32, "BanyanGpuTexHeader must be 32 bytes");

namespace banyan::gpu {

constexpr uint32_t kGpuProtoMagic = BANYAN_GPU_PROTO_MAGIC;
constexpr uint32_t kGpuProtoVersion = BANYAN_GPU_PROTO_VERSION;
constexpr uint32_t kGpuMaxPayload = BANYAN_GPU_MAX_PAYLOAD;
constexpr uint32_t kGpuFlagNoReply = BANYAN_GPU_FLAG_NO_REPLY;

using GpuCmdHeader = BanyanGpuCmdHeader;
using GpuReplyHeader = BanyanGpuReplyHeader;
using GpuCapsPayload = BanyanGpuCapsPayload;
using GpuDrawAttrib = BanyanGpuDrawAttrib;
using GpuTexHeader = BanyanGpuTexHeader;

}  // namespace banyan::gpu
#else
_Static_assert(sizeof(struct BanyanGpuCmdHeader) == 40, "BanyanGpuCmdHeader must be 40 bytes");
_Static_assert(sizeof(struct BanyanGpuReplyHeader) == 20, "BanyanGpuReplyHeader must be 20 bytes");
_Static_assert(sizeof(struct BanyanGpuCapsPayload) == 212, "BanyanGpuCapsPayload must be 212 bytes");
_Static_assert(sizeof(struct BanyanGpuDrawAttrib) == 32, "BanyanGpuDrawAttrib must be 32 bytes");
_Static_assert(sizeof(struct BanyanGpuTexHeader) == 32, "BanyanGpuTexHeader must be 32 bytes");
#endif

#endif  /* BANYAN_GPU_PROTO_H */
