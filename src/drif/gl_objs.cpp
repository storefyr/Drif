// Drif: GLES2-objekter del A — teksturer, buffere, renderbuffere, framebuffere.
#include "state.hpp"
#include "core_api.h"

#include <algorithm>
#include <cstring>
#include <mutex>

namespace drif {
std::recursive_mutex &drifMutex();
void setError(GLenum e);
Target currentTarget();
}

#define DRIF_LOCK() std::lock_guard<std::recursive_mutex> drifLock_(drif::drifMutex())

using namespace drif;

using namespace drif;

namespace {

// konverter pikselformat til RGBA8
bool convertToRGBA(GLenum format, GLenum type, GLsizei w, GLsizei h, const uint8_t *src,
                   std::vector<uint8_t> &out) {
    out.assign((size_t)w * h * 4, 0);
    if (!src) return true; // NULL data = tom
    for (GLsizei i = 0; i < w * h; ++i) {
        uint8_t *d = &out[(size_t)i * 4];
        switch (format) {
        case GL_RGBA:
            if (type == GL_UNSIGNED_BYTE) {
                std::memcpy(d, src + (size_t)i * 4, 4);
            } else if (type == GL_UNSIGNED_SHORT_4_4_4_4) {
                uint16_t v;
                std::memcpy(&v, src + (size_t)i * 2, 2);
                d[0] = (uint8_t)((v >> 12) & 0xF) * 17;
                d[1] = (uint8_t)((v >> 8) & 0xF) * 17;
                d[2] = (uint8_t)((v >> 4) & 0xF) * 17;
                d[3] = (uint8_t)(v & 0xF) * 17;
            } else if (type == GL_UNSIGNED_SHORT_5_5_5_1) {
                uint16_t v;
                std::memcpy(&v, src + (size_t)i * 2, 2);
                d[0] = (uint8_t)(((v >> 11) & 0x1F) * 255 / 31);
                d[1] = (uint8_t)(((v >> 6) & 0x1F) * 255 / 31);
                d[2] = (uint8_t)(((v >> 1) & 0x1F) * 255 / 31);
                d[3] = (v & 1) ? 255 : 0;
            } else return false;
            break;
        case GL_RGB:
            if (type == GL_UNSIGNED_BYTE) {
                d[0] = src[(size_t)i * 3 + 0];
                d[1] = src[(size_t)i * 3 + 1];
                d[2] = src[(size_t)i * 3 + 2];
                d[3] = 255;
            } else if (type == GL_UNSIGNED_SHORT_5_6_5) {
                uint16_t v;
                std::memcpy(&v, src + (size_t)i * 2, 2);
                d[0] = (uint8_t)(((v >> 11) & 0x1F) * 255 / 31);
                d[1] = (uint8_t)(((v >> 5) & 0x3F) * 255 / 63);
                d[2] = (uint8_t)((v & 0x1F) * 255 / 31);
                d[3] = 255;
            } else return false;
            break;
        case GL_BGRA_EXT:
            if (type != GL_UNSIGNED_BYTE) return false;
            d[0] = src[(size_t)i * 4 + 2];
            d[1] = src[(size_t)i * 4 + 1];
            d[2] = src[(size_t)i * 4 + 0];
            d[3] = src[(size_t)i * 4 + 3];
            break;
        case GL_LUMINANCE:
            if (type != GL_UNSIGNED_BYTE) return false;
            d[0] = d[1] = d[2] = src[i];
            d[3] = 255;
            break;
        case GL_LUMINANCE_ALPHA:
            if (type != GL_UNSIGNED_BYTE) return false;
            d[0] = d[1] = d[2] = src[(size_t)i * 2];
            d[3] = src[(size_t)i * 2 + 1];
            break;
        case GL_ALPHA:
            if (type != GL_UNSIGNED_BYTE) return false;
            d[3] = src[i];
            break;
        default:
            return false;
        }
    }
    return true;
}

void genMipmaps(TextureObj *t) {
    if (t->levels.empty() || t->levels[0].w <= 0) return;
    TexLevel cur = t->levels[0];
    while (cur.w > 1 || cur.h > 1) {
        TexLevel next;
        next.w = std::max(1, cur.w / 2);
        next.h = std::max(1, cur.h / 2);
        next.rgba.assign((size_t)next.w * next.h * 4, 0);
        for (int y = 0; y < next.h; ++y)
            for (int x = 0; x < next.w; ++x) {
                int sx = x * 2, sy = y * 2;
                uint32_t acc[4] = {0, 0, 0, 0};
                int cnt = 0;
                for (int dy = 0; dy < 2 && sy + dy < cur.h; ++dy)
                    for (int dx = 0; dx < 2 && sx + dx < cur.w; ++dx) {
                        const uint8_t *p = &cur.rgba[((size_t)(sy + dy) * cur.w + (sx + dx)) * 4];
                        for (int c = 0; c < 4; ++c) acc[c] += p[c];
                        ++cnt;
                    }
                uint8_t *d = &next.rgba[((size_t)y * next.w + x) * 4];
                for (int c = 0; c < 4; ++c) d[c] = (uint8_t)(acc[c] / cnt);
            }
        t->levels.push_back(std::move(next));
        cur = t->levels.back();
    }
}

TextureObj *boundTex2D(GLState &g) {
    int unit = (g.activeTexture - GL_TEXTURE0) & 15;
    auto it = g.textures.find(g.boundTex[unit]);
    return (it != g.textures.end()) ? it->second.get() : nullptr;
}

bool validTexInternal(GLint internalformat) {
    return internalformat == GL_RGBA || internalformat == GL_RGB || internalformat == GL_RGBA8 ||
           internalformat == GL_RGB8 || internalformat == GL_ALPHA || internalformat == GL_ALPHA8 ||
           internalformat == GL_LUMINANCE || internalformat == GL_LUMINANCE_ALPHA;
}

} // namespace

// ---------------- teksturer ----------------
void drif_glGenTextures(GLsizei n, GLuint *textures) {
    DRIF_LOCK();
    if (n <= 0 || !textures) { if (n < 0) setError(GL_INVALID_VALUE); return; }
    GLState &g = G();
    for (GLsizei i = 0; i < n; ++i) {
        GLuint id = g.genName();
        g.textures[id] = std::make_unique<TextureObj>();
        textures[i] = id;
    }
}

void drif_glDeleteTextures(GLsizei n, const GLuint *textures) {
    DRIF_LOCK();
    if (n < 0 || !textures) { if (n < 0) setError(GL_INVALID_VALUE); return; }
    GLState &g = G();
    for (GLsizei i = 0; i < n; ++i) {
        GLuint id = textures[i];
        if (id == 0) continue;
        g.textures.erase(id);
        for (int u = 0; u < 16; ++u)
            if (g.boundTex[u] == id) g.boundTex[u] = 0;
        for (auto &kv : g.framebuffers)
            if (kv.second && kv.second->colorTex == (int)id) kv.second->colorTex = 0;
    }
}

void drif_glBindTexture(GLenum target, GLuint texture) {
    DRIF_LOCK();
    GLState &g = G();
    if (target != GL_TEXTURE_2D && target != GL_TEXTURE_CUBE_MAP) { setError(GL_INVALID_ENUM); return; }
    if (texture != 0 && g.textures.find(texture) == g.textures.end()) { setError(GL_INVALID_OPERATION); return; }
    int unit = (g.activeTexture - GL_TEXTURE0) & 15;
    g.boundTex[unit] = texture;
    if (texture) g.textures[texture]->target = target;
}

GLboolean drif_glIsTexture(GLuint texture) {
    DRIF_LOCK();
    return G().textures.find(texture) != G().textures.end() ? GL_TRUE : GL_FALSE;
}

void drif_glActiveTexture(GLenum texture) {
    DRIF_LOCK();
    if (texture < GL_TEXTURE0 || texture > GL_TEXTURE0 + 15) { setError(GL_INVALID_ENUM); return; }
    G().activeTexture = texture;
}

void drif_glTexImage2D(GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height,
                       GLint border, GLenum format, GLenum type, const void *pixels) {
    DRIF_LOCK();
    GLState &g = G();
    if (target != GL_TEXTURE_2D) { setError(GL_INVALID_ENUM); return; }
    if (level < 0 || width < 0 || height < 0 || width > 4096 || height > 4096) { setError(GL_INVALID_VALUE); return; }
    if (border != 0) { setError(GL_INVALID_VALUE); return; }
    if (!validTexInternal(internalformat)) { setError(GL_INVALID_ENUM); return; }
    TextureObj *t = boundTex2D(g);
    if (!t) { setError(GL_INVALID_OPERATION); return; }
    if ((GLsizei)t->levels.size() <= level) t->levels.resize((size_t)level + 1);
    TexLevel &lv = t->levels[(size_t)level];
    lv.w = width;
    lv.h = height;
    if (!convertToRGBA(format, type, width, height, (const uint8_t *)pixels, lv.rgba)) {
        setError(GL_INVALID_OPERATION);
        lv.w = lv.h = 0;
        lv.rgba.clear();
        return;
    }
    if (level == 0) {
        t->hasLevel0 = true;
        if (t->genMipmap && level == 0) {
            t->levels.resize(1);
            genMipmaps(t);
        }
    }
}

void drif_glTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width,
                          GLsizei height, GLenum format, GLenum type, const void *pixels) {
    DRIF_LOCK();
    GLState &g = G();
    if (target != GL_TEXTURE_2D) { setError(GL_INVALID_ENUM); return; }
    TextureObj *t = boundTex2D(g);
    if (!t || level < 0 || (GLsizei)t->levels.size() <= level) { setError(GL_INVALID_OPERATION); return; }
    TexLevel &lv = t->levels[(size_t)level];
    if (xoffset < 0 || yoffset < 0 || width < 0 || height < 0 || xoffset + width > lv.w || yoffset + height > lv.h) {
        setError(GL_INVALID_VALUE);
        return;
    }
    std::vector<uint8_t> tmp;
    if (!convertToRGBA(format, type, width, height, (const uint8_t *)pixels, tmp)) { setError(GL_INVALID_OPERATION); return; }
    for (GLsizei y = 0; y < height; ++y)
        std::memcpy(&lv.rgba[((size_t)(yoffset + y) * lv.w + xoffset) * 4], &tmp[(size_t)y * width * 4],
                    (size_t)width * 4);
}

void drif_glGenerateMipmap(GLenum target) {
    DRIF_LOCK();
    if (target != GL_TEXTURE_2D) { setError(GL_INVALID_ENUM); return; }
    TextureObj *t = boundTex2D(G());
    if (!t || !t->hasLevel0) { setError(GL_INVALID_OPERATION); return; }
    t->levels.resize(1);
    genMipmaps(t);
}

void drif_glCopyTexImage2D(GLenum target, GLint level, GLenum internalformat, GLint x, GLint y, GLsizei width,
                           GLsizei height, GLint border) {
    DRIF_LOCK();
    GLState &g = G();
    if (target != GL_TEXTURE_2D || border != 0) { setError(GL_INVALID_VALUE); return; }
    if (!validTexInternal((GLint)internalformat)) { setError(GL_INVALID_ENUM); return; }
    TextureObj *t = boundTex2D(g);
    if (!t) { setError(GL_INVALID_OPERATION); return; }
    Target src = currentTarget();
    if (!src.color) { setError(GL_INVALID_FRAMEBUFFER_OPERATION); return; }
    if ((GLsizei)t->levels.size() <= level) t->levels.resize((size_t)level + 1);
    TexLevel &lv = t->levels[(size_t)level];
    lv.w = width;
    lv.h = height;
    lv.rgba.assign((size_t)width * height * 4, 0);
    for (GLsizei row = 0; row < height; ++row) {
        int sy = y + row;
        for (GLsizei col = 0; col < width; ++col) {
            int sx = x + col;
            const uint8_t *s = (sx < 0 || sx >= src.w || sy < 0 || sy >= src.h)
                                   ? nullptr
                                   : &src.color[((size_t)sy * src.w + sx) * 4];
            uint8_t *d = &lv.rgba[((size_t)row * width + col) * 4];
            if (s) std::memcpy(d, s, 4);
        }
    }
    if (level == 0) t->hasLevel0 = true;
}

void drif_glCopyTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint x, GLint y,
                              GLsizei width, GLsizei height) {
    DRIF_LOCK();
    if (target != GL_TEXTURE_2D) { setError(GL_INVALID_ENUM); return; }
    TextureObj *t = boundTex2D(G());
    if (!t || level < 0 || (GLsizei)t->levels.size() <= level) { setError(GL_INVALID_OPERATION); return; }
    TexLevel &lv = t->levels[(size_t)level];
    Target src = currentTarget();
    if (!src.color) { setError(GL_INVALID_FRAMEBUFFER_OPERATION); return; }
    for (GLsizei row = 0; row < height; ++row) {
        int sy = y + row;
        for (GLsizei col = 0; col < width; ++col) {
            int sx = x + col;
            if (sx < 0 || sx >= src.w || sy < 0 || sy >= src.h || xoffset + col >= lv.w || yoffset + row >= lv.h)
                continue;
            std::memcpy(&lv.rgba[((size_t)(yoffset + row) * lv.w + (xoffset + col)) * 4],
                        &src.color[((size_t)sy * src.w + sx) * 4], 4);
        }
    }
}

void drif_glCompressedTexImage2D(GLenum, GLint, GLenum, GLsizei, GLsizei, GLint, GLsizei, const void *) {
    DRIF_LOCK();
    setError(GL_INVALID_ENUM);
}
void drif_glCompressedTexSubImage2D(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLsizei, const void *) {
    DRIF_LOCK();
    setError(GL_INVALID_ENUM);
}

namespace {
bool validMinFilter(GLenum f) {
    return f == GL_NEAREST || f == GL_LINEAR || f == GL_NEAREST_MIPMAP_NEAREST ||
           f == GL_LINEAR_MIPMAP_NEAREST || f == GL_NEAREST_MIPMAP_LINEAR || f == GL_LINEAR_MIPMAP_LINEAR;
}
bool validWrap(GLenum f) {
    return f == GL_REPEAT || f == GL_CLAMP_TO_EDGE || f == GL_MIRRORED_REPEAT;
}
void setTexParam(TextureObj *t, GLenum pname, GLint v) {
    switch (pname) {
    case GL_TEXTURE_MIN_FILTER: if (validMinFilter((GLenum)v)) t->minFilter = (GLenum)v; else setError(GL_INVALID_ENUM); break;
    case GL_TEXTURE_MAG_FILTER:
        if (v == GL_NEAREST || v == GL_LINEAR) t->magFilter = (GLenum)v;
        else setError(GL_INVALID_ENUM);
        break;
    case GL_TEXTURE_WRAP_S: if (validWrap((GLenum)v)) t->wrapS = (GLenum)v; else setError(GL_INVALID_ENUM); break;
    case GL_TEXTURE_WRAP_T: if (validWrap((GLenum)v)) t->wrapT = (GLenum)v; else setError(GL_INVALID_ENUM); break;
    case GL_GENERATE_MIPMAP: t->genMipmap = v != 0; break;
    default: setError(GL_INVALID_ENUM); break;
    }
}
}

void drif_glTexParameteri(GLenum target, GLenum pname, GLint param) {
    DRIF_LOCK();
    if (target != GL_TEXTURE_2D) { setError(GL_INVALID_ENUM); return; }
    TextureObj *t = boundTex2D(G());
    if (!t) { setError(GL_INVALID_OPERATION); return; }
    setTexParam(t, pname, param);
}
void drif_glTexParameterf(GLenum target, GLenum pname, GLfloat param) {
    DRIF_LOCK();
    drif_glTexParameteri(target, pname, (GLint)param);
}
void drif_glTexParameteriv(GLenum target, GLenum pname, const GLint *params) {
    DRIF_LOCK();
    if (params) drif_glTexParameteri(target, pname, params[0]);
}
void drif_glTexParameterfv(GLenum target, GLenum pname, const GLfloat *params) {
    DRIF_LOCK();
    if (params) drif_glTexParameteri(target, pname, (GLint)params[0]);
}

void drif_glGetTexParameteriv(GLenum target, GLenum pname, GLint *params) {
    DRIF_LOCK();
    if (!params) return;
    TextureObj *t = (target == GL_TEXTURE_2D) ? boundTex2D(G()) : nullptr;
    if (!t) { setError(GL_INVALID_OPERATION); return; }
    switch (pname) {
    case GL_TEXTURE_MIN_FILTER: *params = (GLint)t->minFilter; break;
    case GL_TEXTURE_MAG_FILTER: *params = (GLint)t->magFilter; break;
    case GL_TEXTURE_WRAP_S: *params = (GLint)t->wrapS; break;
    case GL_TEXTURE_WRAP_T: *params = (GLint)t->wrapT; break;
    default: setError(GL_INVALID_ENUM); break;
    }
}
void drif_glGetTexParameterfv(GLenum target, GLenum pname, GLfloat *params) {
    DRIF_LOCK();
    GLint v = 0;
    drif_glGetTexParameteriv(target, pname, &v);
    if (params) *params = (GLfloat)v;
}

// ---------------- buffere ----------------
void drif_glGenBuffers(GLsizei n, GLuint *buffers) {
    DRIF_LOCK();
    if (n <= 0 || !buffers) { if (n < 0) setError(GL_INVALID_VALUE); return; }
    GLState &g = G();
    for (GLsizei i = 0; i < n; ++i) {
        GLuint id = g.genName();
        g.buffers[id] = std::make_unique<BufferObj>();
        buffers[i] = id;
    }
}
void drif_glDeleteBuffers(GLsizei n, const GLuint *buffers) {
    DRIF_LOCK();
    if (n < 0 || !buffers) { if (n < 0) setError(GL_INVALID_VALUE); return; }
    GLState &g = G();
    for (GLsizei i = 0; i < n; ++i) {
        if (buffers[i] == 0) continue;
        g.buffers.erase(buffers[i]);
        if (g.boundArrayBuffer == buffers[i]) g.boundArrayBuffer = 0;
        if (g.boundElementBuffer == buffers[i]) g.boundElementBuffer = 0;
    }
}
void drif_glBindBuffer(GLenum target, GLuint buffer) {
    DRIF_LOCK();
    GLState &g = G();
    if (target != GL_ARRAY_BUFFER && target != GL_ELEMENT_ARRAY_BUFFER) { setError(GL_INVALID_ENUM); return; }
    if (buffer != 0 && g.buffers.find(buffer) == g.buffers.end()) { setError(GL_INVALID_OPERATION); return; }
    if (target == GL_ARRAY_BUFFER) g.boundArrayBuffer = buffer;
    else g.boundElementBuffer = buffer;
}
GLboolean drif_glIsBuffer(GLuint buffer) {
    DRIF_LOCK();
    return G().buffers.find(buffer) != G().buffers.end() ? GL_TRUE : GL_FALSE;
}
void drif_glBufferData(GLenum target, GLsizeiptr size, const void *data, GLenum usage) {
    DRIF_LOCK();
    GLState &g = G();
    if (target != GL_ARRAY_BUFFER && target != GL_ELEMENT_ARRAY_BUFFER) { setError(GL_INVALID_ENUM); return; }
    if (size < 0) { setError(GL_INVALID_VALUE); return; }
    if (usage != GL_STREAM_DRAW && usage != GL_STATIC_DRAW && usage != GL_DYNAMIC_DRAW) { setError(GL_INVALID_ENUM); return; }
    GLuint id = target == GL_ARRAY_BUFFER ? g.boundArrayBuffer : g.boundElementBuffer;
    auto it = g.buffers.find(id);
    if (it == g.buffers.end()) { setError(GL_INVALID_OPERATION); return; }
    it->second->usage = usage;
    it->second->data.assign((size_t)size, 0);
    if (data && size > 0) std::memcpy(it->second->data.data(), data, (size_t)size);
}
void drif_glBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const void *data) {
    DRIF_LOCK();
    GLState &g = G();
    if (target != GL_ARRAY_BUFFER && target != GL_ELEMENT_ARRAY_BUFFER) { setError(GL_INVALID_ENUM); return; }
    GLuint id = target == GL_ARRAY_BUFFER ? g.boundArrayBuffer : g.boundElementBuffer;
    auto it = g.buffers.find(id);
    if (it == g.buffers.end() || !data) { setError(GL_INVALID_OPERATION); return; }
    if (offset < 0 || size < 0 || offset + size > (GLintptr)it->second->data.size()) { setError(GL_INVALID_VALUE); return; }
    std::memcpy(it->second->data.data() + offset, data, (size_t)size);
}
void drif_glGetBufferParameteriv(GLenum target, GLenum pname, GLint *params) {
    DRIF_LOCK();
    GLState &g = G();
    if (target != GL_ARRAY_BUFFER && target != GL_ELEMENT_ARRAY_BUFFER) { setError(GL_INVALID_ENUM); return; }
    GLuint id = target == GL_ARRAY_BUFFER ? g.boundArrayBuffer : g.boundElementBuffer;
    auto it = g.buffers.find(id);
    if (it == g.buffers.end() || !params) { setError(GL_INVALID_OPERATION); return; }
    switch (pname) {
    case GL_BUFFER_SIZE: *params = (GLint)it->second->data.size(); break;
    case GL_BUFFER_USAGE: *params = (GLint)it->second->usage; break;
    default: setError(GL_INVALID_ENUM); break;
    }
}

// ---------------- renderbuffere ----------------
void drif_glGenRenderbuffers(GLsizei n, GLuint *renderbuffers) {
    DRIF_LOCK();
    if (n <= 0 || !renderbuffers) { if (n < 0) setError(GL_INVALID_VALUE); return; }
    GLState &g = G();
    for (GLsizei i = 0; i < n; ++i) {
        GLuint id = g.genName();
        g.renderbuffers[id] = std::make_unique<RenderbufferObj>();
        renderbuffers[i] = id;
    }
}
void drif_glDeleteRenderbuffers(GLsizei n, const GLuint *renderbuffers) {
    DRIF_LOCK();
    if (n < 0 || !renderbuffers) { if (n < 0) setError(GL_INVALID_VALUE); return; }
    GLState &g = G();
    for (GLsizei i = 0; i < n; ++i) {
        if (renderbuffers[i] == 0) continue;
        g.renderbuffers.erase(renderbuffers[i]);
        if (g.boundRBO == renderbuffers[i]) g.boundRBO = 0;
        for (auto &kv : g.framebuffers)
            if (kv.second) {
                if (kv.second->colorRb == (int)renderbuffers[i]) kv.second->colorRb = 0;
                if (kv.second->depthRb == (int)renderbuffers[i]) kv.second->depthRb = 0;
            }
    }
}
void drif_glBindRenderbuffer(GLenum target, GLuint renderbuffer) {
    DRIF_LOCK();
    GLState &g = G();
    if (target != GL_RENDERBUFFER) { setError(GL_INVALID_ENUM); return; }
    if (renderbuffer != 0 && g.renderbuffers.find(renderbuffer) == g.renderbuffers.end()) { setError(GL_INVALID_OPERATION); return; }
    g.boundRBO = renderbuffer;
}
GLboolean drif_glIsRenderbuffer(GLuint rb) {
    DRIF_LOCK();
    return G().renderbuffers.find(rb) != G().renderbuffers.end() ? GL_TRUE : GL_FALSE;
}
void drif_glRenderbufferStorage(GLenum target, GLenum internalformat, GLsizei width, GLsizei height) {
    DRIF_LOCK();
    GLState &g = G();
    if (target != GL_RENDERBUFFER) { setError(GL_INVALID_ENUM); return; }
    if (width < 0 || height < 0 || width > 4096 || height > 4096) { setError(GL_INVALID_VALUE); return; }
    auto it = g.renderbuffers.find(g.boundRBO);
    if (it == g.renderbuffers.end()) { setError(GL_INVALID_OPERATION); return; }
    RenderbufferObj *rb = it->second.get();
    rb->w = width;
    rb->h = height;
    rb->internalformat = internalformat;
    if (internalformat == GL_DEPTH_COMPONENT16 || internalformat == GL_DEPTH_COMPONENT24) {
        rb->isDepth = true;
        rb->depth.assign((size_t)width * height, 1.0f);
        rb->color.clear();
    } else if (internalformat == GL_STENCIL_INDEX8) {
        rb->isDepth = false;
        rb->color.assign((size_t)width * height * 4, 0);
        rb->depth.clear();
    } else {
        rb->isDepth = false;
        rb->color.assign((size_t)width * height * 4, 0);
        rb->depth.clear();
    }
}
void drif_glGetRenderbufferParameteriv(GLenum target, GLenum pname, GLint *params) {
    DRIF_LOCK();
    GLState &g = G();
    if (target != GL_RENDERBUFFER || !params) { setError(GL_INVALID_ENUM); return; }
    auto it = g.renderbuffers.find(g.boundRBO);
    if (it == g.renderbuffers.end()) { setError(GL_INVALID_OPERATION); return; }
    switch (pname) {
    case GL_RENDERBUFFER_WIDTH: *params = it->second->w; break;
    case GL_RENDERBUFFER_HEIGHT: *params = it->second->h; break;
    case GL_RENDERBUFFER_INTERNAL_FORMAT: *params = (GLint)it->second->internalformat; break;
    default: setError(GL_INVALID_ENUM); break;
    }
}

// ---------------- framebuffere ----------------
void drif_glGenFramebuffers(GLsizei n, GLuint *framebuffers) {
    DRIF_LOCK();
    if (n <= 0 || !framebuffers) { if (n < 0) setError(GL_INVALID_VALUE); return; }
    GLState &g = G();
    for (GLsizei i = 0; i < n; ++i) {
        GLuint id = g.genName();
        g.framebuffers[id] = std::make_unique<FramebufferObj>();
        framebuffers[i] = id;
    }
}
void drif_glDeleteFramebuffers(GLsizei n, const GLuint *framebuffers) {
    DRIF_LOCK();
    if (n < 0 || !framebuffers) { if (n < 0) setError(GL_INVALID_VALUE); return; }
    GLState &g = G();
    for (GLsizei i = 0; i < n; ++i) {
        if (framebuffers[i] == 0) continue;
        g.framebuffers.erase(framebuffers[i]);
        if (g.boundFBO == framebuffers[i]) g.boundFBO = 0;
    }
}
void drif_glBindFramebuffer(GLenum target, GLuint framebuffer) {
    DRIF_LOCK();
    GLState &g = G();
    if (target != GL_FRAMEBUFFER) { setError(GL_INVALID_ENUM); return; }
    if (framebuffer != 0 && g.framebuffers.find(framebuffer) == g.framebuffers.end()) { setError(GL_INVALID_OPERATION); return; }
    g.boundFBO = framebuffer;
}
GLboolean drif_glIsFramebuffer(GLuint fb) {
    DRIF_LOCK();
    return G().framebuffers.find(fb) != G().framebuffers.end() ? GL_TRUE : GL_FALSE;
}
void drif_glFramebufferTexture2D(GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level) {
    DRIF_LOCK();
    GLState &g = G();
    if (target != GL_FRAMEBUFFER) { setError(GL_INVALID_ENUM); return; }
    auto it = g.framebuffers.find(g.boundFBO);
    if (it == g.framebuffers.end()) { setError(GL_INVALID_OPERATION); return; }
    FramebufferObj *fbo = it->second.get();
    if (attachment == GL_COLOR_ATTACHMENT0) {
        if (texture != 0 && g.textures.find(texture) == g.textures.end()) { setError(GL_INVALID_OPERATION); return; }
        if (textarget != GL_TEXTURE_2D) { setError(GL_INVALID_ENUM); return; }
        fbo->colorTex = (int)texture;
        fbo->colorTexTarget = textarget;
        fbo->colorTexLevel = level;
        if (texture == 0) fbo->colorRb = 0;
    } else if (attachment == GL_DEPTH_ATTACHMENT || attachment == GL_STENCIL_ATTACHMENT) {
        // kun renderbuffer understøttes som dybde/stencil i GLES2 uden OES_depth_texture
        setError(GL_INVALID_OPERATION);
    } else {
        setError(GL_INVALID_ENUM);
    }
}
void drif_glFramebufferRenderbuffer(GLenum target, GLenum attachment, GLenum renderbuffertarget, GLuint renderbuffer) {
    DRIF_LOCK();
    GLState &g = G();
    if (target != GL_FRAMEBUFFER || renderbuffertarget != GL_RENDERBUFFER) { setError(GL_INVALID_ENUM); return; }
    auto it = g.framebuffers.find(g.boundFBO);
    if (it == g.framebuffers.end()) { setError(GL_INVALID_OPERATION); return; }
    if (renderbuffer != 0 && g.renderbuffers.find(renderbuffer) == g.renderbuffers.end()) { setError(GL_INVALID_OPERATION); return; }
    FramebufferObj *fbo = it->second.get();
    switch (attachment) {
    case GL_COLOR_ATTACHMENT0:
        fbo->colorRb = (int)renderbuffer;
        if (renderbuffer == 0) fbo->colorTex = 0;
        break;
    case GL_DEPTH_ATTACHMENT: fbo->depthRb = (int)renderbuffer; break;
    case GL_STENCIL_ATTACHMENT: fbo->stencilRb = (int)renderbuffer; break;
    default: setError(GL_INVALID_ENUM); break;
    }
}
GLenum drif_glCheckFramebufferStatus(GLenum target) {
    DRIF_LOCK();
    GLState &g = G();
    if (target != GL_FRAMEBUFFER) { setError(GL_INVALID_ENUM); return 0; }
    if (g.boundFBO == 0) {
        return g.drawSurface ? GL_FRAMEBUFFER_COMPLETE : GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT;
    }
    auto it = g.framebuffers.find(g.boundFBO);
    if (it == g.framebuffers.end()) { setError(GL_INVALID_OPERATION); return 0; }
    FramebufferObj *fbo = it->second.get();
    int w = 0, h = 0;
    if (fbo->colorRb) {
        auto rb = g.renderbuffers.find((GLuint)fbo->colorRb);
        if (rb != g.renderbuffers.end() && rb->second) { w = rb->second->w; h = rb->second->h; }
    } else if (fbo->colorTex) {
        auto tx = g.textures.find((GLuint)fbo->colorTex);
        if (tx != g.textures.end() && fbo->colorTexLevel < (int)tx->second->levels.size()) {
            w = tx->second->levels[(size_t)fbo->colorTexLevel].w;
            h = tx->second->levels[(size_t)fbo->colorTexLevel].h;
        }
    }
    if (w <= 0 || h <= 0) return GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT;
    if (fbo->depthRb) {
        auto rb = g.renderbuffers.find((GLuint)fbo->depthRb);
        if (rb == g.renderbuffers.end() || !rb->second || rb->second->w != w || rb->second->h != h)
            return GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT;
    }
    return GL_FRAMEBUFFER_COMPLETE;
}
void drif_glGetFramebufferAttachmentParameteriv(GLenum target, GLenum attachment, GLenum pname, GLint *params) {
    DRIF_LOCK();
    GLState &g = G();
    if (target != GL_FRAMEBUFFER || !params) { setError(GL_INVALID_ENUM); return; }
    if (g.boundFBO == 0) {
        if (pname == GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE) *params = g.drawSurface ? GL_TEXTURE : GL_NONE;
        else setError(GL_INVALID_ENUM);
        return;
    }
    auto it = g.framebuffers.find(g.boundFBO);
    if (it == g.framebuffers.end()) { setError(GL_INVALID_OPERATION); return; }
    FramebufferObj *fbo = it->second.get();
    bool isColor = attachment == GL_COLOR_ATTACHMENT0;
    bool isDepth = attachment == GL_DEPTH_ATTACHMENT;
    if (!isColor && !isDepth) { setError(GL_INVALID_ENUM); return; }
    switch (pname) {
    case GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE:
        if (isColor) *params = fbo->colorRb ? GL_RENDERBUFFER : (fbo->colorTex ? GL_TEXTURE : GL_NONE);
        else *params = fbo->depthRb ? GL_RENDERBUFFER : GL_NONE;
        break;
    case GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME:
        if (isColor) *params = fbo->colorRb ? fbo->colorRb : fbo->colorTex;
        else *params = fbo->depthRb;
        break;
    case GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LEVEL:
        *params = isColor ? fbo->colorTexLevel : 0;
        break;
    default:
        setError(GL_INVALID_ENUM);
        break;
    }
}
// Drif: GLES2-objekter del B — shaders, programmer, uniforms, attributter.
#include "state.hpp"

#include <algorithm>
#include <cstring>
#include <mutex>

namespace drif {
std::recursive_mutex &drifMutex();
void setError(GLenum e);
}

#define DRIF_LOCK() std::lock_guard<std::recursive_mutex> drifLock_(drif::drifMutex())

using namespace drif;

using namespace drif;

namespace {

std::string baseName(const char *n) {
    std::string s = n ? n : "";
    auto pos = s.find('[');
    if (pos != std::string::npos) s = s.substr(0, pos);
    return s;
}

GLenum typeToGLEnum(const std::string &t) {
    if (t == "float") return GL_FLOAT;
    if (t == "int") return GL_INT;
    if (t == "bool") return GL_BOOL;
    if (t == "vec2") return GL_FLOAT_VEC2;
    if (t == "vec3") return GL_FLOAT_VEC3;
    if (t == "vec4") return GL_FLOAT_VEC4;
    if (t == "mat2") return GL_FLOAT_MAT2;
    if (t == "mat3") return GL_FLOAT_MAT3;
    if (t == "mat4") return GL_FLOAT_MAT4;
    if (t == "sampler2D") return GL_SAMPLER_2D;
    if (t == "samplerCube") return GL_SAMPLER_CUBE;
    return GL_FLOAT;
}

void copyStr2(GLchar *dst, GLsizei bufSize, GLsizei *length, const std::string &src) {
    size_t n = src.size();
    if (length) *length = (GLsizei)n;
    if (dst && bufSize > 0) {
        size_t cpy = std::min((size_t)(bufSize - 1), n);
        std::memcpy(dst, src.data(), cpy);
        dst[cpy] = '\0';
    }
}

ProgramObj *curProgram(GLState &g) {
    auto it = g.programs.find(g.currentProgram);
    return it != g.programs.end() ? it->second.get() : nullptr;
}

// skriv en uniform-værdi (håndterer både enkelt og array)
void setUniformValue(LinkedProgram &lp, int loc, const std::string &type, int arraySize,
                     const float *vals, int count, bool isInt) {
    if (loc < 0 || loc >= (int)lp.uniformValues.size()) return;
    Value &v = lp.uniformValues[(size_t)loc];
    int arity = 1;
    Value::T vt = Value::FLOAT;
    if (type == "vec2") { vt = Value::VEC2; arity = 2; }
    else if (type == "vec3") { vt = Value::VEC3; arity = 3; }
    else if (type == "vec4") { vt = Value::VEC4; arity = 4; }
    else if (type == "mat2") { vt = Value::MAT2; arity = 4; }
    else if (type == "mat3") { vt = Value::MAT3; arity = 9; }
    else if (type == "mat4") { vt = Value::MAT4; arity = 16; }
    else if (type == "int" || type == "sampler2D" || type == "samplerCube") { vt = Value::INT; arity = 1; }
    else if (type == "bool") { vt = Value::BOOL; arity = 1; }
    if (arraySize > 1) {
        if (v.t != Value::ARRAY) {
            v.t = Value::ARRAY;
            v.elemType = vt;
            v.elems.assign((size_t)arraySize, Value::makeFloat(0));
        }
        for (int i = 0; i < count && i < arraySize; ++i) {
            Value e;
            e.t = vt;
            if (isInt) {
                int x = (int)vals[i];
                e = Value::makeInt(x);
                if (type == "sampler2D" || type == "samplerCube") { e.t = Value::SAMPLER; e.sampler = x; }
            } else {
                if (vt == Value::MAT2 || vt == Value::MAT3 || vt == Value::MAT4) {
                    e.m.assign(vals + (size_t)i * arity, vals + (size_t)(i + 1) * arity);
                } else if (vt == Value::VEC2 || vt == Value::VEC3 || vt == Value::VEC4) {
                    for (int c = 0; c < arity; ++c) e.c[(size_t)c] = vals[(size_t)i * arity + c];
                } else if (vt == Value::BOOL) {
                    e = Value::makeBool(vals[i] != 0.f);
                } else {
                    e = Value::makeFloat(vals[(size_t)i * arity]);
                }
            }
            v.elems[(size_t)i] = e;
        }
        return;
    }
    if (isInt) {
        int x = (int)vals[0];
        if (type == "sampler2D" || type == "samplerCube") {
            v.t = Value::SAMPLER;
            v.sampler = x;
        } else {
            v = Value::makeInt(x);
        }
        return;
    }
    if (vt == Value::MAT2 || vt == Value::MAT3 || vt == Value::MAT4) {
        v.t = vt;
        v.m.assign(vals, vals + arity);
    } else if (vt == Value::VEC2 || vt == Value::VEC3 || vt == Value::VEC4) {
        v.t = vt;
        for (int c = 0; c < arity; ++c) v.c[(size_t)c] = vals[c];
    } else if (vt == Value::BOOL) {
        v = Value::makeBool(vals[0] != 0.f);
    } else {
        v = Value::makeFloat(vals[0]);
    }
}

} // namespace

// ---------------- shaders ----------------
GLuint drif_glCreateShader(GLenum type) {
    DRIF_LOCK();
    if (type != GL_VERTEX_SHADER && type != GL_FRAGMENT_SHADER) { setError(GL_INVALID_ENUM); return 0; }
    GLState &g = G();
    GLuint id = g.genName();
    auto s = std::make_unique<ShaderObj>();
    s->type = type;
    g.shaders[id] = std::move(s);
    return id;
}

void drif_glShaderSource(GLuint shader, GLsizei count, const GLchar *const *string, const GLint *length) {
    DRIF_LOCK();
    auto it = G().shaders.find(shader);
    if (it == G().shaders.end() || count < 0) { setError(GL_INVALID_VALUE); return; }
    std::string src;
    for (GLsizei i = 0; i < count; ++i) {
        if (!string[i]) continue;
        if (length && length[i] >= 0) src.append(string[i], (size_t)length[i]);
        else src.append(string[i]);
    }
    it->second->source = src;
}

void drif_glCompileShader(GLuint shader) {
    DRIF_LOCK();
    auto it = G().shaders.find(shader);
    if (it == G().shaders.end()) { setError(GL_INVALID_VALUE); return; }
    ShaderObj *s = it->second.get();
    std::string err;
    bool ok = compileShader(s->source, s->type == GL_VERTEX_SHADER, s->ast, err);
    s->compiled = ok;
    s->infoLog = ok ? "" : err;
    if (!ok) setError(GL_INVALID_VALUE);
}

void drif_glGetShaderiv(GLuint shader, GLenum pname, GLint *params) {
    DRIF_LOCK();
    auto it = G().shaders.find(shader);
    if (it == G().shaders.end() || !params) { setError(GL_INVALID_VALUE); return; }
    ShaderObj *s = it->second.get();
    switch (pname) {
    case GL_SHADER_TYPE: *params = (GLint)s->type; break;
    case GL_COMPILE_STATUS: *params = s->compiled ? GL_TRUE : GL_FALSE; break;
    case GL_DELETE_STATUS: *params = GL_FALSE; break;
    case GL_INFO_LOG_LENGTH: *params = (GLint)s->infoLog.size() + 1; break;
    case GL_SHADER_SOURCE_LENGTH: *params = (GLint)s->source.size() + 1; break;
    default: setError(GL_INVALID_ENUM); break;
    }
}

void drif_glGetShaderInfoLog(GLuint shader, GLsizei bufSize, GLsizei *length, GLchar *infoLog) {
    DRIF_LOCK();
    auto it = G().shaders.find(shader);
    if (it == G().shaders.end()) { setError(GL_INVALID_VALUE); return; }
    copyStr2(infoLog, bufSize, length, it->second->infoLog);
}

void drif_glGetShaderSource(GLuint shader, GLsizei bufSize, GLsizei *length, GLchar *source) {
    DRIF_LOCK();
    auto it = G().shaders.find(shader);
    if (it == G().shaders.end()) { setError(GL_INVALID_VALUE); return; }
    copyStr2(source, bufSize, length, it->second->source);
}

void drif_glDeleteShader(GLuint shader) {
    DRIF_LOCK();
    GLState &g = G();
    auto it = g.shaders.find(shader);
    if (it == g.shaders.end()) return;
    for (auto &kv : g.programs)
        if (kv.second) {
            auto &a = kv.second->attached;
            a.erase(std::remove(a.begin(), a.end(), shader), a.end());
        }
    g.shaders.erase(it);
}

GLboolean drif_glIsShader(GLuint shader) {
    DRIF_LOCK();
    return G().shaders.find(shader) != G().shaders.end() ? GL_TRUE : GL_FALSE;
}

void drif_glGetShaderPrecisionFormat(GLenum shadertype, GLenum precisiontype, GLint *range, GLint *precision) {
    DRIF_LOCK();
    if (shadertype != GL_VERTEX_SHADER && shadertype != GL_FRAGMENT_SHADER) { setError(GL_INVALID_ENUM); return; }
    if (precisiontype == GL_LOW_FLOAT || precisiontype == GL_MEDIUM_FLOAT || precisiontype == GL_HIGH_FLOAT) {
        range[0] = 127; range[1] = 127; *precision = 23;
    } else if (precisiontype == GL_LOW_INT || precisiontype == GL_MEDIUM_INT || precisiontype == GL_HIGH_INT) {
        range[0] = 31; range[1] = 31; *precision = 31;
    } else {
        setError(GL_INVALID_ENUM);
    }
}

// ---------------- programmer ----------------
GLuint drif_glCreateProgram(void) {
    DRIF_LOCK();
    GLState &g = G();
    GLuint id = g.genName();
    g.programs[id] = std::make_unique<ProgramObj>();
    return id;
}

void drif_glAttachShader(GLuint program, GLuint shader) {
    DRIF_LOCK();
    GLState &g = G();
    auto p = g.programs.find(program);
    auto s = g.shaders.find(shader);
    if (p == g.programs.end() || s == g.shaders.end()) { setError(GL_INVALID_VALUE); return; }
    p->second->attached.push_back(shader);
}

void drif_glDetachShader(GLuint program, GLuint shader) {
    DRIF_LOCK();
    GLState &g = G();
    auto p = g.programs.find(program);
    if (p == g.programs.end()) { setError(GL_INVALID_VALUE); return; }
    auto &a = p->second->attached;
    a.erase(std::remove(a.begin(), a.end(), shader), a.end());
}

void drif_glLinkProgram(GLuint program) {
    DRIF_LOCK();
    GLState &g = G();
    auto p = g.programs.find(program);
    if (p == g.programs.end()) { setError(GL_INVALID_VALUE); return; }
    ProgramObj *prog = p->second.get();
    ShaderObj *vs = nullptr, *fs = nullptr;
    for (GLuint sh : prog->attached) {
        auto it = g.shaders.find(sh);
        if (it == g.shaders.end() || !it->second->compiled) continue;
        if (it->second->type == GL_VERTEX_SHADER) vs = it->second.get();
        else fs = it->second.get();
    }
    if (!vs || !fs) {
        prog->linked = false;
        prog->infoLog = "link: mangler kompileret vertex- eller fragment-shader";
        setError(GL_INVALID_OPERATION);
        return;
    }
    std::string err;
    bool ok = linkProgram(std::move(vs->ast), std::move(fs->ast), prog->lp, err, prog->attribBindings);
    prog->linked = ok;
    prog->infoLog = ok ? "" : err;
    if (!ok) setError(GL_INVALID_OPERATION);
}

void drif_glUseProgram(GLuint program) {
    DRIF_LOCK();
    GLState &g = G();
    if (program != 0 && g.programs.find(program) == g.programs.end()) { setError(GL_INVALID_VALUE); return; }
    g.currentProgram = program;
}

void drif_glValidateProgram(GLuint program) {
    DRIF_LOCK();
    GLState &g = G();
    if (g.programs.find(program) == g.programs.end()) { setError(GL_INVALID_VALUE); return; }
    // altid "gyldigt" hos en software-driver
}

void drif_glGetProgramiv(GLuint program, GLenum pname, GLint *params) {
    DRIF_LOCK();
    auto it = G().programs.find(program);
    if (it == G().programs.end() || !params) { setError(GL_INVALID_VALUE); return; }
    ProgramObj *p = it->second.get();
    switch (pname) {
    case GL_LINK_STATUS: *params = p->linked ? GL_TRUE : GL_FALSE; break;
    case GL_VALIDATE_STATUS: *params = GL_TRUE; break;
    case GL_ATTACHED_SHADERS: *params = (GLint)p->attached.size(); break;
    case GL_INFO_LOG_LENGTH: *params = (GLint)p->infoLog.size() + 1; break;
    case GL_ACTIVE_UNIFORMS: *params = (GLint)p->lp.uniforms.size(); break;
    case GL_ACTIVE_ATTRIBUTES: *params = (GLint)p->lp.attribs.size(); break;
    case GL_DELETE_STATUS: *params = GL_FALSE; break;
    default: setError(GL_INVALID_ENUM); break;
    }
}

void drif_glGetProgramInfoLog(GLuint program, GLsizei bufSize, GLsizei *length, GLchar *infoLog) {
    DRIF_LOCK();
    auto it = G().programs.find(program);
    if (it == G().programs.end()) { setError(GL_INVALID_VALUE); return; }
    copyStr2(infoLog, bufSize, length, it->second->infoLog);
}

void drif_glDeleteProgram(GLuint program) {
    DRIF_LOCK();
    GLState &g = G();
    if (g.programs.erase(program) && g.currentProgram == program) g.currentProgram = 0;
}

GLboolean drif_glIsProgram(GLuint program) {
    DRIF_LOCK();
    return G().programs.find(program) != G().programs.end() ? GL_TRUE : GL_FALSE;
}

void drif_glGetAttachedShaders(GLuint program, GLsizei maxCount, GLsizei *count, GLuint *shaders) {
    DRIF_LOCK();
    auto it = G().programs.find(program);
    if (it == G().programs.end()) { setError(GL_INVALID_VALUE); return; }
    GLsizei n = 0;
    for (GLuint sh : it->second->attached) {
        if (n >= maxCount) break;
        if (shaders) shaders[n] = sh;
        ++n;
    }
    if (count) *count = n;
}

void drif_glBindAttribLocation(GLuint program, GLuint index, const GLchar *name) {
    DRIF_LOCK();
    GLState &g = G();
    auto it = g.programs.find(program);
    if (it == g.programs.end() || !name) { setError(GL_INVALID_VALUE); return; }
    if (index >= 16) { setError(GL_INVALID_VALUE); return; }
    it->second->attribBindings[name] = (int)index;
}

GLint drif_glGetAttribLocation(GLuint program, const GLchar *name) {
    DRIF_LOCK();
    GLState &g = G();
    auto it = g.programs.find(program);
    if (it == g.programs.end() || !name || !it->second->linked) return -1;
    for (auto &a : it->second->lp.attribs)
        if (a.second == name) return a.first;
    return -1;
}

void drif_glGetActiveAttrib(GLuint program, GLuint index, GLsizei bufSize, GLsizei *length, GLint *size,
                            GLenum *type, GLchar *name) {
    DRIF_LOCK();
    GLState &g = G();
    auto it = g.programs.find(program);
    if (it == g.programs.end() || !it->second->linked || index >= it->second->lp.attribs.size()) {
        setError(GL_INVALID_VALUE);
        return;
    }
    auto &a = it->second->lp.attribs[index];
    if (size) *size = 1;
    if (type) {
        *type = GL_FLOAT_VEC4;
        for (auto &gd : it->second->lp.vs.globals)
            if (gd.name == a.second) *type = typeToGLEnum(gd.type);
    }
    copyStr2(name, bufSize, length, a.second);
}

void drif_glGetActiveUniform(GLuint program, GLuint index, GLsizei bufSize, GLsizei *length, GLint *size,
                             GLenum *type, GLchar *name) {
    DRIF_LOCK();
    GLState &g = G();
    auto it = g.programs.find(program);
    if (it == g.programs.end() || !it->second->linked) { setError(GL_INVALID_VALUE); return; }
    if (index >= it->second->lp.uniforms.size()) { setError(GL_INVALID_VALUE); return; }
    // uniforms i locations-rækkefølge
    std::vector<const std::pair<const std::string, LinkedProgram::UInfo> *> ordered;
    for (auto &u : it->second->lp.uniforms) ordered.push_back(&u);
    std::sort(ordered.begin(), ordered.end(),
              [](auto a, auto b) { return a->second.location < b->second.location; });
    auto &u = *ordered[index];
    if (size) *size = u.second.arraySize;
    if (type) *type = typeToGLEnum(u.second.type);
    copyStr2(name, bufSize, length, u.first);
}

// ---------------- uniforms ----------------
GLint drif_glGetUniformLocation(GLuint program, const GLchar *name) {
    DRIF_LOCK();
    GLState &g = G();
    auto it = g.programs.find(program);
    if (it == g.programs.end() || !name || !it->second->linked) return -1;
    auto f = it->second->lp.uniformLoc.find(baseName(name));
    return f != it->second->lp.uniformLoc.end() ? f->second : -1;
}

namespace {
void doUniform(GLuint program, GLint location, const char *fname, int comps, const GLfloat *vals, GLsizei count, bool isInt) {
    GLState &g = G();
    auto it = g.programs.find(program);
    if (it == g.programs.end() || !it->second->linked) { setError(GL_INVALID_OPERATION); return; }
    if (location < 0) return; // ugyldig location er lovlig no-op
    auto &lp = it->second->lp;
    // find type via uniforms
    std::string type = "float";
    int arraySize = 1;
    for (auto &u : lp.uniforms)
        if (u.second.location == location) { type = u.second.type; arraySize = u.second.arraySize; break; }
    (void)fname;
    setUniformValue(lp, location, type, arraySize, vals, count > 0 ? count : 1, isInt);
    // skalér enkeltværdier: glUniform3f svarer til count=1 med 3 komponenter
    (void)comps;
}
}

void drif_glUniform1f(GLint location, GLfloat x) { DRIF_LOCK(); doUniform(G().currentProgram, location, "1f", 1, &x, 1, false); }
void drif_glUniform2f(GLint location, GLfloat x, GLfloat y) { DRIF_LOCK(); GLfloat v[2] = {x, y}; doUniform(G().currentProgram, location, "2f", 2, v, 1, false); }
void drif_glUniform3f(GLint location, GLfloat x, GLfloat y, GLfloat z) { DRIF_LOCK(); GLfloat v[3] = {x, y, z}; doUniform(G().currentProgram, location, "3f", 3, v, 1, false); }
void drif_glUniform4f(GLint location, GLfloat x, GLfloat y, GLfloat z, GLfloat w) { DRIF_LOCK(); GLfloat v[4] = {x, y, z, w}; doUniform(G().currentProgram, location, "4f", 4, v, 1, false); }
void drif_glUniform1i(GLint location, GLint x) { DRIF_LOCK(); GLfloat v = (GLfloat)x; doUniform(G().currentProgram, location, "1i", 1, &v, 1, true); }
void drif_glUniform2i(GLint location, GLint x, GLint y) { DRIF_LOCK(); GLfloat v[2] = {(GLfloat)x, (GLfloat)y}; doUniform(G().currentProgram, location, "2i", 2, v, 1, true); }
void drif_glUniform3i(GLint location, GLint x, GLint y, GLint z) { DRIF_LOCK(); GLfloat v[3] = {(GLfloat)x, (GLfloat)y, (GLfloat)z}; doUniform(G().currentProgram, location, "3i", 3, v, 1, true); }
void drif_glUniform4i(GLint location, GLint x, GLint y, GLint z, GLint w) { DRIF_LOCK(); GLfloat v[4] = {(GLfloat)x, (GLfloat)y, (GLfloat)z, (GLfloat)w}; doUniform(G().currentProgram, location, "4i", 4, v, 1, true); }
void drif_glUniform1fv(GLint location, GLsizei count, const GLfloat *value) { DRIF_LOCK(); if (value) doUniform(G().currentProgram, location, "1fv", 1, value, count, false); }
void drif_glUniform2fv(GLint location, GLsizei count, const GLfloat *value) { DRIF_LOCK(); if (value) doUniform(G().currentProgram, location, "2fv", 2, value, count, false); }
void drif_glUniform3fv(GLint location, GLsizei count, const GLfloat *value) { DRIF_LOCK(); if (value) doUniform(G().currentProgram, location, "3fv", 3, value, count, false); }
void drif_glUniform4fv(GLint location, GLsizei count, const GLfloat *value) { DRIF_LOCK(); if (value) doUniform(G().currentProgram, location, "4fv", 4, value, count, false); }
void drif_glUniform1iv(GLint location, GLsizei count, const GLint *value) { DRIF_LOCK(); if (value) { std::vector<GLfloat> f; for (GLsizei i = 0; i < count; ++i) f.push_back((GLfloat)value[i]); doUniform(G().currentProgram, location, "1iv", 1, f.data(), count, true); } }
void drif_glUniform2iv(GLint location, GLsizei count, const GLint *value) { DRIF_LOCK(); if (value) { std::vector<GLfloat> f; for (GLsizei i = 0; i < count * 2; ++i) f.push_back((GLfloat)value[i]); doUniform(G().currentProgram, location, "2iv", 2, f.data(), count, true); } }
void drif_glUniform3iv(GLint location, GLsizei count, const GLint *value) { DRIF_LOCK(); if (value) { std::vector<GLfloat> f; for (GLsizei i = 0; i < count * 3; ++i) f.push_back((GLfloat)value[i]); doUniform(G().currentProgram, location, "3iv", 3, f.data(), count, true); } }
void drif_glUniform4iv(GLint location, GLsizei count, const GLint *value) { DRIF_LOCK(); if (value) { std::vector<GLfloat> f; for (GLsizei i = 0; i < count * 4; ++i) f.push_back((GLfloat)value[i]); doUniform(G().currentProgram, location, "4iv", 4, f.data(), count, true); } }
void drif_glUniformMatrix2fv(GLint location, GLsizei count, GLboolean transpose, const GLfloat *value) { DRIF_LOCK(); if (transpose) { setError(GL_INVALID_VALUE); return; } if (value) doUniform(G().currentProgram, location, "m2", 4, value, count, false); }
void drif_glUniformMatrix3fv(GLint location, GLsizei count, GLboolean transpose, const GLfloat *value) { DRIF_LOCK(); if (transpose) { setError(GL_INVALID_VALUE); return; } if (value) doUniform(G().currentProgram, location, "m3", 9, value, count, false); }
void drif_glUniformMatrix4fv(GLint location, GLsizei count, GLboolean transpose, const GLfloat *value) { DRIF_LOCK(); if (transpose) { setError(GL_INVALID_VALUE); return; } if (value) doUniform(G().currentProgram, location, "m4", 16, value, count, false); }

void drif_glGetUniformfv(GLuint program, GLint location, GLfloat *params) {
    DRIF_LOCK();
    GLState &g = G();
    auto it = g.programs.find(program);
    if (it == g.programs.end() || !params || location < 0 || location >= (int)it->second->lp.uniformValues.size()) return;
    Value &v = it->second->lp.uniformValues[(size_t)location];
    if (v.t == Value::ARRAY && !v.elems.empty()) {
        for (size_t i = 0; i < v.elems.size(); ++i)
            for (int c = 0; c < v.elems[i].arity(); ++c) params[i * 4 + c] = v.elems[i].comp(c);
        return;
    }
    for (int c = 0; c < v.arity() && c < 16; ++c) params[c] = v.comp(c);
}
void drif_glGetUniformiv(GLuint program, GLint location, GLint *params) {
    DRIF_LOCK();
    GLState &g = G();
    auto it = g.programs.find(program);
    if (it == g.programs.end() || !params || location < 0 || location >= (int)it->second->lp.uniformValues.size()) return;
    Value &v = it->second->lp.uniformValues[(size_t)location];
    if (v.t == Value::ARRAY && !v.elems.empty()) {
        for (size_t i = 0; i < v.elems.size(); ++i) params[i] = (GLint)v.elems[i].comp(0);
        return;
    }
    for (int c = 0; c < v.arity() && c < 16; ++c) params[c] = (GLint)v.comp(c);
}

// ---------------- vertex-attributter ----------------
void drif_glVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride,
                                const void *pointer) {
    DRIF_LOCK();
    GLState &g = G();
    if (index >= 16) { setError(GL_INVALID_VALUE); return; }
    if (size < 1 || size > 4) { setError(GL_INVALID_VALUE); return; }
    if (type != GL_BYTE && type != GL_UNSIGNED_BYTE && type != GL_SHORT && type != GL_UNSIGNED_SHORT &&
        type != GL_FLOAT && type != GL_FIXED) {
        setError(GL_INVALID_ENUM);
        return;
    }
    if (stride < 0) { setError(GL_INVALID_VALUE); return; }
    AttribState &a = g.attribs[index];
    a.enabled = true;
    a.size = size;
    a.type = type;
    a.normalized = normalized;
    a.stride = stride;
    a.pointer = pointer;
    a.buffer = g.boundArrayBuffer;
}

void drif_glEnableVertexAttribArray(GLuint index) {
    DRIF_LOCK();
    if (index >= 16) { setError(GL_INVALID_VALUE); return; }
    G().attribs[index].enabled = true;
}
void drif_glDisableVertexAttribArray(GLuint index) {
    DRIF_LOCK();
    if (index >= 16) { setError(GL_INVALID_VALUE); return; }
    G().attribs[index].enabled = false;
}

void drif_glVertexAttrib1f(GLuint index, GLfloat x) { DRIF_LOCK(); if (index < 16) G().attribs[index].constant = Value::makeVec(Value::VEC4, x, 0, 0, 1); }
void drif_glVertexAttrib2f(GLuint index, GLfloat x, GLfloat y) { DRIF_LOCK(); if (index < 16) G().attribs[index].constant = Value::makeVec(Value::VEC4, x, y, 0, 1); }
void drif_glVertexAttrib3f(GLuint index, GLfloat x, GLfloat y, GLfloat z) { DRIF_LOCK(); if (index < 16) G().attribs[index].constant = Value::makeVec(Value::VEC4, x, y, z, 1); }
void drif_glVertexAttrib4f(GLuint index, GLfloat x, GLfloat y, GLfloat z, GLfloat w) { DRIF_LOCK(); if (index < 16) G().attribs[index].constant = Value::makeVec(Value::VEC4, x, y, z, w); }
void drif_glVertexAttrib1fv(GLuint index, const GLfloat *v) { DRIF_LOCK(); if (index < 16 && v) drif_glVertexAttrib1f(index, v[0]); }
void drif_glVertexAttrib2fv(GLuint index, const GLfloat *v) { DRIF_LOCK(); if (index < 16 && v) drif_glVertexAttrib2f(index, v[0], v[1]); }
void drif_glVertexAttrib3fv(GLuint index, const GLfloat *v) { DRIF_LOCK(); if (index < 16 && v) drif_glVertexAttrib3f(index, v[0], v[1], v[2]); }
void drif_glVertexAttrib4fv(GLuint index, const GLfloat *v) { DRIF_LOCK(); if (index < 16 && v) drif_glVertexAttrib4f(index, v[0], v[1], v[2], v[3]); }

void drif_glGetVertexAttribiv(GLuint index, GLenum pname, GLint *params) {
    DRIF_LOCK();
    GLState &g = G();
    if (index >= 16 || !params) { setError(GL_INVALID_VALUE); return; }
    AttribState &a = g.attribs[index];
    switch (pname) {
    case GL_VERTEX_ATTRIB_ARRAY_ENABLED: *params = a.enabled ? GL_TRUE : GL_FALSE; break;
    case GL_VERTEX_ATTRIB_ARRAY_SIZE: *params = a.size; break;
    case GL_VERTEX_ATTRIB_ARRAY_TYPE: *params = (GLint)a.type; break;
    case GL_VERTEX_ATTRIB_ARRAY_NORMALIZED: *params = a.normalized; break;
    case GL_VERTEX_ATTRIB_ARRAY_STRIDE: *params = a.stride; break;
    case GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING: *params = (GLint)a.buffer; break;
    case GL_CURRENT_VERTEX_ATTRIB: *params = (GLint)a.constant.comp(0); break;
    default: setError(GL_INVALID_ENUM); break;
    }
}
void drif_glGetVertexAttribfv(GLuint index, GLenum pname, GLfloat *params) {
    DRIF_LOCK();
    GLState &g = G();
    if (index >= 16 || !params) { setError(GL_INVALID_VALUE); return; }
    if (pname == GL_CURRENT_VERTEX_ATTRIB)
        for (int i = 0; i < 4; ++i) params[i] = g.attribs[index].constant.comp(i);
    else {
        GLint v = 0;
        drif_glGetVertexAttribiv(index, pname, &v);
        *params = (GLfloat)v;
    }
}
void drif_glGetVertexAttribPointerv(GLuint index, GLenum pname, void **pointer) {
    DRIF_LOCK();
    GLState &g = G();
    if (index >= 16 || !pointer) { setError(GL_INVALID_VALUE); return; }
    if (pname == GL_VERTEX_ATTRIB_ARRAY_POINTER) *pointer = const_cast<void *>(g.attribs[index].pointer);
    else setError(GL_INVALID_ENUM);
}
