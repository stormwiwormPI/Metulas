// The menu in photos and videos that are made inside a game. The game's own picture has no menu in it (the headset's compositor lays that over it), so the
// menu is painted onto the copy: every window, the controllers and the laser, each where the player sees it. All of this happens on a thread of its own,
// with ordinary memory, so it is the same for OpenGL and Vulkan games and the game doesn't wait for it.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

/** From a pixel of the photo to a direction: the eye, and the tangents at the photo's own edges. Rows of the photo run from the bottom to the top. */
struct CapView { V3 p{}; Q4 q{0, 0, 0, 1}; float l = -1, r = 1, d = -1, u = 1; };
/** A picture, rows from the top to the bottom (or the other way round), colours already multiplied by alpha. */
struct CapImg { const uint8_t *px = nullptr; int w = 0, h = 0; bool up = false; };
struct CapLayer {
    int src = 0;                                    // 0.. a panel, CAP_PAGE Valve's page, CAP_FILM the PC's screen
    float uv[4] = {0, 0, 1, 1};                     // left, top, right, bottom of its part of the picture
    V3 p{}; Q4 q{0, 0, 0, 1};
    float w = 0, h = 0;                             // flat
    float R = 0, ang = 0;                           // or bent: p is then the middle of the circle
    float s[4] = {1, 1, 1, 1};
};
enum { CAP_PAGE = 100, CAP_FILM = 101 };

/** The same picture at half the size: small text stays readable instead of flickering. */
static void capHalf(const uint8_t *src, int w, int h, std::vector<uint8_t> &out) {
    const int W = w / 2, H = h / 2;
    out.resize((size_t) W * H * 4);
    for (int y = 0; y < H; y++) {
        const uint32_t *a = (const uint32_t *) src + (size_t) (2 * y) * w, *b = a + w;
        uint32_t *o = (uint32_t *) out.data() + (size_t) y * W;
        constexpr uint32_t M = 0x00ff00ffu, two = 0x00020002u;
        for (int x = 0; x < W; x++) {
            const uint32_t p = a[2 * x], q = a[2 * x + 1], r = b[2 * x], s = b[2 * x + 1];
            o[x] = (((p & M) + (q & M) + (r & M) + (s & M) + two) >> 2 & M) | (((p >> 8 & M) + (q >> 8 & M) + (r >> 8 & M) + (s >> 8 & M) + two) >> 2 & M) << 8;
        }
    }
}

/** A flat piece: c its middle, X and Y from there to its right and its upper edge. */
static void capFlat(uint8_t *dst, int W, int H, const CapView &v, V3 c, V3 X, V3 Y, const float uv[4], const CapImg &im, const float s[4]) {
    if (!im.px || im.w < 2 || im.h < 2 || s[3] <= .004f) return;
    const Q4 back = qconj(v.q);
    c = vrot(back, vsub(c, v.p)); X = vrot(back, X); Y = vrot(back, Y);
    const V3 n = vcross(X, Y);
    const float cn = vdot(c, n), xx = vdot(X, X), yy = vdot(Y, Y);
    if (xx < 1e-12f || yy < 1e-12f || fabsf(cn) < 1e-12f) return;
    const float ax = (v.r - v.l) / W, ay = (v.u - v.d) / H, bx = v.l + ax * .5f, by = v.d + ay * .5f;       // pixel -> tangent
    // where it can be at all
    int x0 = 0, y0 = 0, x1 = W, y1 = H; bool front = true; float fx0 = 1e9f, fy0 = 1e9f, fx1 = -1e9f, fy1 = -1e9f;
    for (int k = 0; k < 4; k++) {
        const V3 e = vadd(c, vadd(vmul(X, k & 1 ? 1.f : -1.f), vmul(Y, k & 2 ? 1.f : -1.f)));
        if (e.z > -.02f) { front = false; continue; }
        const float px = (e.x / -e.z - bx) / ax, py = (e.y / -e.z - by) / ay;
        fx0 = std::min(fx0, px); fx1 = std::max(fx1, px); fy0 = std::min(fy0, py); fy1 = std::max(fy1, py);
    }
    if (fx1 < fx0) return;                          // behind the eye
    if (front) {
        if (fx1 < 0 || fy1 < 0 || fx0 > W || fy0 > H) return;
        x0 = std::max(0, (int) floorf(fx0)); y0 = std::max(0, (int) floorf(fy0)); x1 = std::min(W, (int) ceilf(fx1) + 1); y1 = std::min(H, (int) ceilf(fy1) + 1);
    }
    // a ray (tx, ty, -1) * k meets the plane at k = c.n / ray.n; its place there, from -1 to 1 both ways, is A / D and B / D, and all three grow evenly along a row
    const float cX = vdot(c, X), cY = vdot(c, Y), sg = cn < 0 ? -1.f : 1.f;
    const V3 nd = vmul(n, sg), na = vmul(vsub(vmul(X, cn), vmul(n, cX)), sg / xx), nb = vmul(vsub(vmul(Y, cn), vmul(n, cY)), sg / yy);
    const float du = (uv[2] - uv[0]) * im.w * .5f, dv = (uv[3] - uv[1]) * im.h * .5f, mu = (uv[0] + uv[2]) * im.w * .5f - .5f, mv = (uv[1] + uv[3]) * im.h * .5f - .5f;
    const float maxU = (float) (im.w - 1), maxV = (float) (im.h - 1);
    auto part = [](float f) { return (uint32_t) lroundf(std::max(0.f, std::min(1.f, f)) * 256); };
    const uint32_t s0 = part(s[0]), s1 = part(s[1]), s2 = part(s[2]), s3 = part(s[3]);
    const bool plain = s0 == 256 && s1 == 256 && s2 == 256 && s3 == 256;
    const uint32_t *px = (const uint32_t *) im.px;
    constexpr uint32_t M = 0x00ff00ffu;
    for (int y = y0; y < y1; y++) {
        const float ty = by + ay * y;
        const float D0 = nd.x * bx + nd.y * ty - nd.z, A0 = na.x * bx + na.y * ty - na.z, B0 = nb.x * bx + nb.y * ty - nb.z, Dx = nd.x * ax, Ax = na.x * ax, Bx = nb.x * ax;
        // the pixels of this row that lie on it
        float from = (float) x0, to = (float) x1 - 1;
        auto keep = [&](float f0, float fx) { if (fabsf(fx) < 1e-12f) { if (f0 < 0) to = -1; } else if (fx > 0) from = std::max(from, -f0 / fx); else to = std::min(to, -f0 / fx); };       // f0 + fx * x >= 0
        keep(D0 - 1e-9f, Dx); keep(A0 + D0, Ax + Dx); keep(D0 - A0, Dx - Ax); keep(B0 + D0, Bx + Dx); keep(D0 - B0, Dx - Bx);
        if (!(from <= to)) continue;
        const int xa = (int) ceilf(from), xb = std::min(x1, (int) floorf(to) + 1);
        uint32_t *o = (uint32_t *) dst + (size_t) y * W;
        auto at = [&](int x_, float &u, float &v_) {
            const float k = 1.f / std::max(1e-9f, D0 + Dx * x_);
            u = std::max(0.f, std::min(maxU, mu + (A0 + Ax * x_) * k * du)); v_ = std::max(0.f, std::min(maxV, mv - (B0 + Bx * x_) * k * dv));
        };
        for (int x_ = xa; x_ < xb;) {               // exact every 16 pixels, straight in between
            const int e = std::min(xb, x_ + 16);
            float ua, va, ub, vb; at(x_, ua, va); at(e - 1, ub, vb);
            const int steps = std::max(1, e - 1 - x_);
            int32_t U = (int32_t) (ua * 65536.f), V = (int32_t) (va * 65536.f); const int32_t Us = (int32_t) ((ub - ua) * 65536.f / steps), Vs = (int32_t) ((vb - va) * 65536.f / steps);
            for (; x_ < e; x_++, U += Us, V += Vs) {
                const int iu = std::min(U >> 16, im.w - 1), iv = std::min(V >> 16, im.h - 1), ju = std::min(iu + 1, im.w - 1), jv = std::min(iv + 1, im.h - 1);
                const uint32_t *ra = px + (size_t) (im.up ? im.h - 1 - iv : iv) * im.w, *rb = px + (size_t) (im.up ? im.h - 1 - jv : jv) * im.w;
                const uint32_t a = ra[iu], b = ra[ju], c_ = rb[iu], d = rb[ju];
                if (!(a | b | c_ | d)) continue;
                const uint32_t wu = (uint32_t) (U >> 8) & 255, wv = (uint32_t) (V >> 8) & 255;
                const uint32_t t0 = (((a & M) * (256 - wu) + (b & M) * wu) >> 8) & M, t1 = (((a >> 8 & M) * (256 - wu) + (b >> 8 & M) * wu) >> 8) & M;
                const uint32_t b0 = (((c_ & M) * (256 - wu) + (d & M) * wu) >> 8) & M, b1 = (((c_ >> 8 & M) * (256 - wu) + (d >> 8 & M) * wu) >> 8) & M;
                uint32_t rb_ = ((t0 * (256 - wv) + b0 * wv) >> 8) & M, ga = ((t1 * (256 - wv) + b1 * wv) >> 8) & M;     // red and blue, green and alpha
                if (!plain) { rb_ = ((rb_ & 255) * s0 >> 8) | ((rb_ >> 16) * s2 >> 8) << 16; ga = ((ga & 255) * s1 >> 8) | ((ga >> 16) * s3 >> 8) << 16; }
                const uint32_t al = ga >> 16;
                if (al >= 254) { o[x_] = 0xff000000u | rb_ | (ga & 255) << 8; continue; }
                const uint32_t rest = 256 - al - (al >> 7), was = o[x_];
                const uint32_t r2 = (was & M) * rest, g2 = (was >> 8 & 255) * rest;
                const uint32_t r = std::min(255u, (rb_ & 255) + (r2 >> 8 & 255)), bl = std::min(255u, (rb_ >> 16) + (r2 >> 24)), g = std::min(255u, (ga & 255) + (g2 >> 8));
                o[x_] = 0xff000000u | bl << 16 | g << 8 | r;
            }
        }
    }
}

/** How many pixels of its picture one pixel of the photo covers. */
static float capShrink(const CapView &v, int W, const CapLayer &l, int imgW) {
    const float width = l.R > 0 ? l.R * l.ang : l.w;
    const V3 mid = l.R > 0 ? vadd(l.p, vrot(l.q, V3{0, 0, -l.R})) : l.p;
    const float far = std::max(.1f, vlen(vsub(mid, v.p))), seen = width / far / (v.r - v.l) * W;
    return seen > 1.f ? (l.uv[2] - l.uv[0]) * imgW / seen : 1.f;
}

static void capLayer(uint8_t *dst, int W, int H, const CapView &v, const CapLayer &l, const CapImg &im) {
    if (l.R <= 0.f) { capFlat(dst, W, H, v, l.p, vrot(l.q, V3{l.w * .5f, 0, 0}), vrot(l.q, V3{0, l.h * .5f, 0}), l.uv, im, l.s); return; }
    const int n = std::max(1, std::min(48, (int) ceilf(l.ang / .07f)));          // a bent window is a row of narrow flat ones
    for (int i = 0; i < n; i++) {
        const float a = l.ang * ((float) i / n - .5f), b = l.ang * ((float) (i + 1) / n - .5f);
        const V3 A{l.R * sinf(a), 0, -l.R * cosf(a)}, B{l.R * sinf(b), 0, -l.R * cosf(b)};
        const float uv[4] = {l.uv[0] + (l.uv[2] - l.uv[0]) * i / n, l.uv[1], l.uv[0] + (l.uv[2] - l.uv[0]) * (i + 1) / n, l.uv[3]};
        capFlat(dst, W, H, v, vadd(l.p, vrot(l.q, vmul(vadd(A, B), .5f))), vrot(l.q, vmul(vsub(B, A), .5f)), vrot(l.q, V3{0, l.h * .5f, 0}), uv, im, l.s);
    }
}

/** A picture that was drawn for (nearly) the same eye: the controllers and the laser. Most of it is empty. */
static void capEye(uint8_t *dst, int W, int H, const CapView &v, const CapView &e, const CapImg &im) {
    if (!im.px) return;
    int x0 = im.w, x1 = -1, y0 = im.h, y1 = -1;
    for (int y = 0; y < im.h; y++) {
        const uint32_t *r = (const uint32_t *) im.px + (size_t) y * im.w; uint32_t any = 0;
        for (int x = 0; x < im.w; x++) any |= r[x];
        if (!any) continue;
        int a = 0, b = im.w - 1; while (!r[a]) a++; while (!r[b]) b--;
        x0 = std::min(x0, a); x1 = std::max(x1, b); y0 = std::min(y0, y); y1 = y;
    }
    if (x1 < 0) return;
    x0 = std::max(0, x0 - 1); y0 = std::max(0, y0 - 1); x1 = std::min(im.w, x1 + 2); y1 = std::min(im.h, y1 + 2);
    const float l = e.l + (e.r - e.l) * x0 / im.w, r = e.l + (e.r - e.l) * x1 / im.w, lo = (float) y0 / im.h, hi = (float) y1 / im.h;       // rows as stored
    const float d = im.up ? e.d + (e.u - e.d) * lo : e.u - (e.u - e.d) * hi, u = im.up ? e.d + (e.u - e.d) * hi : e.u - (e.u - e.d) * lo;
    const float uv[4] = {(float) x0 / im.w, im.up ? 1.f - hi : lo, (float) x1 / im.w, im.up ? 1.f - lo : hi}, one[4] = {1, 1, 1, 1};
    capFlat(dst, W, H, v, vadd(v.p, vrot(e.q, V3{(l + r) * .5f, (d + u) * .5f, -1.f})), vrot(e.q, V3{(r - l) * .5f, 0, 0}), vrot(e.q, V3{0, (u - d) * .5f, 0}), uv, im, one);
}
