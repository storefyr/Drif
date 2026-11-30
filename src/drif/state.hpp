#pragma once
// Drif: GL-tilstand og objekter (globalt enkelt-kontekst-miljø, låst af EGL-laget).
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <GLES2/gl2.h>

#include "shader.hpp"

namespace drif {

struct TexLevel {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba; // RGBA8, række-major, række 0 = bund (GL-konvention)
};

struct TextureObj {
    GLenum target = GL_TEXTURE_2D;
    std::vector<TexLevel> levels; // levels[0] = basisniveau
    GLenum minFilter = GL_NEAREST_MIPMAP_LINEAR;
    GLenum magFilter = GL_LINEAR;
    GLenum wrapS = GL_REPEAT;
    GLenum wrapT = GL_REPEAT;
    bool genMipmap = false;
    bool hasLevel0 = false;

    bool isPOT() const {
        if (levels.empty()) return false;
        int w = levels[0].w, h = levels[0].h;
        return (w > 0) && (h > 0) && ((w & (w - 1)) == 0) && ((h & (h - 1)) == 0);
    }
    bool complete() const {
        if (!hasLevel0 || levels.empty() || levels[0].w <= 0 || levels[0].h <= 0) return false;
        if (!isPOT()) {
            // GLES2: NPOT kræver CLAMP_TO_EDGE og ikke-mipmap min-filter
            if (wrapS != GL_CLAMP_TO_EDGE || wrapT != GL_CLAMP_TO_EDGE) return false;
            if (minFilter != GL_NEAREST && minFilter != GL_LINEAR) return false;
        }
        return true;
    }
    // sample i teksturkoordinater [0,1]; lod vælges ud fra minFilter (lod-bias tilladt)
    Vec4 sample(float u, float v, float lodBias) const;
};

struct BufferObj {
    GLenum usage = GL_STATIC_DRAW;
    std::vector<uint8_t> data;
};

struct RenderbufferObj {
    int w = 0, h = 0;
    GLenum internalformat = GL_RGBA8;
    bool isDepth = false;
    std::vector<uint8_t> color;   // RGBA8 hvis ikke depth
    std::vector<float> depth;     // float hvis depth
};

struct FramebufferObj {
    int colorTex = 0;      // 0 = intet
    GLenum colorTexTarget = GL_TEXTURE_2D;
    int colorTexLevel = 0;
    int colorRb = 0;
    int depthRb = 0;
    int stencilRb = 0;
};

struct ShaderObj {
    GLenum type = GL_VERTEX_SHADER;
    std::string source;
    bool compiled = false;
    std::string infoLog;
    ShaderAST ast;
};

struct ProgramObj {
    std::vector<GLuint> attached;
    bool linked = false;
    std::string infoLog;
    LinkedProgram lp;
    std::unordered_map<std::string, int> attribBindings; // før link
};

struct AttribState {
    bool enabled = false;
    GLint size = 4;
    GLenum type = GL_FLOAT;
    GLboolean normalized = GL_FALSE;
    GLsizei stride = 0;
    const void *pointer = nullptr;
    GLuint buffer = 0;
    Value constant; // når ikke enabled
};

struct Surface; // defineret i egl.cpp

struct GLState {
    GLenum error = GL_NO_ERROR;

    bool capDepthTest = false, capBlend = false, capScissor = false, capCullFace = false;
    bool capDither = true, capStencilTest = false, capSampleAlphaToCoverage = false;
    GLenum depthFunc = GL_LESS;
    GLboolean depthMask = GL_TRUE;
    GLenum blendSrcRGB = GL_ONE, blendDstRGB = GL_ZERO;
    GLenum blendSrcAlpha = GL_ONE, blendDstAlpha = GL_ZERO;
    GLenum blendEqRGB = GL_FUNC_ADD, blendEqAlpha = GL_FUNC_ADD;
    GLclampf blendColor[4] = {0, 0, 0, 0};
    GLboolean colorMask[4] = {GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE};
    GLenum cullMode = GL_BACK;
    GLenum frontFace = GL_CCW;
    GLint viewport[4] = {0, 0, 0, 0};
    GLint scissor[4] = {0, 0, 0, 0};
    GLclampf clearColor[4] = {0, 0, 0, 0};
    GLclampf clearDepth = 1.0f;
    GLint clearStencil = 0;
    GLfloat lineWidth = 1.0f;
    GLenum activeTexture = GL_TEXTURE0;
    GLuint boundTex[16] = {0};
    GLuint boundArrayBuffer = 0, boundElementBuffer = 0;
    GLuint boundFBO = 0, boundRBO = 0;
    GLuint currentProgram = 0;
    AttribState attribs[16];
    GLint packAlignment = 4, unpackAlignment = 4;
    GLclampf depthRangeNear = 0.0f, depthRangeFar = 1.0f;

    std::unordered_map<GLuint, std::unique_ptr<TextureObj>> textures;
    std::unordered_map<GLuint, std::unique_ptr<BufferObj>> buffers;
    std::unordered_map<GLuint, std::unique_ptr<RenderbufferObj>> renderbuffers;
    std::unordered_map<GLuint, std::unique_ptr<FramebufferObj>> framebuffers;
    std::unordered_map<GLuint, std::unique_ptr<ShaderObj>> shaders;
    std::unordered_map<GLuint, std::unique_ptr<ProgramObj>> programs;
    GLuint nextName = 1;

    Surface *drawSurface = nullptr;
    Surface *readSurface = nullptr;
    bool hasContext = false;

    GLuint genName() { return nextName++; }
};

GLState &G();
void setError(GLenum e);
GLenum takeError();

// Aktivt render-mål: FBO eller (ved 0) den aktuelle EGL-surfaces baggrund.
struct Target {
    int w = 0, h = 0;
    uint8_t *color = nullptr; // RGBA8, række 0 = bund
    float *depth = nullptr;
    bool hasDepth = false;
};
Target currentTarget();

// Tekstur-callback til shader-fortolkeren.
Vec4 sampleTextureCb(void *ctx, int unit, float u, float v, float lod);

// pipeline: tegn primitiver (kaldt af glDrawArrays/glDrawElements).
void drawPrimitives(GLenum mode, GLint first, GLsizei count,
                    GLenum idxType, const void *indices);

} // namespace drif
