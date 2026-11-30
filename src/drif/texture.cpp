// Drif: tekstur-lagring og -samplening (NEAREST/LINEAR, mipmaps, wrap).
#include "state.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace drif {

namespace {

float wrapCoord(float t, GLenum wrap) {
    switch (wrap) {
    case GL_REPEAT:
        t = t - std::floor(t);
        return t;
    case GL_MIRRORED_REPEAT: {
        float f = t - std::floor(t / 2.f) * 2.f;
        return f <= 1.f ? f : 2.f - f;
    }
    case GL_CLAMP_TO_EDGE:
    default:
        if (t < 0.f) return 0.f;
        if (t > 1.f) return 1.f;
        return t;
    }
}

Vec4 sampleLevel(const TexLevel &lv, float u, float v, GLenum magMinFilter, GLenum wrapS, GLenum wrapT) {
    float x = wrapCoord(u, wrapS) * lv.w - 0.5f;
    float y = wrapCoord(v, wrapT) * lv.h - 0.5f;
    bool linear = (magMinFilter == GL_LINEAR);
    if (!linear) {
        int ix = (int)std::floor(x + 0.5f);
        int iy = (int)std::floor(y + 0.5f);
        ix = ix < 0 ? 0 : (ix >= lv.w ? lv.w - 1 : ix);
        iy = iy < 0 ? 0 : (iy >= lv.h ? lv.h - 1 : iy);
        const uint8_t *p = &lv.rgba[(size_t)((iy * lv.w + ix) * 4)];
        return Vec4{{p[0] / 255.f, p[1] / 255.f, p[2] / 255.f, p[3] / 255.f}};
    }
    float fx = std::floor(x), fy = std::floor(y);
    float tx = x - fx, ty = y - fy;
    int x0 = (int)fx, y0 = (int)fy;
    auto px = [&](int ix, int iy) -> const uint8_t * {
        ix = ix < 0 ? 0 : (ix >= lv.w ? lv.w - 1 : ix);
        iy = iy < 0 ? 0 : (iy >= lv.h ? lv.h - 1 : iy);
        return &lv.rgba[(size_t)((iy * lv.w + ix) * 4)];
    };
    const uint8_t *p00 = px(x0, y0), *p10 = px(x0 + 1, y0);
    const uint8_t *p01 = px(x0, y0 + 1), *p11 = px(x0 + 1, y0 + 1);
    Vec4 r;
    for (int c = 0; c < 4; ++c) {
        float top = p00[c] * (1.f - tx) + p10[c] * tx;
        float bot = p01[c] * (1.f - tx) + p11[c] * tx;
        r.v[c] = (top * (1.f - ty) + bot * ty) / 255.f;
    }
    return r;
}

} // namespace

Vec4 TextureObj::sample(float u, float v, float lodBias) const {
    if (!complete()) return Vec4{{0.f, 0.f, 0.f, 1.f}};
    int maxLevel = (int)levels.size() - 1;
    bool mipMin = minFilter == GL_NEAREST_MIPMAP_NEAREST || minFilter == GL_LINEAR_MIPMAP_NEAREST ||
                  minFilter == GL_NEAREST_MIPMAP_LINEAR || minFilter == GL_LINEAR_MIPMAP_LINEAR;
    float lod = lodBias;
    if (lod > 0.f) mipMin = true; // explicit texture2DLod-bias vælger niveau
    if (mipMin) {
        // grov: antag kvadratisk projektion — brugeren giver bias; ellers vælg ud fra størrelse
        // (uden differentier er lod=0 ved mag; ved min velges ud fra skærm vs tekstur — vi
        //  bruger en simpel heuristic: ingen bias givet -> vælg ud fra om koordinater ændres hurtigt;
        //  i praksis sender vi lod fra rasterizer som 0 ved magnification og automatisk ved minification)
        lod += 0.f;
    }
    if (mipMin) {
        float l = lod;
        if (l < 0) l = 0;
        if (l > maxLevel) l = (float)maxLevel;
        int l0 = (int)std::floor(l);
        float frac = l - l0;
        bool trilinear = minFilter == GL_NEAREST_MIPMAP_LINEAR || minFilter == GL_LINEAR_MIPMAP_LINEAR;
        int l1 = l0 + 1 > maxLevel ? maxLevel : l0 + 1;
        GLenum f0 = (minFilter == GL_NEAREST_MIPMAP_NEAREST || minFilter == GL_NEAREST_MIPMAP_LINEAR) ? GL_NEAREST : GL_LINEAR;
        Vec4 c0 = sampleLevel(levels[(size_t)l0], u, v, f0, wrapS, wrapT);
        if (!trilinear || frac <= 0.f || l1 == l0) return c0;
        Vec4 c1 = sampleLevel(levels[(size_t)l1], u, v, f0, wrapS, wrapT);
        Vec4 r;
        for (int i = 0; i < 4; ++i) r.v[i] = c0.v[i] * (1.f - frac) + c1.v[i] * frac;
        return r;
    }
    // magnification / ingen mip
    GLenum f = (minFilter == GL_NEAREST || minFilter == GL_NEAREST_MIPMAP_NEAREST ||
               minFilter == GL_NEAREST_MIPMAP_LINEAR) ? GL_NEAREST : GL_LINEAR;
    return sampleLevel(levels[0], u, v, f, wrapS, wrapT);
}

Vec4 sampleTextureCb(void *ctx, int unit, float u, float v, float lod) {
    GLState &g = *static_cast<GLState *>(ctx);
    static const bool dbg = std::getenv("DRIF_DEBUG") != nullptr;
    if (unit < 0 || unit >= 16) return Vec4{{0.f, 0.f, 0.f, 1.f}};
    auto it = g.textures.find(g.boundTex[unit]);
    if (it == g.textures.end() || !it->second) {
        if (dbg) std::fprintf(stderr, "[drif] sample: enhed %d bundet=%u IKKE fundet\n", unit, g.boundTex[unit]);
        return Vec4{{0.f, 0.f, 0.f, 1.f}};
    }
    if (dbg)
        std::fprintf(stderr, "[drif] sample enhed=%d tex=%u uv=(%f,%f) complete=%d level0=%dx%d min=%x\n",
                     unit, g.boundTex[unit], u, v, (int)it->second->complete(),
                     it->second->levels.empty() ? -1 : it->second->levels[0].w,
                     it->second->levels.empty() ? -1 : it->second->levels[0].h, it->second->minFilter);
    return it->second->sample(u, v, lod);
}

} // namespace drif
