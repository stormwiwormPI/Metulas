// Valve's SteamVR interface in the room: where every surface of the page is, what a hand points at and how a window is carried.
// Used by Metulas itself (main.cpp) and by the menu inside games (xr_shim.cpp), so both behave the same.
#pragma once

// The Steam interface: every surface is a curved panel of its own in the room; scene.js works out where, like the Frame's compositor.
// base: 0 stands in the room, 1 hangs on the head, 2 / 3 on the left / right hand. own: 0 a place of the web page, else 1 + the panel whose picture it shows
struct SteamLayer { int id, base, own; bool hit, laser, carried, ray; float a, tint[3], R, pitch, x0, x1, y0, y1, s[4], push; M4 m, w; };
static constexpr int STEAM_MAX = 40, STEAM_SEG = 24, STEAM_N = 29;
static struct { bool on = false; int n = 0; float mat[16]; float w = 1, h = 1, laser = 0; SteamLayer l[STEAM_MAX]; } gSteam;
struct SteamHit { int i = -1; float t = 1e9f, x = 0, y = 0; V3 p{}; Q4 rot{0, 0, 0, 1}; };
static V3 steamPoint(const SteamLayer &l, float x, float y) {
    const float up = y * cosf(l.pitch), dp = y * sinf(l.pitch);
    V3 p = v3(x, up, dp);
    if (l.R > 0.f) { const float a = x / l.R, q = l.R - dp; p = v3(q * sinf(a), up, l.R - q * cosf(a)); }
    const float *m = l.w.m;
    return v3(m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12], m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13], m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14]);
}
static Q4 steamTurn(V3 X, V3 Y) {
    const V3 Z = cross(X, Y);
    const float t = X.x + Y.y + Z.z;
    Q4 q;
    if (t > 0.f) { const float s = sqrtf(t + 1.f) * 2.f; q = {(Y.z - Z.y) / s, (Z.x - X.z) / s, (X.y - Y.x) / s, s / 4.f}; }
    else if (X.x > Y.y && X.x > Z.z) { const float s = sqrtf(1.f + X.x - Y.y - Z.z) * 2.f; q = {s / 4.f, (Y.x + X.y) / s, (Z.x + X.z) / s, (Y.z - Z.y) / s}; }
    else if (Y.y > Z.z) { const float s = sqrtf(1.f + Y.y - X.x - Z.z) * 2.f; q = {(Y.x + X.y) / s, s / 4.f, (Z.y + Y.z) / s, (Z.x - X.z) / s}; }
    else { const float s = sqrtf(1.f + Z.z - X.x - Y.y) * 2.f; q = {(Z.x + X.z) / s, (Z.y + Y.z) / s, s / 4.f, (X.y - Y.x) / s}; }
    return q;
}
/** A window that is being carried by its bar. The page says which surfaces belong to it and how it may move, the moving itself happens here at the
 * full frame rate: a web page is too slow for that. Afterwards the page asks where the window ended up. */
/** The hands and the head of this frame. */
struct SteamIn { struct Hand { V3 p; Q4 q; bool ok; float trigger, stick; } h[2]; V3 head; double time; };
static struct SteamGrab {
    std::mutex mx;
    bool fresh = false, live = false, held = false, ended = false, align = false;
    int id = 0, hand = 1, frames = 0;
    float in[14] = {0}, mn = 0, far = 0, lerp = 1, scroll = 0;
    V3 p0{}, p{}, op{}; Q4 q0{0, 0, 0, 1}, q{0, 0, 0, 1}, oq{0, 0, 0, 1};      // where it was picked up, where it is now, and its place seen from the pointer
    double last = 0;
    bool was[2] = {false, false}; double pressAt[2] = {-9, -9}; V3 pp[2]{}; Q4 pq[2]{{0, 0, 0, 1}, {0, 0, 0, 1}};
} gGrab;
static void steamGrabTick(const SteamIn &in) {
    SteamGrab &g = gGrab;
    for (int i = 0; i < 2; i++) {
        const SteamIn::Hand &h = in.h[i];
        const bool d = h.ok && h.trigger > .6f;
        if (d && !g.was[i]) { g.pressAt[i] = in.time; g.pp[i] = h.p; g.pq[i] = h.q; }
        g.was[i] = d;
    }
    std::lock_guard<std::mutex> lk(g.mx);
    if (g.fresh) {
        const float *f = g.in;
        g.fresh = false; g.live = true; g.ended = false; g.frames = 0;
        g.id = (int) f[0]; g.hand = f[1] < 2.5f ? 0 : 1;
        g.p = g.p0 = v3(f[2], f[3], f[4]); g.q = g.q0 = {f[6], f[7], f[8], f[5]};
        g.mn = f[9]; g.far = f[10]; g.align = f[11] > .5f; g.lerp = f[12]; g.scroll = f[13];
        const SteamIn::Hand &h = in.h[g.hand];
        g.held = g.was[g.hand];
        // the page needs a moment before it knows about the press: hold the window where it was taken, not where the pointer is by now
        const bool pr = g.held && in.time - g.pressAt[g.hand] < 1.5;
        const V3 rp = pr ? g.pp[g.hand] : h.p; const Q4 rq = pr ? g.pq[g.hand] : h.q;
        g.op = qrot(qconj(rq), sub(g.p0, rp)); g.oq = qmul(qconj(rq), g.q0);
        g.last = in.time;
    }
    if (!g.live || !g.held) return;
    const SteamIn::Hand &h = in.h[g.hand];
    if (!g.was[g.hand]) { g.held = false; return; }
    const float dt = std::min(.05f, std::max(0.f, (float) (in.time - g.last)));
    g.last = in.time; g.frames++;
    if (g.scroll > 0.f && fabsf(h.stick) > .15f) g.op = mul(g.op, 1.f + h.stick * dt * g.scroll * .25f);
    V3 p = add(h.p, qrot(h.q, g.op)), hd = sub(p, in.head);
    Q4 q = qmul(h.q, g.oq);
    const float D = std::max(.001f, len(hd)), z = std::min(g.far > 0.f ? g.far : 1e9f, std::max(g.mn, D)) / D;
    p = add(in.head, mul(hd, z));
    if (g.align) { const V3 c = sub(in.head, p); q = qmul(qaxis(v3(0, 1, 0), atan2f(c.x, c.z)), qaxis(v3(1, 0, 0), -atan2f(c.y, hypotf(c.x, c.z)))); }
    const float a = g.lerp >= 1.f ? 1.f : 1.f - powf(1.f - std::min(.95f, std::max(.05f, g.lerp * 2.4f)), dt * 72.f);
    g.p = add(g.p, mul(sub(p, g.p), a));
    g.q = qnlerp(g.q, q, a);
    const Q4 dq = qmul(g.q, qconj(g.q0));
    const M4 m = trs(sub(g.p, qrot(dq, g.p0)), dq, v3(1, 1, 1));
    for (int i = 0; i < gSteam.n; i++) if (gSteam.l[i].carried) gSteam.l[i].w = mmul(m, gSteam.l[i].m);
}

/** What a ray meets first. With an id only that surface counts, also beside its edges (while it is being dragged). */
static SteamHit steamPick(V3 o, V3 d, int id = -1) {
    SteamHit best;
    float score = 1e9f;
    for (int i = 0; i < gSteam.n; i++) {
        const SteamLayer &l = gSteam.l[i];
        if (id >= 0 ? l.id != id : !l.hit) continue;
        const int seg = l.R > 0.f ? STEAM_SEG : 1;
        float miss = 1e9f;
        V3 a = steamPoint(l, l.x0, l.y1);
        for (int k = 0; k < seg; k++) {
            const float xa = l.x0 + (l.x1 - l.x0) * k / seg, xb = l.x0 + (l.x1 - l.x0) * (k + 1) / seg;
            const V3 b = steamPoint(l, xb, l.y1), c = steamPoint(l, xa, l.y0), du = sub(b, a), dv = sub(c, a), n = cross(dv, du), at = a;
            a = b;
            const float dn = dot(n, d);
            if (dn >= 0.f) continue;                                    // from behind
            const float t = dot(n, sub(at, o)) / dn;
            if (t < 0.02f) continue;
            const V3 p = add(o, mul(d, t)), q = sub(p, at);
            const float u = dot(q, du) / dot(du, du), v = dot(q, dv) / dot(dv, dv);
            if (id < 0 && (u < (k ? -.004f : 0.f) || u > (k < seg - 1 ? 1.004f : 1.f) || v < 0.f || v > 1.f)) continue;     // the strips overlap a little: no gaps to point through
            const float out = std::max(0.f, -u) + std::max(0.f, u - 1.f);
            if (id >= 0 ? out >= miss : t + l.push >= score) continue;
            miss = out; score = t + l.push;
            best.i = i; best.t = t; best.p = p;
            best.x = std::max(0.f, std::min(0.9995f, (k + u) / seg));
            best.y = std::max(0.f, std::min(0.9995f, v));
            best.rot = steamTurn(norm(du), norm(mul(dv, -1.f)));
        }
    }
    return best;
}
/** The pointer of this frame: a surface that is held keeps the pointer until it is let go. */
static SteamHit steamPointAt(const SteamIn &in, V3 o, V3 d, bool trig) {
    static int held = -1;
    static bool was = false;
    steamGrabTick(in);                                              // first the window, then the pointer on it
    if (!gSteam.on) { held = -1; was = trig; return {}; }
    SteamHit h;
    if (held >= 0 && trig) h = steamPick(o, d, held);
    if (h.i < 0) { held = -1; h = steamPick(o, d); if (trig && !was && h.i >= 0) held = gSteam.l[h.i].id; }
    was = trig;
    return h;
}
/** How much of a Metulas panel is in use (0..1 each way). False when there is no such panel. */
static bool steamOwn(int panel, float &u, float &v);
/** The page's list (see list() in scene.js) becomes surfaces in the room. h: the hands themselves, r: where they point from. */
static void steamPlace(const float *f, int n, V3 headP, Q4 headQ, const V3 hp[2], const Q4 hq[2], const V3 rp[2], const Q4 rq[2]) {
    n = std::min(n, STEAM_MAX);
    const M4 dev[4] = {ident(), trs(headP, headQ, v3(1, 1, 1)), trs(hp[0], hq[0], v3(1, 1, 1)), trs(hp[1], hq[1], v3(1, 1, 1))};
    M4 carry = ident();
    {
        std::lock_guard<std::mutex> lk(gGrab.mx);
        if (gGrab.live) { const Q4 dq = qmul(gGrab.q, qconj(gGrab.q0)); carry = trs(sub(gGrab.p, qrot(dq, gGrab.p0)), dq, v3(1, 1, 1)); }
    }
    for (int i = 0; i < n; i++) {
        const float *q = f + STEAM_N * i;
        SteamLayer &l = gSteam.l[i];
        const int fl = (int) lroundf(q[1]);
        l.id = (int) lroundf(q[0]);
        l.hit = fl & 1; l.laser = fl & 2; l.base = fl >> 4 & 3; l.own = fl >> 6 & 15; l.carried = fl & 1024; l.ray = fl & 2048;
        l.a = q[2]; l.tint[0] = q[3]; l.tint[1] = q[4]; l.tint[2] = q[5];
        l.R = q[6]; l.pitch = q[7]; l.x0 = q[8]; l.x1 = q[9]; l.y0 = q[10]; l.y1 = q[11];
        for (int j = 0; j < 4; j++) l.s[j] = q[12 + j];
        if (l.own > 0) { l.s[0] = l.s[1] = 0.f; if (!steamOwn(l.own - 1, l.s[2], l.s[3])) l.own = 0; }
        M4 &m = l.m;
        m = ident();
        for (int c = 0; c < 4; c++) for (int r = 0; r < 3; r++) m.m[c * 4 + r] = q[16 + c * 3 + r];
        l.push = q[28];
        l.w = l.carried ? mmul(carry, m) : l.base ? mmul(l.ray && l.base > 1 ? trs(rp[l.base - 2], rq[l.base - 2], v3(1, 1, 1)) : dev[l.base], m) : m;
    }
    gSteam.n = n;
}
/** Metulas' own window beside Valve's (the PC's screen while another page is open): it stands at the right edge of the big window, turned a bit further towards
 * the viewer, so it fits whatever size that window has and goes along when it is moved. ratio: height by width. */
static bool steamBeside(float ratio, V3 &pos, Q4 &rot, float &width) {
    const SteamLayer *b = nullptr; float area = .12f;
    for (int i = 0; i < gSteam.n; i++) {
        const SteamLayer &l = gSteam.l[i];
        if (l.laser || l.base || l.a < .3f) continue;
        const float *m = l.w.m, k = m[0] * m[0] + m[1] * m[1] + m[2] * m[2], ar = (l.x1 - l.x0) * (l.y1 - l.y0) * k;
        if (ar > area) { area = ar; b = &l; }
    }
    if (!b) return false;
    const float ym = (b->y0 + b->y1) * .5f, w = b->x1 - b->x0;
    const V3 e = steamPoint(*b, b->x1, ym), in = steamPoint(*b, b->x1 - w * .02f, ym), up0 = steamPoint(*b, b->x1, b->y1), dn = steamPoint(*b, b->x1, b->y0);
    const auto one = [](V3 a) { const float d = std::max(1e-6f, sqrtf(a.x * a.x + a.y * a.y + a.z * a.z)); return v3(a.x / d, a.y / d, a.z / d); };
    const V3 hv = sub(up0, dn), T = one(sub(e, in)), Y = one(hv), N = cross(T, Y);
    const float high = sqrtf(hv.x * hv.x + hv.y * hv.y + hv.z * hv.z), c = cosf(.40f), s = sinf(.40f);
    const V3 X = v3(T.x * c + N.x * s, T.y * c + N.y * s, T.z * c + N.z * s), Z = cross(X, Y);
    width = std::min(.95f, high * .92f / std::max(.3f, ratio));
    const float along = .035f + width * .5f, back = width * .06f;
    pos = v3(e.x + X.x * along - Z.x * back, e.y + X.y * along - Z.y * back, e.z + X.z * along - Z.z * back);
    rot = steamTurn(X, Y);
    return true;
}
/** Bars and handles show themselves only while somebody points at the menu. had: it was there in the last frame, too. */
static void steamLaser(bool ok, V3 o, V3 d, double time, bool had) {
    static double seen = 0;
    if (gSteam.n > 0 && ok && steamPick(o, d).i >= 0) seen = time;
    const float want = gSteam.n > 0 && time - seen < 0.6 ? 1.f : 0.f;
    if (!had) gSteam.laser = want;
    gSteam.laser += std::max(-0.09f, std::min(0.16f, want - gSteam.laser));
}
