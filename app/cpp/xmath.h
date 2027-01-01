// Small column-major math helpers for the v44 shell renderer.
#pragma once
#include <math.h>
#include <string.h>

struct V3 { float x, y, z; };
struct Q4 { float x, y, z, w; };
struct M4 { float m[16]; };

static inline V3 v3(float x, float y, float z) { return {x, y, z}; }
static inline V3 add(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
static inline V3 sub(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static inline V3 mul(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
static inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static inline float len(V3 a) { return sqrtf(dot(a, a)); }
static inline V3 norm(V3 a) { float l = len(a); return l > 1e-6f ? mul(a, 1.f / l) : a; }

static inline Q4 qmul(Q4 a, Q4 b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
static inline Q4 qaxis(V3 axis, float ang) {
    float s = sinf(ang * .5f);
    return {axis.x * s, axis.y * s, axis.z * s, cosf(ang * .5f)};
}
static inline V3 qrot(Q4 q, V3 v) {
    V3 u = {q.x, q.y, q.z};
    V3 t = mul(cross(u, v), 2.f);
    return add(add(v, mul(t, q.w)), cross(u, t));
}
static inline Q4 qconj(Q4 q) { return {-q.x, -q.y, -q.z, q.w}; }
static inline Q4 qnlerp(Q4 a, Q4 b, float t) {
    if (a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0) b = {-b.x, -b.y, -b.z, -b.w};
    Q4 r = {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t};
    float l = sqrtf(r.x * r.x + r.y * r.y + r.z * r.z + r.w * r.w);
    return {r.x / l, r.y / l, r.z / l, r.w / l};
}

static inline M4 ident() { M4 r; memset(&r, 0, sizeof r); r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1; return r; }
static inline M4 mmul(const M4 &a, const M4 &b) {
    M4 r;
    for (int c = 0; c < 4; c++)
        for (int rr = 0; rr < 4; rr++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a.m[k * 4 + rr] * b.m[c * 4 + k];
            r.m[c * 4 + rr] = s;
        }
    return r;
}
static inline M4 trs(V3 t, Q4 q, V3 s) {
    float x = q.x, y = q.y, z = q.z, w = q.w;
    M4 r;
    r.m[0] = (1 - 2 * (y * y + z * z)) * s.x; r.m[1] = 2 * (x * y + z * w) * s.x; r.m[2] = 2 * (x * z - y * w) * s.x; r.m[3] = 0;
    r.m[4] = 2 * (x * y - z * w) * s.y; r.m[5] = (1 - 2 * (x * x + z * z)) * s.y; r.m[6] = 2 * (y * z + x * w) * s.y; r.m[7] = 0;
    r.m[8] = 2 * (x * z + y * w) * s.z; r.m[9] = 2 * (y * z - x * w) * s.z; r.m[10] = (1 - 2 * (x * x + y * y)) * s.z; r.m[11] = 0;
    r.m[12] = t.x; r.m[13] = t.y; r.m[14] = t.z; r.m[15] = 1;
    return r;
}
// inverse of a rigid transform (rotation + translation)
static inline M4 viewFromPose(V3 p, Q4 q) {
    Q4 c = qconj(q);
    return trs(qrot(c, mul(p, -1)), c, v3(1, 1, 1));
}
static inline M4 projFov(float l, float r, float u, float d, float n, float f) {
    float tl = tanf(l), tr = tanf(r), tu = tanf(u), td = tanf(d);
    M4 m; memset(&m, 0, sizeof m);
    m.m[0] = 2 / (tr - tl); m.m[8] = (tr + tl) / (tr - tl);
    m.m[5] = 2 / (tu - td); m.m[9] = (tu + td) / (tu - td);
    m.m[10] = -(f + n) / (f - n); m.m[14] = -2 * f * n / (f - n); m.m[11] = -1;
    return m;
}
