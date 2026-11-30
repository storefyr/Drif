// Drif: pipeline — vertex-hentning, klipning, rasterisering, depth/blend.
#include "state.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace drif {

namespace {

struct Vert {
    Vec4 clip;              // clip-space position
    Vec4 ndc;               // efter w-deling
    float sx = 0, sy = 0;   // skærmkoordinater (pikselcentre-baseret)
    float sz = 0;           // vindues-dybde
    float invW = 1;
    std::vector<Value> varyings;
};

int typeSize(GLenum t) {
    switch (t) {
    case GL_BYTE: case GL_UNSIGNED_BYTE: return 1;
    case GL_SHORT: case GL_UNSIGNED_SHORT: return 2;
    case GL_FIXED: case GL_FLOAT: case GL_INT: case GL_UNSIGNED_INT: return 4;
    default: return 4;
    }
}

Value fetchAttrib(const GLState &g, int slot, GLuint vertIndex) {
    const AttribState &a = g.attribs[slot];
    if (!a.enabled) return a.constant;
    const uint8_t *base = nullptr;
    if (a.buffer) {
        auto it = g.buffers.find(a.buffer);
        if (it == g.buffers.end()) return a.constant;
        base = it->second->data.data() + (intptr_t)a.pointer;
    } else {
        base = (const uint8_t *)a.pointer;
    }
    if (!base) return a.constant;
    int elemSize = a.size * typeSize(a.type);
    int stride = a.stride > 0 ? a.stride : elemSize;
    base += (size_t)vertIndex * (size_t)stride;
    float c[4] = {0, 0, 0, 1};
    for (int i = 0; i < a.size && i < 4; ++i) {
        switch (a.type) {
        case GL_FLOAT: {
            float v;
            std::memcpy(&v, base + (size_t)i * 4, 4);
            c[i] = v;
            break;
        }
        case GL_UNSIGNED_BYTE: {
            uint8_t v = base[i];
            c[i] = a.normalized ? v / 255.f : (float)v;
            break;
        }
        case GL_BYTE: {
            int8_t v = (int8_t)base[i];
            c[i] = a.normalized ? std::max(v / 127.f, -1.f) : (float)v;
            break;
        }
        case GL_UNSIGNED_SHORT: {
            uint16_t v;
            std::memcpy(&v, base + (size_t)i * 2, 2);
            c[i] = a.normalized ? v / 65535.f : (float)v;
            break;
        }
        case GL_SHORT: {
            int16_t v;
            std::memcpy(&v, base + (size_t)i * 2, 2);
            c[i] = a.normalized ? std::max(v / 32767.f, -1.f) : (float)v;
            break;
        }
        default:
            c[i] = 0;
        }
    }
    return Value::makeVec(Value::VEC4, c[0], c[1], c[2], c[3]);
}

float edge(float ax, float ay, float bx, float by, float px, float py) {
    return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

// klip polygon i clip-space mod alle 6 planer; returnerer klipte vertices
std::vector<Vert> clipPoly(const std::vector<Vert> &in) {
    std::vector<Vert> poly = in;
    // planer: (x+w), (-x+w), (y+w), (-y+w), (z+w), (-z+w) >= 0
    for (int plane = 0; plane < 6 && !poly.empty(); ++plane) {
        std::vector<Vert> out;
        for (size_t i = 0; i < poly.size(); ++i) {
            const Vert &a = poly[i];
            const Vert &b = poly[(i + 1) % poly.size()];
            auto dist = [&](const Vert &v) {
                switch (plane) {
                case 0: return v.clip.v[0] + v.clip.v[3];
                case 1: return -v.clip.v[0] + v.clip.v[3];
                case 2: return v.clip.v[1] + v.clip.v[3];
                case 3: return -v.clip.v[1] + v.clip.v[3];
                case 4: return v.clip.v[2] + v.clip.v[3];
                default: return -v.clip.v[2] + v.clip.v[3];
                }
            };
            float da = dist(a), db = dist(b);
            bool ina = da >= 0, inb = db >= 0;
            if (ina) out.push_back(a);
            if (ina != inb) {
                float t = da / (da - db);
                Vert m;
                for (int k = 0; k < 4; ++k) m.clip.v[k] = a.clip.v[k] + t * (b.clip.v[k] - a.clip.v[k]);
                m.varyings.resize(a.varyings.size());
                for (size_t k = 0; k < a.varyings.size(); ++k) {
                    m.varyings[k] = a.varyings[k];
                    for (int c = 0; c < a.varyings[k].arity() && c < 4; ++c)
                        m.varyings[k].c[(size_t)c] =
                            a.varyings[k].comp(c) + t * (b.varyings[k].comp(c) - a.varyings[k].comp(c));
                }
                out.push_back(m);
            }
        }
        poly = std::move(out);
    }
    return poly;
}

Vec4 blendFactor(GLenum f, const Vec4 &src, const Vec4 &dst, const GLclampf bc[4]) {
    Vec4 r;
    switch (f) {
    case GL_ZERO: r = Vec4{{0, 0, 0, 0}}; break;
    case GL_ONE: r = Vec4{{1, 1, 1, 1}}; break;
    case GL_SRC_COLOR: r = Vec4{{src.v[0], src.v[1], src.v[2], src.v[0]}}; break;
    case GL_ONE_MINUS_SRC_COLOR: r = Vec4{{1 - src.v[0], 1 - src.v[1], 1 - src.v[2], 1 - src.v[0]}}; break;
    case GL_DST_COLOR: r = Vec4{{dst.v[0], dst.v[1], dst.v[2], dst.v[0]}}; break;
    case GL_ONE_MINUS_DST_COLOR: r = Vec4{{1 - dst.v[0], 1 - dst.v[1], 1 - dst.v[2], 1 - dst.v[0]}}; break;
    case GL_SRC_ALPHA: r = Vec4{{src.v[3], src.v[3], src.v[3], src.v[3]}}; break;
    case GL_ONE_MINUS_SRC_ALPHA: r = Vec4{{1 - src.v[3], 1 - src.v[3], 1 - src.v[3], 1 - src.v[3]}}; break;
    case GL_DST_ALPHA: r = Vec4{{dst.v[3], dst.v[3], dst.v[3], dst.v[3]}}; break;
    case GL_ONE_MINUS_DST_ALPHA: r = Vec4{{1 - dst.v[3], 1 - dst.v[3], 1 - dst.v[3], 1 - dst.v[3]}}; break;
    case GL_CONSTANT_COLOR: r = Vec4{{bc[0], bc[1], bc[2], bc[0]}}; break;
    case GL_ONE_MINUS_CONSTANT_COLOR: r = Vec4{{1 - bc[0], 1 - bc[1], 1 - bc[2], 1 - bc[0]}}; break;
    case GL_CONSTANT_ALPHA: r = Vec4{{bc[3], bc[3], bc[3], bc[3]}}; break;
    case GL_ONE_MINUS_CONSTANT_ALPHA: r = Vec4{{1 - bc[3], 1 - bc[3], 1 - bc[3], 1 - bc[3]}}; break;
    case GL_SRC_ALPHA_SATURATE: {
        float s = std::min(src.v[3], 1.f - dst.v[3]);
        r = Vec4{{s, s, s, 1}};
        break;
    }
    default: r = Vec4{{1, 1, 1, 1}};
    }
    return r;
}

bool depthPass(GLenum func, float z, float stored) {
    switch (func) {
    case GL_NEVER: return false;
    case GL_LESS: return z < stored;
    case GL_EQUAL: return z == stored;
    case GL_LEQUAL: return z <= stored;
    case GL_GREATER: return z > stored;
    case GL_NOTEQUAL: return z != stored;
    case GL_GEQUAL: return z >= stored;
    default: return true;
    }
}

uint8_t toByte(float x) {
    if (x < 0) x = 0;
    if (x > 1) x = 1;
    return (uint8_t)std::lround(x * 255.f);
}

void shadePixel(GLState &g, ProgramObj *prog, Target &tgt, int px, int py,
                float depth, float invW, bool frontFacing,
                const std::vector<Value> &varyings) {
    if (g.capScissor) {
        if (px < g.scissor[0] || py < g.scissor[1] ||
            px >= g.scissor[0] + g.scissor[2] || py >= g.scissor[1] + g.scissor[3])
            return;
    }
    if (px < 0 || py < 0 || px >= tgt.w || py >= tgt.h) return;
    size_t idx = (size_t)py * tgt.w + px;
    if (g.capDepthTest && tgt.hasDepth) {
        if (!depthPass(g.depthFunc, depth, tgt.depth[idx])) return;
    }
    Interp it;
    it.sampleTex = sampleTextureCb;
    it.sampleCtx = &g;
    Vec4 color;
    bool discarded = false;
    if (!runFragmentShader(it, prog->lp, varyings,
                           (float)px + 0.5f, (float)py + 0.5f, depth, invW,
                           frontFacing, 0.5f, 0.5f, color, discarded)) {
        static const bool dbg = std::getenv("DRIF_DEBUG") != nullptr;
        if (dbg) std::fprintf(stderr, "[drif] FS-fejl ved (%d,%d): %s\n", px, py, it.error.c_str());
        return; // shader-fejl: spring over (logges i it.error)
    }
    if (discarded) return;
    if (g.capDepthTest && tgt.hasDepth && g.depthMask) tgt.depth[idx] = depth;
    if (!tgt.color) return;
    uint8_t *dst = &tgt.color[idx * 4];
    Vec4 dstC{{dst[0] / 255.f, dst[1] / 255.f, dst[2] / 255.f, dst[3] / 255.f}};
    Vec4 out = color;
    if (g.capBlend) {
        Vec4 sf = blendFactor(g.blendSrcRGB, color, dstC, g.blendColor);
        Vec4 df = blendFactor(g.blendDstRGB, color, dstC, g.blendColor);
        Vec4 sfA = blendFactor(g.blendSrcAlpha, color, dstC, g.blendColor);
        Vec4 dfA = blendFactor(g.blendDstAlpha, color, dstC, g.blendColor);
        auto applyEq = [](GLenum eq, float s, float d) {
            if (eq == GL_FUNC_SUBTRACT) return s - d;
            if (eq == GL_FUNC_REVERSE_SUBTRACT) return d - s;
            return s + d;
        };
        for (int c = 0; c < 3; ++c)
            out.v[c] = applyEq(g.blendEqRGB, color.v[c] * sf.v[c], dstC.v[c] * df.v[c]);
        out.v[3] = applyEq(g.blendEqAlpha, color.v[3] * sfA.v[3], dstC.v[3] * dfA.v[3]);
    }
    if (g.colorMask[0]) dst[0] = toByte(out.v[0]);
    if (g.colorMask[1]) dst[1] = toByte(out.v[1]);
    if (g.colorMask[2]) dst[2] = toByte(out.v[2]);
    if (g.colorMask[3]) dst[3] = toByte(out.v[3]);
}

void rasterTriangle(GLState &g, ProgramObj *prog, Target &tgt, const Vert &a, const Vert &b, const Vert &c) {
    static const bool dbg = std::getenv("DRIF_DEBUG") != nullptr;
    float area = edge(a.sx, a.sy, b.sx, b.sy, c.sx, c.sy);
    if (dbg)
        std::fprintf(stderr, "[drif] tri area=%f verts (%f,%f) (%f,%f) (%f,%f)\n", area, a.sx, a.sy, b.sx,
                     b.sy, c.sx, c.sy);
    if (area == 0.f) return;
    if (g.capCullFace) {
        bool front = (g.frontFace == GL_CCW) == (area > 0);
        if ((g.cullMode == GL_BACK && !front) || (g.cullMode == GL_FRONT && front) ||
            g.cullMode == GL_FRONT_AND_BACK)
            return;
    }
    float minX = std::min(std::min(a.sx, b.sx), c.sx);
    float maxX = std::max(std::max(a.sx, b.sx), c.sx);
    float minY = std::min(std::min(a.sy, b.sy), c.sy);
    float maxY = std::max(std::max(a.sy, b.sy), c.sy);
    int x0 = std::max(0, (int)std::floor(minX));
    int x1 = std::min(tgt.w - 1, (int)std::ceil(maxX));
    int y0 = std::max(0, (int)std::floor(minY));
    int y1 = std::min(tgt.h - 1, (int)std::ceil(maxY));
    if (g.capScissor) {
        x0 = std::max(x0, g.scissor[0]);
        y0 = std::max(y0, g.scissor[1]);
        x1 = std::min(x1, g.scissor[0] + g.scissor[2] - 1);
        y1 = std::min(y1, g.scissor[1] + g.scissor[3] - 1);
    }
    const Vert *vs[3] = {&a, &b, &c};
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            float px = x + 0.5f, py = y + 0.5f;
            float w0 = edge(b.sx, b.sy, c.sx, c.sy, px, py) / area;
            float w1 = edge(c.sx, c.sy, a.sx, a.sy, px, py) / area;
            float w2 = edge(a.sx, a.sy, b.sx, b.sy, px, py) / area;
            if (w0 < -1e-6f || w1 < -1e-6f || w2 < -1e-6f) continue;
            float invW = w0 * a.invW + w1 * b.invW + w2 * c.invW;
            if (invW == 0.f) continue;
            float depth = (w0 * a.sz + w1 * b.sz + w2 * c.sz); // sz er allerede vindues-dybde (lineær i skærm)
            std::vector<Value> varyings(a.varyings.size());
            for (size_t k = 0; k < a.varyings.size(); ++k) {
                const Value &va = vs[0]->varyings[k];
                const Value &vb = vs[1]->varyings[k];
                const Value &vc = vs[2]->varyings[k];
                Value r;
                r.t = va.t;
                if (isVecT(va.t) || va.t == Value::FLOAT) {
                    int n = va.arity();
                    for (int comp = 0; comp < n; ++comp) {
                        float num = w0 * va.comp(comp) * a.invW + w1 * vb.comp(comp) * b.invW +
                                    w2 * vc.comp(comp) * c.invW;
                        r.c[(size_t)comp] = num / invW;
                    }
                }
                varyings[k] = r;
            }
            bool front = (g.frontFace == GL_CCW) == (area > 0);
            if (dbg && x == 32 && y == 32)
                std::fprintf(stderr, "[drif] shade (32,32) w=(%f,%f,%f) invW=%f depth=%f\n", w0, w1, w2,
                             invW, depth);
            shadePixel(g, prog, tgt, x, y, depth, 1.f / invW, front, varyings);
        }
    }
}

void drawLine(GLState &g, ProgramObj *prog, Target &tgt, const Vert &a, const Vert &b) {
    // klip mod nær/fjern-plan nok til linjer: brug clipPoly på segmentet
    std::vector<Vert> seg = clipPoly({a, b});
    if (seg.size() < 2) return;
    // tegn alle segmenter af den klippede polygon (normalt ét)
    for (size_t i = 0; i + 1 < seg.size(); i += 2) {
        const Vert &p = seg[i], &q = seg[i + 1];
        int steps = (int)std::ceil(std::max(std::fabs(q.sx - p.sx), std::fabs(q.sy - p.sy)));
        if (steps < 1) steps = 1;
        for (int s = 0; s <= steps; ++s) {
            float t = (float)s / steps;
            float x = p.sx + t * (q.sx - p.sx);
            float y = p.sy + t * (q.sy - p.sy);
            float z = p.sz + t * (q.sz - p.sz);
            int px = (int)std::floor(x), py = (int)std::floor(y);
            std::vector<Value> varyings(p.varyings.size());
            for (size_t k = 0; k < p.varyings.size(); ++k) {
                const Value &va = p.varyings[k];
                const Value &vb = q.varyings[k];
                Value r;
                r.t = va.t;
                for (int c = 0; c < va.arity(); ++c)
                    r.c[(size_t)c] = va.comp(c) + t * (vb.comp(c) - va.comp(c));
                varyings[k] = r;
            }
            shadePixel(g, prog, tgt, px, py, z, p.invW, true, varyings);
        }
    }
}

void drawPoint(GLState &g, ProgramObj *prog, Target &tgt, const Vert &v) {
    if (v.clip.v[3] <= 0) return;
    int px = (int)std::floor(v.sx), py = (int)std::floor(v.sy);
    shadePixel(g, prog, tgt, px, py, v.sz, v.invW, true, v.varyings);
}

Vert toScreen(const GLState &g, const Vert &in) {
    Vert v = in;
    float w = in.clip.v[3];
    if (w != 0.f) {
        v.ndc.v[0] = in.clip.v[0] / w;
        v.ndc.v[1] = in.clip.v[1] / w;
        v.ndc.v[2] = in.clip.v[2] / w;
        v.ndc.v[3] = 1.f / w;
        v.invW = 1.f / w;
    } else {
        v.invW = 0.f;
    }
    v.sx = g.viewport[0] + (v.ndc.v[0] * 0.5f + 0.5f) * g.viewport[2];
    v.sy = g.viewport[1] + (v.ndc.v[1] * 0.5f + 0.5f) * g.viewport[3];
    v.sz = g.depthRangeNear + (v.ndc.v[2] * 0.5f + 0.5f) * (g.depthRangeFar - g.depthRangeNear);
    return v;
}

} // namespace

void drawPrimitives(GLenum mode, GLint first, GLsizei count, GLenum idxType, const void *indices) {
    GLState &g = G();
    static const bool dbg = std::getenv("DRIF_DEBUG") != nullptr;
    if (dbg)
        std::fprintf(stderr, "[drif] draw mode=0x%x count=%d ctx=%d prog=%u\n", mode, count,
                     (int)g.hasContext, g.currentProgram);
    if (!g.hasContext) return;
    if (count <= 0) return;
    auto pit = g.programs.find(g.currentProgram);
    if (pit == g.programs.end() || !pit->second->linked) {
        setError(GL_INVALID_OPERATION);
        return;
    }
    ProgramObj *prog = pit->second.get();
    Target tgt = currentTarget();
    if (dbg) std::fprintf(stderr, "[drif] target %dx%d color=%p\n", tgt.w, tgt.h, (void *)tgt.color);
    if (!tgt.color) {
        setError(GL_INVALID_FRAMEBUFFER_OPERATION);
        return;
    }
    // indekser
    std::vector<GLuint> idx;
    idx.reserve((size_t)count);
    if (idxType != 0) {
        const uint8_t *base = nullptr;
        if (g.boundElementBuffer) {
            auto it = g.buffers.find(g.boundElementBuffer);
            if (it != g.buffers.end()) base = it->second->data.data() + (intptr_t)indices;
        } else {
            base = (const uint8_t *)indices;
        }
        if (!base) { setError(GL_INVALID_OPERATION); return; }
        for (GLsizei i = 0; i < count; ++i) {
            GLuint v = 0;
            if (idxType == GL_UNSIGNED_SHORT) {
                uint16_t x;
                std::memcpy(&x, base + (size_t)i * 2, 2);
                v = x;
            } else if (idxType == GL_UNSIGNED_BYTE) {
                v = base[i];
            } else if (idxType == GL_UNSIGNED_INT) {
                uint32_t x;
                std::memcpy(&x, base + (size_t)i * 4, 4);
                v = x;
            } else {
                setError(GL_INVALID_ENUM);
                return;
            }
            idx.push_back(v);
        }
    } else {
        for (GLsizei i = 0; i < count; ++i) idx.push_back((GLuint)(first + i));
    }
    // kør vertex-shader pr. indeks
    std::vector<Vert> verts(idx.size());
    Interp it;
    it.sampleTex = sampleTextureCb;
    it.sampleCtx = &g;
    for (size_t i = 0; i < idx.size(); ++i) {
        std::vector<Value> attribs(16, Value::makeVec(Value::VEC4, 0, 0, 0, 1));
        for (int s = 0; s < 16; ++s) attribs[(size_t)s] = fetchAttrib(g, s, idx[i]);
        Vec4 pos;
        std::vector<Value> vary;
        if (!runVertexShader(it, prog->lp, attribs, pos, vary)) {
            if (dbg) std::fprintf(stderr, "[drif] VS-fejl: %s\n", it.error.c_str());
            return;
        }
        Vert v;
        v.clip = pos;
        v.varyings = std::move(vary);
        verts[i] = toScreen(g, v);
        if (dbg)
            std::fprintf(stderr, "[drif] v%zu clip=(%f,%f,%f,%f) screen=(%f,%f) vp=(%d,%d,%d,%d)\n", i,
                         pos.v[0], pos.v[1], pos.v[2], pos.v[3], verts[i].sx, verts[i].sy,
                         g.viewport[0], g.viewport[1], g.viewport[2], g.viewport[3]);
    }
    // primitiv-samling
    std::vector<std::array<int, 3>> tris;
    std::vector<std::pair<int, int>> lines;
    std::vector<int> points;
    switch (mode) {
    case GL_TRIANGLES:
        for (int i = 0; i + 2 < (int)verts.size(); i += 3) tris.push_back({i, i + 1, i + 2});
        break;
    case GL_TRIANGLE_STRIP:
        for (int i = 0; i + 2 < (int)verts.size(); ++i) {
            if (i % 2 == 0) tris.push_back({i, i + 1, i + 2});
            else tris.push_back({i + 1, i, i + 2});
        }
        break;
    case GL_TRIANGLE_FAN:
        for (int i = 1; i + 1 < (int)verts.size(); ++i) tris.push_back({0, i, i + 1});
        break;
    case GL_LINES:
        for (int i = 0; i + 1 < (int)verts.size(); i += 2) lines.push_back({i, i + 1});
        break;
    case GL_LINE_STRIP:
        for (int i = 0; i + 1 < (int)verts.size(); ++i) lines.push_back({i, i + 1});
        break;
    case GL_LINE_LOOP:
        for (int i = 0; i + 1 < (int)verts.size(); ++i) lines.push_back({i, i + 1});
        if (verts.size() > 2) lines.push_back({(int)verts.size() - 1, 0});
        break;
    case GL_POINTS:
        for (int i = 0; i < (int)verts.size(); ++i) points.push_back(i);
        break;
    default:
        setError(GL_INVALID_ENUM);
        return;
    }
    for (auto &t : tris) {
        std::vector<Vert> poly = clipPoly({verts[t[0]], verts[t[1]], verts[t[2]]});
        for (size_t i = 1; i + 1 < poly.size(); ++i)
            rasterTriangle(g, prog, tgt, toScreen(g, poly[0]), toScreen(g, poly[i]), toScreen(g, poly[i + 1]));
    }
    for (auto &l : lines) drawLine(g, prog, tgt, verts[l.first], verts[l.second]);
    for (int p : points) drawPoint(g, prog, tgt, verts[p]);
}

} // namespace drif
