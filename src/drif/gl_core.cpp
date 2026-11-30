// Drif: GLES2-kerne — global tilstand, mål, state, clear, readPixels, draw.
// Alle drif_gl* låser den globale rekursive mutex (de kan kaldes både direkte
// via libGLESv2-wrappers og via eglGetProcAddress-pegende funktioner).
#include "state.hpp"
#include "core_api.h"

#include <cstring>
#include <mutex>

namespace drif {

std::recursive_mutex &drifMutex() {
    static std::recursive_mutex m;
    return m;
}

GLState &G() {
    static GLState g;
    return g;
}

void setError(GLenum e) {
    if (G().error == GL_NO_ERROR) G().error = e;
}

GLenum takeError() {
    GLenum e = G().error;
    G().error = GL_NO_ERROR;
    return e;
}

// defineret i egl.cpp: mål for en EGL-surface
Target surfaceTargetOf(Surface *s);

Target currentTarget() {
    GLState &g = G();
    if (g.boundFBO != 0) {
        auto it = g.framebuffers.find(g.boundFBO);
        if (it == g.framebuffers.end() || !it->second) return Target{};
        FramebufferObj *fbo = it->second.get();
        Target t;
        if (fbo->colorRb) {
            auto rb = g.renderbuffers.find(fbo->colorRb);
            if (rb != g.renderbuffers.end() && rb->second && rb->second->w > 0) {
                t.w = rb->second->w;
                t.h = rb->second->h;
                t.color = rb->second->color.data();
            }
        } else if (fbo->colorTex) {
            auto tx = g.textures.find(fbo->colorTex);
            if (tx != g.textures.end() && tx->second && fbo->colorTexLevel < (int)tx->second->levels.size()) {
                TexLevel &lv = tx->second->levels[(size_t)fbo->colorTexLevel];
                if (lv.w > 0) {
                    t.w = lv.w;
                    t.h = lv.h;
                    t.color = lv.rgba.data();
                }
            }
        }
        if (fbo->depthRb) {
            auto rb = g.renderbuffers.find(fbo->depthRb);
            if (rb != g.renderbuffers.end() && rb->second && rb->second->isDepth &&
                rb->second->w == t.w && rb->second->h == t.h && t.w > 0) {
                t.depth = rb->second->depth.data();
                t.hasDepth = true;
            }
        }
        return t;
    }
    if (g.drawSurface) return surfaceTargetOf(g.drawSurface);
    return Target{};
}

namespace {

bool validDepthFunc(GLenum f) {
    return f == GL_NEVER || f == GL_LESS || f == GL_EQUAL || f == GL_LEQUAL || f == GL_GREATER ||
           f == GL_NOTEQUAL || f == GL_GEQUAL || f == GL_ALWAYS;
}
bool validBlendFactor(GLenum f) {
    switch (f) {
    case GL_ZERO: case GL_ONE: case GL_SRC_COLOR: case GL_ONE_MINUS_SRC_COLOR: case GL_DST_COLOR:
    case GL_ONE_MINUS_DST_COLOR: case GL_SRC_ALPHA: case GL_ONE_MINUS_SRC_ALPHA: case GL_DST_ALPHA:
    case GL_ONE_MINUS_DST_ALPHA: case GL_CONSTANT_COLOR: case GL_ONE_MINUS_CONSTANT_COLOR:
    case GL_CONSTANT_ALPHA: case GL_ONE_MINUS_CONSTANT_ALPHA: case GL_SRC_ALPHA_SATURATE:
        return true;
    default:
        return false;
    }
}
bool validBlendEq(GLenum f) {
    return f == GL_FUNC_ADD || f == GL_FUNC_SUBTRACT || f == GL_FUNC_REVERSE_SUBTRACT;
}
bool validCap(GLenum c) {
    switch (c) {
    case GL_TEXTURE_2D: case GL_CULL_FACE: case GL_BLEND: case GL_DITHER: case GL_STENCIL_TEST:
    case GL_DEPTH_TEST: case GL_SCISSOR_TEST: case GL_POLYGON_OFFSET_FILL:
    case GL_SAMPLE_ALPHA_TO_COVERAGE: case GL_SAMPLE_COVERAGE:
        return true;
    default:
        return false;
    }
}

void copyStr(GLchar *dst, GLsizei bufSize, GLsizei *length, const char *src) {
    size_t n = std::strlen(src);
    if (length) *length = (GLsizei)n;
    if (dst && bufSize > 0) {
        size_t cpy = std::min((size_t)(bufSize - 1), n);
        std::memcpy(dst, src, cpy);
        dst[cpy] = '\0';
    }
}

uint8_t toByteC(float x) {
    if (x < 0) x = 0;
    if (x > 1) x = 1;
    return (uint8_t)std::lround(x * 255.f);
}

} // namespace

} // namespace drif

#define DRIF_LOCK() std::lock_guard<std::recursive_mutex> drifLock_(drif::drifMutex())

using namespace drif;

// ---------------- streng/fejl ----------------
GLenum drif_glGetError(void) {
    DRIF_LOCK();
    return drif::takeError();
}

const GLubyte *drif_glGetString(GLenum name) {
    DRIF_LOCK();
    static const char *vendor = "Drif";
    static const char *renderer = "Drif software GPU (aarch64, Sailfish OS)";
    static const char *version = "OpenGL ES 2.0 Drif 0.1.0";
    static const char *slversion = "OpenGL ES GLSL ES 1.0.0";
    static const char *exts =
        "GL_OES_rgb8_rgba8 GL_OES_depth24 GL_OES_element_index_uint GL_OES_fbo_render_mipmap "
        "GL_EXT_texture_format_BGRA8888 GL_EXT_read_format_bgra GL_OES_required_internalformat";
    switch (name) {
    case GL_VENDOR: return (const GLubyte *)vendor;
    case GL_RENDERER: return (const GLubyte *)renderer;
    case GL_VERSION: return (const GLubyte *)version;
    case GL_SHADING_LANGUAGE_VERSION: return (const GLubyte *)slversion;
    case GL_EXTENSIONS: return (const GLubyte *)exts;
    default:
        drif::setError(GL_INVALID_ENUM);
        return nullptr;
    }
}

void drif_glGetIntegerv(GLenum pname, GLint *params) {
    DRIF_LOCK();
    if (!params) return;
    drif::GLState &g = drif::G();
    switch (pname) {
    case GL_VIEWPORT: std::memcpy(params, g.viewport, sizeof(g.viewport)); break;
    case GL_SCISSOR_BOX: std::memcpy(params, g.scissor, sizeof(g.scissor)); break;
    case GL_MAX_TEXTURE_SIZE: *params = 4096; break;
    case GL_MAX_CUBE_MAP_TEXTURE_SIZE: *params = 4096; break;
    case GL_MAX_VERTEX_ATTRIBS: *params = 16; break;
    case GL_MAX_TEXTURE_IMAGE_UNITS: *params = 16; break;
    case GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS: *params = 16; break;
    case GL_MAX_VIEWPORT_DIMS: params[0] = 4096; params[1] = 4096; break;
    case GL_SUBPIXEL_BITS: *params = 4; break;
    case GL_RED_BITS: *params = 8; break;
    case GL_GREEN_BITS: *params = 8; break;
    case GL_BLUE_BITS: *params = 8; break;
    case GL_ALPHA_BITS: *params = 8; break;
    case GL_DEPTH_BITS: *params = 24; break;
    case GL_STENCIL_BITS: *params = 8; break;
    case GL_NUM_COMPRESSED_TEXTURE_FORMATS: *params = 0; break;
    case GL_CURRENT_PROGRAM: *params = (GLint)g.currentProgram; break;
    case GL_ARRAY_BUFFER_BINDING: *params = (GLint)g.boundArrayBuffer; break;
    case GL_ELEMENT_ARRAY_BUFFER_BINDING: *params = (GLint)g.boundElementBuffer; break;
    case GL_FRAMEBUFFER_BINDING: *params = (GLint)g.boundFBO; break;
    case GL_RENDERBUFFER_BINDING: *params = (GLint)g.boundRBO; break;
    case GL_ACTIVE_TEXTURE: *params = (GLint)g.activeTexture; break;
    case GL_TEXTURE_BINDING_2D: *params = (GLint)g.boundTex[(g.activeTexture - GL_TEXTURE0) & 15]; break;
    case GL_BLEND_SRC_RGB: *params = (GLint)g.blendSrcRGB; break;
    case GL_BLEND_DST_RGB: *params = (GLint)g.blendDstRGB; break;
    case GL_BLEND_SRC_ALPHA: *params = (GLint)g.blendSrcAlpha; break;
    case GL_BLEND_DST_ALPHA: *params = (GLint)g.blendDstAlpha; break;
    case GL_BLEND_EQUATION: *params = (GLint)g.blendEqRGB; break;
    case GL_BLEND_EQUATION_ALPHA: *params = (GLint)g.blendEqAlpha; break;
    case GL_MAX_VARYING_VECTORS: *params = 8; break;
    case GL_MAX_VERTEX_UNIFORM_VECTORS: *params = 256; break;
    case GL_MAX_FRAGMENT_UNIFORM_VECTORS: *params = 256; break;
    case GL_NUM_EXTENSIONS: *params = 7; break;
    default:
        drif::setError(GL_INVALID_ENUM);
        break;
    }
}

void drif_glGetBooleanv(GLenum pname, GLboolean *params) {
    DRIF_LOCK();
    if (!params) return;
    drif::GLState &g = drif::G();
    switch (pname) {
    case GL_DEPTH_TEST: *params = g.capDepthTest ? GL_TRUE : GL_FALSE; break;
    case GL_BLEND: *params = g.capBlend ? GL_TRUE : GL_FALSE; break;
    case GL_SCISSOR_TEST: *params = g.capScissor ? GL_TRUE : GL_FALSE; break;
    case GL_CULL_FACE: *params = g.capCullFace ? GL_TRUE : GL_FALSE; break;
    case GL_DITHER: *params = g.capDither ? GL_TRUE : GL_FALSE; break;
    case GL_STENCIL_TEST: *params = g.capStencilTest ? GL_TRUE : GL_FALSE; break;
    case GL_DEPTH_WRITEMASK: *params = g.depthMask; break;
    case GL_COLOR_WRITEMASK:
        std::memcpy(params, g.colorMask, sizeof(g.colorMask));
        break;
    default:
        drif::setError(GL_INVALID_ENUM);
        break;
    }
}

void drif_glGetFloatv(GLenum pname, GLfloat *params) {
    DRIF_LOCK();
    if (!params) return;
    drif::GLState &g = drif::G();
    switch (pname) {
    case GL_COLOR_CLEAR_VALUE: std::memcpy(params, g.clearColor, sizeof(g.clearColor)); break;
    case GL_DEPTH_CLEAR_VALUE: *params = g.clearDepth; break;
    case GL_LINE_WIDTH: *params = g.lineWidth; break;
    case GL_BLEND_COLOR: std::memcpy(params, g.blendColor, sizeof(g.blendColor)); break;
    case GL_DEPTH_RANGE: params[0] = g.depthRangeNear; params[1] = g.depthRangeFar; break;
    case GL_VIEWPORT: for (int i = 0; i < 4; ++i) params[i] = (GLfloat)g.viewport[i]; break;
    case GL_SCISSOR_BOX: for (int i = 0; i < 4; ++i) params[i] = (GLfloat)g.scissor[i]; break;
    case GL_SAMPLE_COVERAGE_VALUE: *params = 1.0f; break;
    default:
        drif::setError(GL_INVALID_ENUM);
        break;
    }
}

// ---------------- state ----------------
void drif_glEnable(GLenum cap) {
    DRIF_LOCK();
    drif::GLState &g = drif::G();
    if (!validCap(cap)) { drif::setError(GL_INVALID_ENUM); return; }
    switch (cap) {
    case GL_DEPTH_TEST: g.capDepthTest = true; break;
    case GL_BLEND: g.capBlend = true; break;
    case GL_SCISSOR_TEST: g.capScissor = true; break;
    case GL_CULL_FACE: g.capCullFace = true; break;
    case GL_DITHER: g.capDither = true; break;
    case GL_STENCIL_TEST: g.capStencilTest = true; break;
    case GL_SAMPLE_ALPHA_TO_COVERAGE: g.capSampleAlphaToCoverage = true; break;
    case GL_SAMPLE_COVERAGE: break;
    case GL_TEXTURE_2D: break;
    case GL_POLYGON_OFFSET_FILL: break;
    }
}

void drif_glDisable(GLenum cap) {
    DRIF_LOCK();
    drif::GLState &g = drif::G();
    if (!validCap(cap)) { drif::setError(GL_INVALID_ENUM); return; }
    switch (cap) {
    case GL_DEPTH_TEST: g.capDepthTest = false; break;
    case GL_BLEND: g.capBlend = false; break;
    case GL_SCISSOR_TEST: g.capScissor = false; break;
    case GL_CULL_FACE: g.capCullFace = false; break;
    case GL_DITHER: g.capDither = false; break;
    case GL_STENCIL_TEST: g.capStencilTest = false; break;
    case GL_SAMPLE_ALPHA_TO_COVERAGE: g.capSampleAlphaToCoverage = false; break;
    default: break;
    }
}

GLboolean drif_glIsEnabled(GLenum cap) {
    DRIF_LOCK();
    drif::GLState &g = drif::G();
    if (!validCap(cap)) { drif::setError(GL_INVALID_ENUM); return GL_FALSE; }
    switch (cap) {
    case GL_DEPTH_TEST: return g.capDepthTest ? GL_TRUE : GL_FALSE;
    case GL_BLEND: return g.capBlend ? GL_TRUE : GL_FALSE;
    case GL_SCISSOR_TEST: return g.capScissor ? GL_TRUE : GL_FALSE;
    case GL_CULL_FACE: return g.capCullFace ? GL_TRUE : GL_FALSE;
    case GL_DITHER: return g.capDither ? GL_TRUE : GL_FALSE;
    case GL_STENCIL_TEST: return g.capStencilTest ? GL_TRUE : GL_FALSE;
    default: return GL_FALSE;
    }
}

void drif_glClearColor(GLclampf r, GLclampf g, GLclampf b, GLclampf a) {
    DRIF_LOCK();
    drif::GLState &s = drif::G();
    s.clearColor[0] = r; s.clearColor[1] = g; s.clearColor[2] = b; s.clearColor[3] = a;
}

void drif_glClearDepthf(GLclampf d) {
    DRIF_LOCK();
    drif::G().clearDepth = d;
}

void drif_glClearStencil(GLint s) {
    DRIF_LOCK();
    drif::G().clearStencil = s;
}

void drif_glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) {
    DRIF_LOCK();
    drif::GLState &s = drif::G();
    s.colorMask[0] = r; s.colorMask[1] = g; s.colorMask[2] = b; s.colorMask[3] = a;
}

void drif_glDepthMask(GLboolean flag) {
    DRIF_LOCK();
    drif::G().depthMask = flag;
}

void drif_glDepthFunc(GLenum func) {
    DRIF_LOCK();
    if (!validDepthFunc(func)) { drif::setError(GL_INVALID_ENUM); return; }
    drif::G().depthFunc = func;
}

void drif_glDepthRangef(GLclampf n, GLclampf f) {
    DRIF_LOCK();
    drif::GLState &g = drif::G();
    g.depthRangeNear = n;
    g.depthRangeFar = f;
}

void drif_glBlendFunc(GLenum sfactor, GLenum dfactor) {
    DRIF_LOCK();
    drif::GLState &g = drif::G();
    if (!validBlendFactor(sfactor) || !validBlendFactor(dfactor)) { drif::setError(GL_INVALID_ENUM); return; }
    g.blendSrcRGB = g.blendSrcAlpha = sfactor;
    g.blendDstRGB = g.blendDstAlpha = dfactor;
}

void drif_glBlendFuncSeparate(GLenum sRGB, GLenum dRGB, GLenum sA, GLenum dA) {
    DRIF_LOCK();
    drif::GLState &g = drif::G();
    if (!validBlendFactor(sRGB) || !validBlendFactor(dRGB) || !validBlendFactor(sA) || !validBlendFactor(dA)) {
        drif::setError(GL_INVALID_ENUM);
        return;
    }
    g.blendSrcRGB = sRGB; g.blendDstRGB = dRGB; g.blendSrcAlpha = sA; g.blendDstAlpha = dA;
}

void drif_glBlendEquation(GLenum mode) {
    DRIF_LOCK();
    if (!validBlendEq(mode)) { drif::setError(GL_INVALID_ENUM); return; }
    drif::GLState &g = drif::G();
    g.blendEqRGB = g.blendEqAlpha = mode;
}

void drif_glBlendEquationSeparate(GLenum modeRGB, GLenum modeAlpha) {
    DRIF_LOCK();
    if (!validBlendEq(modeRGB) || !validBlendEq(modeAlpha)) { drif::setError(GL_INVALID_ENUM); return; }
    drif::G().blendEqRGB = modeRGB;
    drif::G().blendEqAlpha = modeAlpha;
}

void drif_glBlendColor(GLclampf r, GLclampf g, GLclampf b, GLclampf a) {
    DRIF_LOCK();
    drif::GLState &s = drif::G();
    s.blendColor[0] = r; s.blendColor[1] = g; s.blendColor[2] = b; s.blendColor[3] = a;
}

void drif_glCullFace(GLenum mode) {
    DRIF_LOCK();
    if (mode != GL_FRONT && mode != GL_BACK && mode != GL_FRONT_AND_BACK) { drif::setError(GL_INVALID_ENUM); return; }
    drif::G().cullMode = mode;
}

void drif_glFrontFace(GLenum mode) {
    DRIF_LOCK();
    if (mode != GL_CW && mode != GL_CCW) { drif::setError(GL_INVALID_ENUM); return; }
    drif::G().frontFace = mode;
}

void drif_glViewport(GLint x, GLint y, GLsizei w, GLsizei h) {
    DRIF_LOCK();
    drif::GLState &g = drif::G();
    if (w < 0 || h < 0) { drif::setError(GL_INVALID_VALUE); return; }
    g.viewport[0] = x; g.viewport[1] = y; g.viewport[2] = w; g.viewport[3] = h;
}

void drif_glScissor(GLint x, GLint y, GLsizei w, GLsizei h) {
    DRIF_LOCK();
    drif::GLState &g = drif::G();
    if (w < 0 || h < 0) { drif::setError(GL_INVALID_VALUE); return; }
    g.scissor[0] = x; g.scissor[1] = y; g.scissor[2] = w; g.scissor[3] = h;
}

void drif_glLineWidth(GLfloat width) {
    DRIF_LOCK();
    if (width <= 0) { drif::setError(GL_INVALID_VALUE); return; }
    drif::G().lineWidth = width;
}

void drif_glHint(GLenum, GLenum) { DRIF_LOCK(); }
void drif_glPolygonOffset(GLfloat, GLfloat) { DRIF_LOCK(); }
void drif_glSampleCoverage(GLclampf, GLboolean) { DRIF_LOCK(); }
void drif_glFinish(void) { DRIF_LOCK(); }
void drif_glFlush(void) { DRIF_LOCK(); }
void drif_glReleaseShaderCompiler(void) { DRIF_LOCK(); }
void drif_glShaderBinary(GLsizei, const GLuint *, GLenum, const void *, GLsizei) { DRIF_LOCK(); }

void drif_glPixelStorei(GLenum pname, GLint param) {
    DRIF_LOCK();
    drif::GLState &g = drif::G();
    switch (pname) {
    case GL_PACK_ALIGNMENT:
        if (param != 1 && param != 2 && param != 4 && param != 8) { drif::setError(GL_INVALID_VALUE); return; }
        g.packAlignment = param;
        break;
    case GL_UNPACK_ALIGNMENT:
        if (param != 1 && param != 2 && param != 4 && param != 8) { drif::setError(GL_INVALID_VALUE); return; }
        g.unpackAlignment = param;
        break;
    default:
        drif::setError(GL_INVALID_ENUM);
        break;
    }
}

// stencil: tilstand gemmes, men testen er en no-op (altid passeret)
void drif_glStencilFunc(GLenum, GLint, GLuint) { DRIF_LOCK(); }
void drif_glStencilFuncSeparate(GLenum, GLenum, GLint, GLuint) { DRIF_LOCK(); }
void drif_glStencilMask(GLuint) { DRIF_LOCK(); }
void drif_glStencilMaskSeparate(GLenum, GLuint) { DRIF_LOCK(); }
void drif_glStencilOp(GLenum, GLenum, GLenum) { DRIF_LOCK(); }
void drif_glStencilOpSeparate(GLenum, GLenum, GLenum, GLenum) { DRIF_LOCK(); }

void drif_glClear(GLbitfield mask) {
    DRIF_LOCK();
    drif::GLState &g = drif::G();
    Target t = currentTarget();
    if (!t.color && (mask & GL_COLOR_BUFFER_BIT)) {
        if (g.boundFBO == 0 && !g.drawSurface) { drif::setError(GL_INVALID_FRAMEBUFFER_OPERATION); return; }
    }
    if (mask & GL_COLOR_BUFFER_BIT && t.color) {
        uint8_t r = toByteC(g.clearColor[0]), gg = toByteC(g.clearColor[1]),
                b = toByteC(g.clearColor[2]), a = toByteC(g.clearColor[3]);
        for (size_t i = 0; i < (size_t)t.w * t.h; ++i) {
            uint8_t *p = &t.color[i * 4];
            if (g.colorMask[0]) p[0] = r;
            if (g.colorMask[1]) p[1] = gg;
            if (g.colorMask[2]) p[2] = b;
            if (g.colorMask[3]) p[3] = a;
        }
    }
    if ((mask & GL_DEPTH_BUFFER_BIT) && t.hasDepth && g.depthMask) {
        std::fill(t.depth, t.depth + (size_t)t.w * t.h, g.clearDepth);
    }
    // stencil clear: no-op
}

void drif_glReadPixels(GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, void *pixels) {
    DRIF_LOCK();
    drif::GLState &g = drif::G();
    if (!pixels) { drif::setError(GL_INVALID_VALUE); return; }
    if (width < 0 || height < 0) { drif::setError(GL_INVALID_VALUE); return; }
    if (format != GL_RGBA && format != GL_RGB && format != GL_BGRA_EXT) { drif::setError(GL_INVALID_ENUM); return; }
    if (type != GL_UNSIGNED_BYTE) { drif::setError(GL_INVALID_OPERATION); return; }
    drif::Surface *surf = g.readSurface ? g.readSurface : g.drawSurface;
    Target t = (g.boundFBO == 0 && surf) ? surfaceTargetOf(surf) : currentTarget();
    if (!t.color) { drif::setError(GL_INVALID_FRAMEBUFFER_OPERATION); return; }
    int bpp = (format == GL_RGB) ? 3 : 4;
    GLsizei rowStride = ((width * bpp + g.packAlignment - 1) / g.packAlignment) * g.packAlignment;
    for (GLint row = 0; row < height; ++row) {
        int sy = y + row;
        if (sy < 0 || sy >= t.h) {
            std::memset((uint8_t *)pixels + (size_t)row * rowStride, 0, (size_t)width * bpp);
            continue;
        }
        uint8_t *dst = (uint8_t *)pixels + (size_t)row * rowStride;
        for (GLint col = 0; col < width; ++col) {
            int sx = x + col;
            const uint8_t *src = nullptr;
            uint8_t zero[4] = {0, 0, 0, 0};
            if (sx < 0 || sx >= t.w) src = zero;
            else src = &t.color[((size_t)sy * t.w + sx) * 4];
            if (format == GL_RGB) {
                dst[col * 3 + 0] = src[0];
                dst[col * 3 + 1] = src[1];
                dst[col * 3 + 2] = src[2];
            } else if (format == GL_BGRA_EXT) {
                dst[col * 4 + 0] = src[2];
                dst[col * 4 + 1] = src[1];
                dst[col * 4 + 2] = src[0];
                dst[col * 4 + 3] = src[3];
            } else {
                dst[col * 4 + 0] = src[0];
                dst[col * 4 + 1] = src[1];
                dst[col * 4 + 2] = src[2];
                dst[col * 4 + 3] = src[3];
            }
        }
    }
}

void drif_glDrawArrays(GLenum mode, GLint first, GLsizei count) {
    DRIF_LOCK();
    drif::drawPrimitives(mode, first, count, 0, nullptr);
}

void drif_glDrawElements(GLenum mode, GLsizei count, GLenum type, const void *indices) {
    DRIF_LOCK();
    if (count < 0) { drif::setError(GL_INVALID_VALUE); return; }
    if (type != GL_UNSIGNED_BYTE && type != GL_UNSIGNED_SHORT && type != GL_UNSIGNED_INT) {
        drif::setError(GL_INVALID_ENUM);
        return;
    }
    drif::drawPrimitives(mode, 0, count, type, indices);
}

// EGLImage mål (implementeret i egl.cpp)
namespace drif {
bool imageToTexture2D(void *image, TextureObj *tex);
bool imageToRenderbuffer(void *image, RenderbufferObj *rb);
}

void drif_glEGLImageTargetTexture2DOES(GLenum target, void *image) {
    DRIF_LOCK();
    drif::GLState &g = drif::G();
    if (target != GL_TEXTURE_2D) { drif::setError(GL_INVALID_ENUM); return; }
    int unit = (g.activeTexture - GL_TEXTURE0) & 15;
    auto it = g.textures.find(g.boundTex[unit]);
    if (it == g.textures.end() || !it->second || !image) { drif::setError(GL_INVALID_OPERATION); return; }
    if (!drif::imageToTexture2D(image, it->second.get())) drif::setError(GL_INVALID_OPERATION);
}

void drif_glEGLImageTargetRenderbufferStorageOES(GLenum target, void *image) {
    DRIF_LOCK();
    drif::GLState &g = drif::G();
    if (target != GL_RENDERBUFFER) { drif::setError(GL_INVALID_ENUM); return; }
    auto it = g.renderbuffers.find(g.boundRBO);
    if (it == g.renderbuffers.end() || !it->second || !image) { drif::setError(GL_INVALID_OPERATION); return; }
    if (!drif::imageToRenderbuffer(image, it->second.get())) drif::setError(GL_INVALID_OPERATION);
}
