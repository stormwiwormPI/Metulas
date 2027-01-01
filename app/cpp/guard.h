// Metulas' own boundary: the line on the floor, the wall that comes up when you get close, setting the floor and drawing the line.
// Behaviour and measures follow the Guardian program of Quest firmware v57 (a hole of 20 cm around head and hands, a red ring, crosses that
// grow into a grid); looks of the other versions come from Guard.java. Included by main.cpp, one translation unit.
#pragma once

enum { GD_OFF, GD_WATCH, GD_FLOOR, GD_DRAW, GD_SHOW, GD_BRUSH };       // BRUSH: SteamVR's way, the trigger paints more floor onto what is there
enum { GS_QUEST, GS_RIFT, GS_STEAM_GRID, GS_STEAM_SQUARES, GS_FLOOR_ONLY, GS_V1, GS_V17 };
struct P2 { float x, z; };
struct GV { float x, y, z, u, v, k; };       // k: 0 line, 1 wall, 2 floor crosses, 3 pointer on the floor

static struct Guard {
    std::mutex mx;
    int mode = GD_OFF, style = GS_QUEST;
    float cell = .2f, thick = .022f, arm = .16f, top = 2.4f, sens = 1.f, range = 0.f;       // range: SteamVR's fade distance, 0 = the headset's own rule
    float col[4][3] = {{.11f, .45f, 1.f}, {.05f, .93f, .98f}, {.93f, .07f, .90f}, {.41f, .16f, 1.f}};
    std::vector<P2> poly, path;              // the boundary and the line being drawn, metres, in the room's space
    bool circle = false, seek = false, force = false, follow = false; int floorLine = 0; float line = 0;       // floorLine: 1 the line on the floor when you look down, 2 always. force: SteamVR shows the walls; follow: the view was recentered, a circle comes along
    float floorY = 0.f;
    int rev = 1, built = 0;                  // rev counts every change, also for the shell
    std::vector<unsigned char> mask;         // the floor under the brush, 5 cm squares
    P2 maskAt{0, 0}, brushWas{0, 0};
    // what the last frame found
    bool out = false, down = false, drawing = false, aimOk = false, headOk = false;
    float rise = 0.f, fade = 0.f, headIn = 9.f, handIn = 9.f, prevIn[3] = {9.f, 9.f, 9.f};
    P2 aim{0, 0};
    V3 dev[3];                               // head, left, right in the room's space
    bool devOk[3] = {false, false, false};
    V3 at{0, 0, 0}; float yaw = 0.f;         // the room's space inside the app's space
    GLuint prog = 0, vao = 0, vbo = 0;
    int nLine = 0, nWall = 0, nFill = 0, cap = 0;
    double t = 0;
} gGuard;

// ---- plane geometry

static float gdDist(P2 a, P2 b) { return hypotf(a.x - b.x, a.z - b.z); }
static float gdArea(const std::vector<P2> &p) {
    float a = 0;
    for (size_t i = 0, n = p.size(); i < n; i++) { const P2 &q = p[(i + 1) % n]; a += p[i].x * q.z - q.x * p[i].z; }
    return a * .5f;
}
static bool gdInside(const std::vector<P2> &p, P2 q) {
    bool in = false;
    for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++)
        if ((p[i].z > q.z) != (p[j].z > q.z) && q.x < (p[j].x - p[i].x) * (q.z - p[i].z) / (p[j].z - p[i].z) + p[i].x) in = !in;
    return in;
}
static float gdEdge(const std::vector<P2> &p, P2 q) {
    float best = 1e9f;
    for (size_t i = 0, n = p.size(); i < n; i++) {
        const P2 a = p[i], b = p[(i + 1) % n];
        const float dx = b.x - a.x, dz = b.z - a.z, l = dx * dx + dz * dz;
        const float t = l > 1e-9f ? std::max(0.f, std::min(1.f, ((q.x - a.x) * dx + (q.z - a.z) * dz) / l)) : 0.f;
        best = std::min(best, hypotf(q.x - a.x - dx * t, q.z - a.z - dz * t));
    }
    return best;
}
static bool gdCross(P2 a, P2 b, P2 c, P2 d, P2 &x) {
    const float rx = b.x - a.x, rz = b.z - a.z, sx = d.x - c.x, sz = d.z - c.z, k = rx * sz - rz * sx;
    if (fabsf(k) < 1e-9f) return false;
    const float t = ((c.x - a.x) * sz - (c.z - a.z) * sx) / k, u = ((c.x - a.x) * rz - (c.z - a.z) * rx) / k;
    if (t < 0 || t > 1 || u < 0 || u > 1) return false;
    x = {a.x + rx * t, a.z + rz * t};
    return true;
}
static void gdThin(const std::vector<P2> &p, size_t a, size_t b, float eps, std::vector<char> &keep) {
    if (b <= a + 1) return;
    float far = 0; size_t at = a;
    const std::vector<P2> seg = {p[a], p[b]};
    for (size_t i = a + 1; i < b; i++) { float d = gdEdge(seg, p[i]); if (d > far) { far = d; at = i; } }
    if (far > eps) { keep[at] = 1; gdThin(p, a, at, eps, keep); gdThin(p, at, b, eps, keep); }
}
/** Makes a clean outline of a drawn loop: few points, no loops in the line, always the same way round. */
static std::vector<P2> gdClean(const std::vector<P2> &raw) {
    std::vector<P2> p;
    if (raw.size() < 3) return p;
    std::vector<char> keep(raw.size(), 0);
    keep.front() = keep.back() = 1;
    gdThin(raw, 0, raw.size() - 1, .015f, keep);
    for (size_t i = 0; i < raw.size(); i++) if (keep[i] && (p.empty() || gdDist(p.back(), raw[i]) > .02f)) p.push_back(raw[i]);
    if (p.size() > 3 && gdDist(p.front(), p.back()) < .04f) p.pop_back();
    for (int round = 0; round < 60; round++) {
        bool found = false;
        const size_t n = p.size();
        for (size_t i = 0; i < n && !found; i++) for (size_t j = i + 2; j < n && !found; j++) {
            if (i == 0 && j == n - 1) continue;
            P2 x;
            if (!gdCross(p[i], p[i + 1], p[j], p[(j + 1) % n], x)) continue;
            std::vector<P2> a, b{x};
            for (size_t k = 0; k <= i; k++) a.push_back(p[k]);
            a.push_back(x);
            for (size_t k = j + 1; k < n; k++) a.push_back(p[k]);
            for (size_t k = i + 1; k <= j; k++) b.push_back(p[k]);
            p = fabsf(gdArea(a)) >= fabsf(gdArea(b)) ? a : b;
            found = true;
        }
        if (!found) break;
    }
    if (p.size() < 3) { p.clear(); return p; }
    if (gdArea(p) < 0) std::reverse(p.begin(), p.end());
    return p;
}
/** A line across the edge of a finished boundary adds or takes away a piece, as on the headset. */
static std::vector<P2> gdSplice(const std::vector<P2> &p, const std::vector<P2> &line, P2 me) {
    const size_t n = p.size();
    int ea = -1, eb = -1; size_t la = 0, lb = 0; P2 xa{}, xb{};
    for (size_t k = 0; k + 1 < line.size(); k++) for (size_t i = 0; i < n; i++) {
        P2 x;
        if (!gdCross(line[k], line[k + 1], p[i], p[(i + 1) % n], x)) continue;
        if (ea < 0) { ea = (int) i; la = k; xa = x; } else if (gdDist(x, xa) > .05f) { eb = (int) i; lb = k; xb = x; }
    }
    if (ea < 0 || eb < 0) return p;
    std::vector<P2> mid(line.begin() + la + 1, line.begin() + lb + 1);
    if (ea == eb && gdDist(p[ea], xb) < gdDist(p[ea], xa)) { std::swap(xa, xb); std::reverse(mid.begin(), mid.end()); }      // in and out on the same side: go along with the outline
    std::vector<P2> a{xa}, b{xb};
    a.insert(a.end(), mid.begin(), mid.end()); a.push_back(xb);
    for (size_t i = (eb + 1) % n, c = 0; c < n; i = (i + 1) % n, c++) { a.push_back(p[i]); if ((int) i == ea) break; }
    b.insert(b.end(), mid.rbegin(), mid.rend()); b.push_back(xa);
    if (ea != eb) for (size_t i = (ea + 1) % n, c = 0; c < n; i = (i + 1) % n, c++) { b.push_back(p[i]); if ((int) i == eb) break; }
    const std::vector<P2> ca = gdClean(a), cb = gdClean(b);
    const bool ia = ca.size() > 2 && gdInside(ca, me), ib = cb.size() > 2 && gdInside(cb, me);
    if (!ia && !ib) return p;
    if (ia != ib) return ia ? ca : cb;
    const bool grow = gdInside(p, line.front()), big = gdArea(ca) >= gdArea(cb);
    return grow == big ? ca : cb;
}
/** The widest clear circle that fits in the boundary, as a diameter: what counts as "1 m x 1 m". */
static float gdSize(const std::vector<P2> &p) {
    if (p.size() < 3) return 0.f;
    float x0 = 1e9f, x1 = -1e9f, z0 = 1e9f, z1 = -1e9f, best = 0;
    for (const P2 &q: p) { x0 = std::min(x0, q.x); x1 = std::max(x1, q.x); z0 = std::min(z0, q.z); z1 = std::max(z1, q.z); }
    for (int i = 1; i < 24; i++) for (int j = 1; j < 24; j++) {
        const P2 q{x0 + (x1 - x0) * i / 24, z0 + (z1 - z0) * j / 24};
        if (gdInside(p, q)) best = std::max(best, gdEdge(p, q));
    }
    return best * 2;
}
static std::vector<P2> gdCircle(P2 c, float r) {
    std::vector<P2> p;
    for (int i = 0; i < 48; i++) p.push_back({c.x + r * cosf(i * 6.2831853f / 48), c.z + r * sinf(i * 6.2831853f / 48)});
    return p;
}

// ---- SteamVR's brush: the floor is a picture of 5 cm squares, its outline is the boundary

static const int GM = 240; static const float GC = .05f, BRUSH = .30f;
static void gdMaskFrom(Guard &g, const std::vector<P2> &p, P2 me) {
    g.maskAt = {me.x - GM * GC / 2, me.z - GM * GC / 2};
    g.mask.assign(GM * GM, 0);
    if (p.size() > 2) for (int j = 1; j < GM - 1; j++) for (int i = 1; i < GM - 1; i++) if (gdInside(p, {g.maskAt.x + i * GC, g.maskAt.z + j * GC})) g.mask[j * GM + i] = 1;
}
static bool gdPaint(Guard &g, P2 a, P2 b) {
    const std::vector<P2> seg{a, b};
    bool any = false;
    const float ox = g.maskAt.x, oz = g.maskAt.z;
    const int i0 = std::max(1, (int) ((std::min(a.x, b.x) - BRUSH - ox) / GC)), i1 = std::min(GM - 2, (int) ((std::max(a.x, b.x) + BRUSH - ox) / GC) + 1);
    const int j0 = std::max(1, (int) ((std::min(a.z, b.z) - BRUSH - oz) / GC)), j1 = std::min(GM - 2, (int) ((std::max(a.z, b.z) + BRUSH - oz) / GC) + 1);
    for (int j = j0; j <= j1; j++) for (int i = i0; i <= i1; i++) {
        unsigned char &m = g.mask[j * GM + i];
        if (!m && gdEdge(seg, {ox + i * GC, oz + j * GC}) < BRUSH) { m = 1; any = true; }
    }
    return any;
}
/** The outline of the painted floor: walks around the squares (marching squares on a softened picture), the biggest loop counts. */
static std::vector<P2> gdOutline(const Guard &g) {
    std::vector<float> f(GM * GM, 0.f);
    for (int j = 1; j < GM - 1; j++) for (int i = 1; i < GM - 1; i++) {
        int n = 0;
        for (int y = -1; y < 2; y++) for (int x = -1; x < 2; x++) n += g.mask[(j + y) * GM + i + x];
        f[j * GM + i] = n / 9.f - .5f;
    }
    // every cut edge has a number: 2 * square for the one going right, + 1 for the one going down
    std::unordered_map<int, int> next;
    auto at = [&](int i, int j) { return f[j * GM + i] > 0.f; };
    for (int j = 0; j < GM - 1; j++) for (int i = 0; i < GM - 1; i++) {
        const bool a = at(i, j), b = at(i + 1, j), c = at(i + 1, j + 1), d = at(i, j + 1);
        const int T = 2 * (j * GM + i), L = T + 1, B = 2 * ((j + 1) * GM + i), R = 2 * (j * GM + i + 1) + 1, k = a | b << 1 | c << 2 | d << 3;
        auto go = [&](int from, int to) { next[from] = to; };           // the painted side stays on the same hand
        switch (k) {
            case 1: go(T, L); break; case 2: go(R, T); break; case 3: go(R, L); break; case 4: go(B, R); break;
            case 5: go(T, L); go(B, R); break; case 6: go(B, T); break; case 7: go(B, L); break; case 8: go(L, B); break;
            case 9: go(T, B); break; case 10: go(R, T); go(L, B); break; case 11: go(R, B); break; case 12: go(L, R); break;
            case 13: go(T, R); break; case 14: go(L, T); break; default: break;
        }
    }
    auto pos = [&](int e) {
        const int q = e / 2, i = q % GM, j = q / GM;
        const float v0 = f[q], v1 = e & 1 ? f[q + GM] : f[q + 1], t = v0 / (v0 - v1);
        return P2{g.maskAt.x + (i + (e & 1 ? 0 : t)) * GC, g.maskAt.z + (j + (e & 1 ? t : 0)) * GC};
    };
    std::vector<P2> best;
    float big = 0;
    while (!next.empty()) {
        std::vector<P2> p;
        int e = next.begin()->first;
        for (auto it = next.find(e); it != next.end(); it = next.find(e)) { p.push_back(pos(e)); e = it->second; next.erase(it); }
        const float a = fabsf(gdArea(p));
        if (a > big) { big = a; best.swap(p); }
    }
    if (best.size() < 8) return {};
    std::vector<P2> c = gdClean(best);
    return c;
}

// ---- every frame

static V3 gdToRoom(const Guard &g, V3 p) { return qrot(qaxis(v3(0, 1, 0), -g.yaw), sub(p, g.at)); }

/** head and hands are in the app's space; ray: where the active hand points; onPanel: it points at a window. True: the trigger draws, so it clicks nothing. */
static bool tickGuard(float dt, V3 head, bool headOk, const Hand *hands, int active, bool onPanel, bool anyHands) {
    Guard &g = gGuard;
    std::lock_guard<std::mutex> lk(g.mx);
    g.t += dt;
    g.headOk = headOk;
    if (g.mode == GD_OFF) { g.fade = 0; g.out = false; g.drawing = false; return false; }
    g.dev[0] = gdToRoom(g, head); g.devOk[0] = headOk;
    for (int i = 0; i < 2; i++) {
        const Hand &h = hands[i];
        g.devOk[i + 1] = anyHands && (h.gripValid || h.aimValid);
        g.dev[i + 1] = gdToRoom(g, h.gripValid ? h.gripPos : h.aimPos);
    }
    const Hand &h = hands[active];
    if (g.mode == GD_FLOOR || g.mode == GD_BRUSH) {
        float stick = 0;
        for (int i = 0; i < 2; i++) if (fabsf(hands[i].thumbY) > fabsf(stick)) stick = hands[i].thumbY;
        if (fabsf(stick) > .15f && !onPanel && !g.down) { g.floorY = std::max(-1.f, std::min(1.5f, g.floorY + stick * .3f * dt)); g.seek = false; g.rev++; }
        for (int i = 1; i < 3; i++) if (g.devOk[i] && hands[i - 1].gripValid) {         // a controller pushes the grid down until it lies on the floor
            const float y = g.dev[i].y - .035f;
            if (y < g.floorY && y > -1.5f) { g.floorY = y; g.rev++; }
        }
    }
    // where the hand points on the floor
    g.aimOk = false;
    if (h.aimValid && (g.mode == GD_DRAW || g.mode == GD_SHOW || g.mode == GD_BRUSH)) {
        const V3 o = gdToRoom(g, h.aimPos), d = qrot(qmul(qaxis(v3(0, 1, 0), -g.yaw), h.aimRot), v3(0, 0, -1));
        if (d.y < -.05f && o.y > g.floorY) {
            const float k = (o.y - g.floorY) / -d.y;
            if (k < 7.f) {
                const P2 q{o.x + d.x * k, o.z + d.z * k};
                const float s = g.down ? 1.f - expf(-dt * 22.f) : 1.f;
                g.aim = {g.aim.x + (q.x - g.aim.x) * s, g.aim.z + (q.z - g.aim.z) * s};
                g.aimOk = true;
            }
        }
    }
    bool took = false;
    const bool may = g.mode == GD_DRAW || (g.mode == GD_SHOW && !g.circle && g.poly.size() > 2);
    const bool pull = h.trigger > .6f;
    if (g.mode == GD_BRUSH) {
        if (g.mask.empty()) gdMaskFrom(g, g.poly, {g.dev[0].x, g.dev[0].z});
        if (!pull) g.down = false;
        else if (g.aimOk && (g.down || !onPanel)) {
            if (!g.down) { g.down = true; g.brushWas = g.aim; }
            if (gdPaint(g, g.brushWas, g.aim)) {
                std::vector<P2> p = gdOutline(g);
                if (p.size() > 2) { g.poly.swap(p); g.circle = false; g.rev++; }
            }
            g.brushWas = g.aim;
        }
        took = g.down;
    } else if (!g.mask.empty()) std::vector<unsigned char>().swap(g.mask);
    if (may && pull && !g.down && g.aimOk && !onPanel) {
        g.down = true;
        if (!g.poly.empty()) g.path.clear();
        g.path.push_back(g.aim); g.rev++;
    }
    if (g.down && g.mode != GD_BRUSH) {
        took = true;
        const bool loop = g.poly.empty();
        if (pull && g.aimOk && (g.path.empty() || gdDist(g.path.back(), g.aim) > .035f) && g.path.size() < 900) { g.path.push_back(g.aim); g.rev++; }
        float l = 0;
        for (size_t i = 1; i < g.path.size(); i++) l += gdDist(g.path[i - 1], g.path[i]);
        const float gap = g.path.empty() ? 9.f : gdDist(g.path.front(), g.path.back());
        const bool closes = loop && l > 1.5f && gap < (pull ? .10f : .40f);
        if (!pull || !may || closes) {
            g.down = false;
            if (closes) { g.poly = gdClean(g.path); g.circle = false; g.path.clear(); }
            else if (!loop) { g.poly = gdSplice(g.poly, g.path, {g.dev[0].x, g.dev[0].z}); g.path.clear(); }
            else if (l < .10f) g.path.clear();
            g.rev++;
        }
    }
    g.drawing = g.down;
    // how close to the edge
    float want = 0;
    if (g.poly.size() > 2) {
        for (int i = 0; i < 3; i++) {
            if (!g.devOk[i]) { g.prevIn[i] = 9.f; continue; }
            const P2 q{g.dev[i].x, g.dev[i].z};
            const float e = gdEdge(g.poly, q), in = gdInside(g.poly, q) ? e : -e;
            const float speed = g.prevIn[i] < 8.f && dt > .001f ? std::max(0.f, std::min(2.5f, (g.prevIn[i] - in) / dt)) : 0.f;
            g.prevIn[i] = in;
            const float base = g.range > 0 ? g.range : (i == 0 ? (g.circle ? .38f : .55f) : (g.circle ? .20f : .32f)) * g.sens;
            want = std::max(want, std::max(0.f, std::min(1.f, (base + speed * .22f - in) / (g.range > 0 ? g.range * .8f : .20f))));
            if (i == 0) g.headIn = in;
        }
        g.handIn = std::min(g.devOk[1] ? g.prevIn[1] : 9.f, g.devOk[2] ? g.prevIn[2] : 9.f);
        if (headOk) g.out = g.mode == GD_WATCH && g.headIn < (g.out ? .06f : -.04f);
    } else { g.out = false; g.headIn = g.handIn = 9.f; }
    if (g.follow && headOk) { g.follow = false; if (g.circle) { const float r = g.poly.empty() ? 1.f : gdDist(g.poly[0], g.poly[24 % g.poly.size()]) * .5f; g.poly = gdCircle({g.dev[0].x, g.dev[0].z}, r); g.rev++; } }
    if (g.mode == GD_SHOW || (g.force && g.mode == GD_WATCH)) want = g.style == GS_RIFT ? std::max(.3f, want) : 1.f;     // the Rift's strength is also its colour
    else if (g.mode == GD_BRUSH) want = .55f;
    else if (g.mode != GD_WATCH) want = 0.f;
    g.fade += (want - g.fade) * (1.f - expf(-dt * (want > g.fade ? 14.f : 4.f)));
    // The first Quests' wall grows out of the floor, 4 cm a frame, and sinks again when you are three quarters of a metre outside (GuardianRenderLayer::DrawGuardianMesh)
    if (g.mode != GD_WATCH) g.rise = 2.6f;
    else if (g.headIn < -.75f) g.rise = 2.6f * (1.f - std::min(1.f, (-.75f - g.headIn) / .09f));
    else g.rise = g.fade < .01f ? 0.f : std::min(2.6f, g.rise + dt * 2.88f);
    const float show = g.mode == GD_WATCH && (g.floorLine == 2 || (g.floorLine == 1 && headOk && qrot(gHeadNow.q, v3(0, 0, -1)).y < -.70f)) ? .7f : 0.f;       // .7: looking down more than 45 degrees
    g.line += (show - g.line) * (1.f - expf(-dt * 6.f));
    return took;
}

// ---- drawing

static const char *GUARD_VS = R"(#version 300 es
layout(location=0) in vec3 aP; layout(location=1) in vec3 aT;
uniform mat4 uVP, uM; out vec3 vP; out vec3 vT;
void main(){ vP=aP; vT=aT; gl_Position=uVP*uM*vec4(aP,1.); })";
static const char *GUARD_FS = R"(#version 300 es
precision highp float;
in vec3 vP; in vec3 vT; out vec4 o;
uniform vec4 uA;      // time, strength, cell, thickness
uniform vec4 uB;      // arm of a cross, height of the wall, style, sRGB target
uniform vec4 uC[4];   // finished line x2, line being drawn x2
uniform vec4 uD[3];   // head and hands, w = there
uniform vec4 uE;      // open line, floor height, reach of the floor grid (0 = everywhere)
float gap(vec2 uv){ vec2 d=abs(fract(uv+.5)-.5); return uB.z>.5&&uB.z<1.5?step(.06,max(d.x,d.y)):1.; }        // the Rift's crosses are open in the middle
float wave(float s){ return .5+.3*sin(s*1.9+uA.x*.8)+.2*sin(s*3.7-uA.x*1.25); }
float net(vec2 uv,float arm){ vec2 d=abs(fract(uv+.5)-.5); float a=max(1e-4,.7*length(fwidth(uv)));
  return (1.-smoothstep(uA.w-a,uA.w+a,min(d.x,d.y)))*(1.-smoothstep(arm-a,arm+a,max(d.x,d.y))); }
void main(){
  vec3 cA=mix(uC[0].rgb,uC[1].rgb,uB.z>.5&&uB.z<1.5?0.:wave(vT.x*1.3)), cB=mix(uC[2].rgb,uC[3].rgb,wave(vT.x*1.3)), c=mix(cA,cB,uE.x); float a=0.;
  if(vT.z<.5){                                    // the line on the floor and its glow
    float d=abs(vT.y); a=1.-smoothstep(.24,.28,d); float g=exp(-max(0.,d-.25)*6.)*(1.-d)*.45; a=max(a,g); c=mix(c,vec3(1.),(1.-smoothstep(.0,.2,d))*.22);
    a*=max(uA.y,uE.w);
  } else if(vT.z<1.5){                            // the wall
    float l=9.; for(int i=0;i<3;i++) if(uD[i].w>.5) l=min(l,distance(vP,uD[i].xyz));
    float h=vP.y-uE.y; vec2 uv=vec2(vT.x,h)/uA.z; int st=int(uB.z+.5);
    if(st==1){                                    // Rift: four stages, crosses that fill out, then red, then holes for the hands
      float lv=clamp(uA.y,0.,1.)*4.; vec2 d=abs(fract(uv+.5)-.5); float m=max(d.x,d.y), aa=1e-4+.7*length(fwidth(uv));
      a=(1.-smoothstep(uA.w-aa,uA.w+aa,min(d.x,d.y)))*step(.04,m)*(1.-smoothstep(clamp(uA.y*.5,.1,.5)-aa,clamp(uA.y*.5,.1,.5)+aa,m));
      vec3 cold=uC[0].rgb, mid=uC[1].rgb, hot=vec3(.98,.035,.035); c=cold;
      if(lv<1.) a*=step(l,mix(.6,4.,lv)); else if(lv>=2.){ float s=mix(.3,4.,clamp(lv-2.,0.,1.)); c=l<s?hot:l<s+.1?mix(hot,mid,(l-s)/.1):mix(mid,cold,clamp((l-s-.1)/.1,0.,1.)); }
      float ring=step(.135,l)*step(l,.1425); a=l<.15?ring:a; c=mix(c,hot,ring);
      a*=step(h,uB.y);
      if(uB.w>.5) c=pow(c,vec3(2.2));
      if(a<.004) discard;
      o=vec4(c*a,a)*smoothstep(0.,.06,uA.y); return;
    }
    if(st>4){                                     // the wall programs of Quest v1 and v17: crosses that grow until they join, a hole of 20 cm with a ring, red from 45 cm on
      vec2 d=abs(fract(uv+.5)-.5), w=.7*fwidth(uv)+1e-4; vec2 ln=1.-smoothstep(vec2(uA.w)-w,vec2(uA.w)+w,d);
      float s=clamp(uA.y,0.,1.), g=min(1.,s*2.), r=length(d); a=max(ln.x,ln.y)*(1.-smoothstep(s/1.5-w.x,s/1.5+w.x,r))*g;
      c=mix(vec3(.23,.898,.827),vec3(1.,0.,0.),1.-smoothstep(.40,.45,l));
      if(l<.22){ a=l>.2?(st==6?g:s):0.; c=vec3(1.,0.,0.); }
      float H=uE.w, F=st==6?mix(10.,.2,H/2.6):.2; a*=h>H?0.:min(1.,(H-h)/F);
      if(uB.w>.5) c=pow(c,vec3(2.2));
      if(a<.004) discard;
      o=vec4(c*a,a); return;
    }
    if(st==0){
      float near=1.-smoothstep(.30,1.05,l), arm=mix(uB.x,.52,near); a=net(uv,arm); c=mix(uC[0].rgb,uC[1].rgb,wave(vT.x+h*.8));
      c=mix(vec3(1.,.02,.02),c,smoothstep(.40,.45,l));
      float ring=smoothstep(.2,.2015,l)*(1.-smoothstep(.2185,.22,l)); a*=smoothstep(.2,.201,l); a=max(a,ring); c=mix(c,vec3(1.,0.,0.),ring);
      a*=1.-smoothstep(uB.y-.7,uB.y,h);
    } else {
      c=uC[0].rgb; vec2 d=abs(fract(uv+.5)-.5), w=.7*fwidth(uv)+1e-4;
      vec2 ln=1.-smoothstep(vec2(uA.w)-w,vec2(uA.w)+w,d);
      if(st==2) a=max(ln.x,ln.y); else { float q=max(d.x,d.y); a=1.-smoothstep(.07-w.x,.07+w.x,q); }
      float edge=max(1.-smoothstep(.012,.02,abs(h-uB.y)),1.-smoothstep(.012,.02,abs(h))); a=max(a,edge); a*=uB.x*step(h,uB.y+.02);
    }
    a*=uA.y;
  } else if(vT.z<2.5){                            // crosses on the floor
    a=net(vP.xz/uA.z,uB.z>1.5&&uB.z<4.5?.52:uB.x)*gap(vP.xz/uA.z)*.85; c=mix(mix(uC[0].rgb,uC[1].rgb,wave(vP.x+vP.z)),mix(uC[2].rgb,uC[3].rgb,wave(vP.x+vP.z)),uE.x);
    if(uE.z>0.){ float r=distance(vP.xz,uD[0].xz); a*=1.-smoothstep(uE.z*.55,uE.z,r); }
    for(int i=1;i<3;i++) if(uD[i].w>.5&&uE.z>0.){ float r=distance(vP.xz,uD[i].xz), k=1.-smoothstep(.15,.6,uD[i].y-uE.y); float q=(1.-smoothstep(.010,.014,abs(r-.13)))*k; a=max(a,q); c=mix(c,vec3(1.),q); }
    a*=max(uA.y,uE.w);
  } else {                                        // where the hand points
    float r=length(vT.xy), dot_=1.-smoothstep(.20,.24,r), ring=(1.-smoothstep(.03,.07,abs(r-.62-.06*sin(uA.x*5.))))*.8; a=max(dot_,ring); c=mix(vec3(1.),cB,ring*.5*(1.-dot_));
  }
  if(a<.004) discard;
  if(uB.w>.5) c=pow(c,vec3(2.2));
  o=vec4(c*a,a);
})";

static void gdQuad(std::vector<GV> &v, GV a, GV b, GV c, GV d) { v.push_back(a); v.push_back(b); v.push_back(c); v.push_back(a); v.push_back(c); v.push_back(d); }

/** The outline as a ribbon with mitred corners, 20 cm wide with the glow (the line itself is 5 cm). */
static void gdRibbon(std::vector<GV> &v, const std::vector<P2> &p, bool closed, float y) {
    const size_t n = p.size();
    if (n < 2) return;
    const float W = .10f;
    std::vector<P2> side(n);
    for (size_t i = 0; i < n; i++) {
        const P2 a = closed ? p[(i + n - 1) % n] : p[i ? i - 1 : 0], b = p[i], c = closed ? p[(i + 1) % n] : p[i + 1 < n ? i + 1 : i];
        auto dir = [](P2 f, P2 t) { float l = std::max(1e-5f, gdDist(f, t)); return P2{(t.x - f.x) / l, (t.z - f.z) / l}; };
        P2 d0 = gdDist(a, b) > 1e-4f ? dir(a, b) : dir(b, c), d1 = gdDist(b, c) > 1e-4f ? dir(b, c) : d0;
        P2 m{-(d0.z + d1.z), d0.x + d1.x};
        float l = hypotf(m.x, m.z);
        if (l < .3f) { m = {-d1.z, d1.x}; l = 1; }
        const float k = std::min(1.6f, 1.f / std::max(.3f, (-m.x * d1.z + m.z * d1.x) / l)) / l;
        side[i] = {m.x * k * W, m.z * k * W};
    }
    float s = 0;
    for (size_t i = 0; i + (closed ? 0 : 1) < n; i++) {
        const size_t j = (i + 1) % n;
        const float e = s + gdDist(p[i], p[j]);
        gdQuad(v, {p[i].x - side[i].x, y, p[i].z - side[i].z, s, -1, 0}, {p[i].x + side[i].x, y, p[i].z + side[i].z, s, 1, 0},
               {p[j].x + side[j].x, y, p[j].z + side[j].z, e, 1, 0}, {p[j].x - side[j].x, y, p[j].z - side[j].z, e, -1, 0});
        s = e;
    }
}
/** Fills the outline with triangles (cutting ears). */
static void gdFill(std::vector<GV> &v, std::vector<P2> p, float y) {
    int guard = 4000;
    while (p.size() > 2 && guard-- > 0) {
        bool cut = false;
        for (size_t i = 0, n = p.size(); i < n; i++) {
            const P2 a = p[(i + n - 1) % n], b = p[i], c = p[(i + 1) % n];
            if (n > 3 && (b.x - a.x) * (c.z - a.z) - (c.x - a.x) * (b.z - a.z) <= 0) continue;
            const std::vector<P2> t{a, b, c};
            bool clear = true;
            for (size_t k = 0; k < n && clear; k++) if (k != i && k != (i + n - 1) % n && k != (i + 1) % n && gdInside(t, p[k])) clear = false;
            if (!clear) continue;
            for (const P2 &q: t) v.push_back({q.x, y, q.z, 0, 0, 2});
            p.erase(p.begin() + i);
            cut = true;
            break;
        }
        if (!cut) break;
    }
}

static void guardInit() {
    Guard &g = gGuard;
    if (!g.prog) {
        g.prog = program(GUARD_VS, GUARD_FS);
        glGenVertexArrays(1, &g.vao); glGenBuffers(1, &g.vbo);
        glBindVertexArray(g.vao); glBindBuffer(GL_ARRAY_BUFFER, g.vbo);
        glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GV), (void *) 0);
        glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(GV), (void *) 12);
        glBindVertexArray(0);
        g.built = 0;
    }
}

/** vp: eye matrix without the height offset in it (lift says how much the view is raised). over: on top of the windows (while watching). */
static void drawGuard(const M4 &vp, float lift, bool over) {
    Guard &g = gGuard;
    std::lock_guard<std::mutex> lk(g.mx);
    if (g.mode == GD_OFF || over != (g.mode == GD_WATCH) || (over && g.fade < .004f && g.line < .004f)) return;
    guardInit();
    const bool openLine = g.poly.empty(), floorSet = g.mode == GD_FLOOR;
    const float y = g.floorY + .006f;
    static P2 aimWas{0, 0}, headWas{0, 0};
    const P2 me{g.dev[0].x, g.dev[0].z};
    if (g.built != g.rev || (!over && (gdDist(aimWas, g.aim) > .001f || gdDist(headWas, me) > .05f))) {
        g.built = g.rev; aimWas = g.aim; headWas = me;
        std::vector<GV> v;
        if (!floorSet) { gdRibbon(v, g.poly, true, y); gdRibbon(v, g.path, false, y + .002f); }
        g.nLine = (int) v.size();
        if (!floorSet && g.style != GS_FLOOR_ONLY) {
            float s = 0;
            for (size_t i = 0, n = g.poly.size(); i < n; i++) {
                const P2 a = g.poly[i], b = g.poly[(i + 1) % n];
                const float e = s + gdDist(a, b), t = g.floorY + g.top + .02f;
                gdQuad(v, {a.x, g.floorY, a.z, s, 0, 1}, {b.x, g.floorY, b.z, e, 0, 1}, {b.x, t, b.z, e, 1, 1}, {a.x, t, a.z, s, 1, 1});
                s = e;
            }
        }
        g.nWall = (int) v.size() - g.nLine;
        if (floorSet) gdQuad(v, {me.x - 3, y, me.z - 3, 0, 0, 2}, {me.x + 3, y, me.z - 3, 0, 0, 2}, {me.x + 3, y, me.z + 3, 0, 0, 2}, {me.x - 3, y, me.z + 3, 0, 0, 2});
        else if (!over) gdFill(v, g.poly, y - .002f);
        if (g.aimOk && !over && !floorSet) {
            const float r = .10f; const P2 q = g.aim;
            gdQuad(v, {q.x - r, y + .004f, q.z - r, -1, -1, 3}, {q.x + r, y + .004f, q.z - r, 1, -1, 3}, {q.x + r, y + .004f, q.z + r, 1, 1, 3}, {q.x - r, y + .004f, q.z + r, -1, 1, 3});
        }
        g.nFill = (int) v.size() - g.nLine - g.nWall;
        glBindBuffer(GL_ARRAY_BUFFER, g.vbo);
        if ((int) v.size() > g.cap) { g.cap = (int) v.size() + 512; glBufferData(GL_ARRAY_BUFFER, g.cap * sizeof(GV), nullptr, GL_DYNAMIC_DRAW); }
        if (!v.empty()) glBufferSubData(GL_ARRAY_BUFFER, 0, v.size() * sizeof(GV), v.data());
        glBindBuffer(GL_ARRAY_BUFFER, 0);
    }
    const int total = g.nLine + g.nWall + g.nFill;
    if (!total) return;
    glUseProgram(g.prog);
    static GLuint had = 0;
    static GLint uVP, uM, uA, uB, uC, uD, uE;
    if (had != g.prog) {
        had = g.prog;
        auto u = [&](const char *n) { return glGetUniformLocation(g.prog, n); };
        uVP = u("uVP"); uM = u("uM"); uA = u("uA"); uB = u("uB"); uC = u("uC"); uD = u("uD"); uE = u("uE");
    }
    const M4 m = trs(add(g.at, v3(0, lift, 0)), qaxis(v3(0, 1, 0), g.yaw), v3(1, 1, 1));
    glUniformMatrix4fv(uVP, 1, GL_FALSE, vp.m);
    glUniformMatrix4fv(uM, 1, GL_FALSE, m.m);
    glUniform4f(uA, (float) fmod(g.t, 600.0), g.fade, g.cell, g.thick);
    glUniform4f(uB, g.arm, g.top, (float) g.style, G.srgb ? 1.f : 0.f);
    float c[16], d[12];
    for (int i = 0; i < 4; i++) { for (int k = 0; k < 3; k++) c[i * 4 + k] = g.col[i][k]; c[i * 4 + 3] = 1.f; }
    for (int i = 0; i < 3; i++) { d[i * 4] = g.dev[i].x; d[i * 4 + 1] = g.dev[i].y; d[i * 4 + 2] = g.dev[i].z; d[i * 4 + 3] = g.devOk[i] ? 1.f : 0.f; }
    glUniform4fv(uC, 4, c);
    glUniform4fv(uD, 3, d);
    glUniform4f(uE, openLine ? 1.f : 0.f, g.floorY, floorSet ? 2.6f : 0.f, over ? g.line : 1.f);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glBindVertexArray(g.vao);
    if (g.nWall) {
        const bool old = g.style >= GS_V1;
        if (old) glUniform4f(uE, openLine ? 1.f : 0.f, g.floorY, 0.f, g.rise);
        glDrawArrays(GL_TRIANGLES, g.nLine, g.nWall);
        if (old) glUniform4f(uE, openLine ? 1.f : 0.f, g.floorY, floorSet ? 2.6f : 0.f, over ? g.line : 1.f);
    }
    if (g.nFill) glDrawArrays(GL_TRIANGLES, g.nLine + g.nWall, g.nFill);
    if (g.nLine) glDrawArrays(GL_TRIANGLES, 0, g.nLine);
    glBindVertexArray(0);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
}

/** Where the boundary's room is now: the headset's own floor map, which stays put when the view is recentered. */
static void guardRoom(XrTime t) {
    static XrSession had = XR_NULL_HANDLE;
    static XrSpace room = XR_NULL_HANDLE;
    if (had != G.session) {
        had = G.session; room = XR_NULL_HANDLE;
        XrReferenceSpaceCreateInfo rs{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
        rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_STAGE;
        rs.poseInReferenceSpace.orientation.w = 1;
        if (had == XR_NULL_HANDLE || XR_FAILED(xrCreateReferenceSpace(G.session, &rs, &room))) room = XR_NULL_HANDLE;
    }
    if (room == XR_NULL_HANDLE) return;
    V3 p; Q4 q;
    if (!locate(room, t, p, q)) return;
    const V3 f = qrot(q, v3(0, 0, -1));
    std::lock_guard<std::mutex> lk(gGuard.mx);
    gGuard.at = p; gGuard.yaw = atan2f(-f.x, -f.z);
}

static void guardFollow() { std::lock_guard<std::mutex> lk(gGuard.mx); gGuard.follow = true; }

/** You have walked out of the boundary: the room has to be visible, whatever the menu shows. */
static bool guardOut() { return gGuard.out; }

// ---- the shell's side (Guard.java)

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeGuardMode(JNIEnv *, jclass, jint mode) {
    std::lock_guard<std::mutex> lk(gGuard.mx);
    if (gGuard.mode != mode) { gGuard.mode = mode; gGuard.down = false; gGuard.out = false; gGuard.rev++; }
}
/** 1 the circle around you (a = radius), 2 start the line again, 3 lift the grid to the hands, then it follows them down (a = height), 4 floor height = a, 5 sensitivity = a, 6 fade distance = a, 7 walls always there, 8 floor line: 0 off, 1 when you look down, 2 always */
extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeGuardDo(JNIEnv *, jclass, jint what, jfloat a) {
    Guard &g = gGuard;
    std::lock_guard<std::mutex> lk(g.mx);
    if (what == 1) { g.mask.clear(); g.poly = gdCircle({g.dev[0].x, g.dev[0].z}, a); g.circle = true; g.path.clear(); for (float &p: g.prevIn) p = 9.f; }
    else if (what == 2) { g.mask.clear(); g.poly.clear(); g.path.clear(); g.circle = false; g.down = false; }
    else if (what == 3 || what == 4) g.floorY = a;
    else if (what == 5) g.sens = a;
    else if (what == 6) g.range = a;
    else if (what == 7) g.force = a > .5f;
    else if (what == 8) g.floorLine = (int) a;
    g.rev++;
}
/** Which rows of a menu picture changed (Shell.publish); they are copied over the old ones. */
extern "C" JNIEXPORT jlong JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeDiff(JNIEnv *env, jclass, jintArray now, jintArray was, jint w, jint rows) {
    if (!now || !was || w <= 0 || rows <= 0 || env->GetArrayLength(now) / w < rows || env->GetArrayLength(was) / w < rows) return -1;
    auto *a = (const jint *) env->GetPrimitiveArrayCritical(now, nullptr);
    auto *b = a ? (jint *) env->GetPrimitiveArrayCritical(was, nullptr) : nullptr;
    jlong r = -1;
    if (a && b) {
        const size_t n = (size_t) w * 4;
        jint y0 = 0, y1 = rows - 1;
        while (y0 < rows && !memcmp(a + (size_t) y0 * w, b + (size_t) y0 * w, n)) y0++;
        if (y0 < rows) {
            while (y1 > y0 && !memcmp(a + (size_t) y1 * w, b + (size_t) y1 * w, n)) y1--;
            memcpy(b + (size_t) y0 * w, a + (size_t) y0 * w, n * (size_t) (y1 - y0 + 1));
            r = ((jlong) y0 << 32) | (jlong) y1;
        }
    }
    if (b) env->ReleasePrimitiveArrayCritical(was, b, 0);
    if (a) env->ReleasePrimitiveArrayCritical(now, (void *) a, JNI_ABORT);
    return r;
}
/** A window's picture for the game: only the rows that changed since the last time (was, brought up to date here), packed as runs: [0x80000000 | count, pixel]
 * or [count, pixels...]. It goes into out from byte 9. Gives first row << 48 | last row << 32 | 0x80000000 when it isn't packed | number of ints; -1: nothing new. */
extern "C" JNIEXPORT jlong JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativePack(JNIEnv *env, jclass, jintArray now, jintArray was, jint w, jint y0, jint y1, jboolean full, jbyteArray out) {
    if (!now || !was || !out || w <= 0 || y0 < 0 || y1 < y0) return -1;
    y1 = std::min(y1, std::min(env->GetArrayLength(now), env->GetArrayLength(was)) / w - 1);
    if (y1 < y0 || env->GetArrayLength(out) < 9 + (jlong) w * (y1 - y0 + 1) * 4) return -1;
    auto *a = (const uint32_t *) env->GetPrimitiveArrayCritical(now, nullptr);
    auto *b = a ? (uint32_t *) env->GetPrimitiveArrayCritical(was, nullptr) : nullptr;
    auto *o = b ? (uint8_t *) env->GetPrimitiveArrayCritical(out, nullptr) : nullptr;
    jlong r = -1;
    if (a && b && o) {
        const size_t n = (size_t) w * 4;
        if (!full) {
            while (y0 <= y1 && !memcmp(a + (size_t) y0 * w, b + (size_t) y0 * w, n)) y0++;
            while (y1 > y0 && !memcmp(a + (size_t) y1 * w, b + (size_t) y1 * w, n)) y1--;
        }
        if (y0 <= y1) {
            const uint32_t *s = a + (size_t) y0 * w;
            const size_t px = (size_t) w * (y1 - y0 + 1), limit = px * 22 / 25;
            memcpy(b + (size_t) y0 * w, s, px * 4);
            uint8_t *d = o + 9;
            const auto put = [&](size_t at, uint32_t v) { memcpy(d + at * 4, &v, 4); };
            size_t k = 0, i = 0;
            bool packed = true;
            const auto run3 = [&](size_t j) { return j + 2 < px && s[j + 1] == s[j] && s[j + 2] == s[j]; };
            while (i < px) {
                if (run3(i)) {
                    size_t c = 3;
                    while (i + c < px && s[i + c] == s[i]) c++;
                    if (k + 2 > limit) { packed = false; break; }
                    put(k++, 0x80000000u | (uint32_t) c); put(k++, s[i]);
                    i += c;
                } else {
                    size_t c = 1;
                    while (i + c < px && !run3(i + c)) c++;
                    if (k + 1 + c > limit) { packed = false; break; }
                    put(k++, (uint32_t) c); memcpy(d + k * 4, s + i, c * 4);
                    k += c; i += c;
                }
            }
            if (!packed) { memcpy(d, s, px * 4); k = px; }
            r = (jlong) y0 << 48 | (jlong) y1 << 32 | (packed ? 0 : 0x80000000LL) | (jlong) k;
        }
    }
    if (o) env->ReleasePrimitiveArrayCritical(out, o, 0);
    if (b) env->ReleasePrimitiveArrayCritical(was, b, 0);
    if (a) env->ReleasePrimitiveArrayCritical(now, (void *) a, JNI_ABORT);
    return r;
}
/** style, cell, thickness, arm, wall height, then 4 colours */
extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeGuardLook(JNIEnv *env, jclass, jfloatArray f) {
    if (!f || env->GetArrayLength(f) < 17) return;
    float v[17];
    env->GetFloatArrayRegion(f, 0, 17, v);
    std::lock_guard<std::mutex> lk(gGuard.mx);
    gGuard.style = (int) lroundf(v[0]); gGuard.cell = v[1]; gGuard.thick = v[2]; gGuard.arm = v[3]; gGuard.top = v[4];
    memcpy(gGuard.col, v + 5, sizeof gGuard.col);
    gGuard.rev++;
}
extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeGuardSet(JNIEnv *env, jclass, jfloatArray xz, jboolean circle, jfloat floorY) {
    std::vector<P2> p(xz ? env->GetArrayLength(xz) / 2 : 0);
    if (!p.empty()) env->GetFloatArrayRegion(xz, 0, (jsize) p.size() * 2, (jfloat *) p.data());
    std::lock_guard<std::mutex> lk(gGuard.mx);
    gGuard.poly.swap(p); gGuard.path.clear(); gGuard.circle = circle; gGuard.floorY = floorY; gGuard.rev++;
    for (float &q: gGuard.prevIn) q = 9.f;
}
extern "C" JNIEXPORT jfloatArray JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeGuardPoints(JNIEnv *env, jclass) {
    std::lock_guard<std::mutex> lk(gGuard.mx);
    jfloatArray a = env->NewFloatArray((jsize) gGuard.poly.size() * 2);
    if (a && !gGuard.poly.empty()) env->SetFloatArrayRegion(a, 0, (jsize) gGuard.poly.size() * 2, (const jfloat *) gGuard.poly.data());
    return a;
}
/** mode, corners, size, area, floor, 1 = outside, head to edge, hands to edge, 1 = drawing, length of the open line, 1 = head tracked, strength of the wall,
 *  how straight you look at the main window (1 = at it), 1 = a circle */
extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeGuardState(JNIEnv *env, jclass, jfloatArray f) {
    Guard &g = gGuard;
    static int sizeRev = -1; static float size = 0, area = 0, line = 0;
    std::lock_guard<std::mutex> lk(g.mx);
    if (sizeRev != g.rev) {
        sizeRev = g.rev; size = gdSize(g.poly); area = fabsf(gdArea(g.poly)); line = 0;
        for (size_t i = 1; i < g.path.size(); i++) line += gdDist(g.path[i - 1], g.path[i]);
    }
    const V3 to = sub(G.panels[P_MAIN].pos, gHeadNow.p), look = qrot(gHeadNow.q, v3(0, 0, -1));
    const float v[14] = {(float) g.mode, (float) g.poly.size(), size, area, g.floorY, g.out ? 1.f : 0.f, g.headIn, g.handIn, g.drawing ? 1.f : 0.f, line, g.headOk ? 1.f : 0.f, g.fade, dot(norm(v3(to.x, 0, to.z)), norm(v3(look.x, 0, look.z))), g.circle ? 1.f : 0.f};
    if (f && env->GetArrayLength(f) >= 14) env->SetFloatArrayRegion(f, 0, 14, v);
}
