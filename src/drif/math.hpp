#pragma once
// Drif: lille vektor/matematik-lag (kolonne-major som GL).
#include <cmath>
#include <cstdint>

namespace drif {

struct Vec2 { float x = 0, y = 0; };
struct Vec3 { float x = 0, y = 0, z = 0; };

struct Vec4 {
    float v[4] = {0, 0, 0, 0};
    float &operator[](int i) { return v[i]; }
    float operator[](int i) const { return v[i]; }
};

struct Mat4 {
    // kolonne-major: m[col*4 + row]
    float m[16] = {0};
    static Mat4 identity() {
        Mat4 r;
        r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f;
        return r;
    }
    float &at(int col, int row) { return m[col * 4 + row]; }
    float at(int col, int row) const { return m[col * 4 + row]; }
};

inline Vec4 operator*(const Mat4 &m, const Vec4 &x) {
    Vec4 r;
    for (int row = 0; row < 4; ++row) {
        float s = 0;
        for (int col = 0; col < 4; ++col) s += m.at(col, row) * x.v[col];
        r.v[row] = s;
    }
    return r;
}

inline float dot3(const Vec4 &a, const Vec4 &b) {
    return a.v[0] * b.v[0] + a.v[1] * b.v[1] + a.v[2] * b.v[2];
}

} // namespace drif
