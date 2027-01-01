// The boundary for a game that runs inside Metulas. There the headset takes the game for Metulas; where Meta's own boundary is switched off for Metulas,
// the game would have none. So the outline that was drawn in Metulas (Guard.java) stands in the game too: a piece of wall comes up where the head or a
// hand gets close, and outside of it you see the room instead of the game.

struct W2 { float x, z; };
static struct Walls {
    bool on = false, circle = true, placed = false, out = false, ptTried = false, ptRuns = false;
    float sens = 1.f, floor = 0.f, rgb[3] = {.11f, .45f, 1.f};
    std::vector<W2> poly;
    XrSession had = XR_NULL_HANDLE;
    XrSpace stage = XR_NULL_HANDLE;
    float prevIn[3] = {9.f, 9.f, 9.f}, fade[4] = {}, outFor = 0.f; V3 headWas{};
    XrPosef pose[4]{};
    XrTime last = 0;
    XrCompositionLayerQuad quad[4]; XrCompositionLayerColorScaleBiasKHR tint[4];
    XrPassthroughFB pt = XR_NULL_HANDLE; XrPassthroughLayerFB ptl = XR_NULL_HANDLE;
    XrCompositionLayerPassthroughFB ptLayer;
} gWalls;
// the picture (WALL_W x WALL_H) is 1.6 x 2.4 m, 20 cm a square

/** METULAS_GAME_WALLS from GameHost: circle, sensitivity, floor, colour, then the corners x z, metres in the headset's room. */
static void wallsRead() {
    const char *e = getenv("METULAS_GAME_WALLS");
    if (!e || !*e) return;
    std::vector<float> v;
    for (char *n = nullptr; *e; e = n) { const float f = strtof(e, &n); if (n == e) break; v.push_back(f); }
    Walls &w = gWalls;
    w.on = gGameWalls = true;
    if (v.size() < 6) return;
    w.circle = v[0] > .5f; w.sens = std::max(.5f, std::min(3.f, v[1])); w.floor = v[2];
    for (int i = 0; i < 3; i++) w.rgb[i] = v[3 + i];
    if (!w.circle) for (size_t i = 6; i + 1 < v.size(); i += 2) w.poly.push_back({v[i], v[i + 1]});
    if (w.poly.size() < 3) { w.poly.clear(); w.circle = true; }
    w.placed = !w.circle;
    SLOGI("walls: %s, %d corners", w.circle ? "circle" : "room", (int) w.poly.size());
}

static void wallsCircle(Walls &w, V3 c) {
    w.poly.clear();
    for (int i = 0; i < 48; i++) { const float a = (float) i * (6.2831853f / 48.f); w.poly.push_back({c.x + cosf(a), c.z + sinf(a)}); }
    w.placed = true; w.out = false; w.outFor = 0;
    for (float &p : w.prevIn) p = 9.f;
}

struct WallHit { float d = 1e9f, along = 0; W2 at{}, dir{}; };
/** The closest place of the outline; skip: a direction it must not have (the other wall in a corner). */
static WallHit wallsHit(const std::vector<W2> &p, W2 q, const W2 *skip) {
    WallHit h; float s = 0;
    for (size_t i = 0, n = p.size(); i < n; i++) {
        const W2 a = p[i], b = p[(i + 1) % n];
        const float dx = b.x - a.x, dz = b.z - a.z, l = hypotf(dx, dz);
        if (l < 1e-4f) continue;
        const W2 d{dx / l, dz / l};
        if (!skip || fabsf(d.x * skip->x + d.z * skip->z) < .6f) {
            const float t = std::max(0.f, std::min(l, (q.x - a.x) * d.x + (q.z - a.z) * d.z)), far = hypotf(q.x - a.x - d.x * t, q.z - a.z - d.z * t);
            if (far < h.d) { h.d = far; h.along = s + t; h.at = {a.x + d.x * t, a.z + d.z * t}; h.dir = d; }
        }
        s += l;
    }
    return h;
}
static bool wallsInside(const std::vector<W2> &p, W2 q) {
    bool in = false;
    for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++)
        if ((p[i].z > q.z) != (p[j].z > q.z) && q.x < (p[j].x - p[i].x) * (q.z - p[i].z) / (p[j].z - p[i].z) + p[i].x) in = !in;
    return in;
}

/** A grid that fades to the sides and to the top; white when the strength and the colour come with every frame. */
static void wallsPicture(Walls &w) {
    std::vector<uint8_t> px((size_t) WALL_W * WALL_H * 4);
    const float cell = 64.f;
    for (int y = 0; y < WALL_H; y++) for (int x = 0; x < WALL_W; x++) {
        const float u = fabsf(fmodf((float) x + .5f, cell) - cell * .5f), v = fabsf(fmodf((float) y + .5f, cell) - cell * .5f);       // the lines in the middle of the squares: none is cut
        const float line = std::max(1.f - std::max(0.f, std::min(1.f, u - 2.6f)), 1.f - std::max(0.f, std::min(1.f, v - 2.6f)));
        const float glow = .16f * std::max(expf(-u * .13f), expf(-v * .13f));
        const float side = fabsf(((float) x + .5f) / WALL_W * 2.f - 1.f), top = std::min(1.f, ((float) y + .5f) / (WALL_H * .28f));
        const float m = (1.f - side * side) * (1.f - side * side) * top, a = std::max(line, glow) * m;
        uint8_t *o = &px[((size_t) y * WALL_W + x) * 4];
        for (int c = 0; c < 3; c++) o[c] = (uint8_t) lroundf(255.f * a * (S.extColorScale ? 1.f : w.rgb[c]));
        o[3] = (uint8_t) lroundf(255.f * a);
    }
    uploadRgbaToSwapchain(R3D.wallSc, R3D.wallGlImgs, R3D.wallVkImgs, WALL_W, WALL_H, px.data());
    R3D.wallUploaded = true;
}

/** The view of the room, instead of the game. */
static bool wallsRoom(Walls &w, bool show) {
    auto gipa = realSym<PFN_xrGetInstanceProcAddr>("xrGetInstanceProcAddr");
    if (!gipa || !S.extPassthrough) return false;
    if (show && !w.ptTried) {
        w.ptTried = true;
        PFN_xrCreatePassthroughFB mk = nullptr; PFN_xrCreatePassthroughLayerFB mkl = nullptr;
        gipa(S.inst, "xrCreatePassthroughFB", (PFN_xrVoidFunction *) &mk); gipa(S.inst, "xrCreatePassthroughLayerFB", (PFN_xrVoidFunction *) &mkl);
        XrPassthroughCreateInfoFB ci{XR_TYPE_PASSTHROUGH_CREATE_INFO_FB};
        ci.flags = XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB;
        XrResult r = mk ? mk(S.sess, &ci, &w.pt) : XR_ERROR_FUNCTION_UNSUPPORTED;
        if (XR_SUCCEEDED(r)) {
            XrPassthroughLayerCreateInfoFB li{XR_TYPE_PASSTHROUGH_LAYER_CREATE_INFO_FB};
            li.passthrough = w.pt; li.purpose = XR_PASSTHROUGH_LAYER_PURPOSE_RECONSTRUCTION_FB; li.flags = XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB;
            r = mkl ? mkl(S.sess, &li, &w.ptl) : XR_ERROR_FUNCTION_UNSUPPORTED;
        }
        if (XR_FAILED(r)) w.ptl = XR_NULL_HANDLE;           // the game uses it itself
        w.ptRuns = w.ptl != XR_NULL_HANDLE;
        SLOGI("walls: room view %d", (int) r);
    }
    if (w.ptl == XR_NULL_HANDLE) return false;
    if (show != w.ptRuns) {
        PFN_xrPassthroughStartFB go = nullptr; PFN_xrPassthroughPauseFB no = nullptr;
        gipa(S.inst, "xrPassthroughStartFB", (PFN_xrVoidFunction *) &go); gipa(S.inst, "xrPassthroughPauseFB", (PFN_xrVoidFunction *) &no);
        if (show ? go && XR_SUCCEEDED(go(w.pt)) : no && XR_SUCCEEDED(no(w.pt))) w.ptRuns = show;
    }
    return w.ptRuns;
}

/** Adds what is to be seen of the boundary on top of everything else; outside of it nothing of the game is left. */
static void wallsLayers(XrTime t, std::vector<const XrCompositionLayerBaseHeader *> &layers) {
    Walls &w = gWalls;
    auto loc = realSym<PFN_xrLocateSpace>("xrLocateSpace");
    if (!w.on || !loc || !S.viewSpace || !R3D.wallSc) return;
    if (w.had != S.sess) {
        w.had = S.sess; w.stage = XR_NULL_HANDLE; w.ptTried = w.ptRuns = false; w.pt = XR_NULL_HANDLE; w.ptl = XR_NULL_HANDLE; w.last = 0;
        auto ref = realSym<PFN_xrCreateReferenceSpace>("xrCreateReferenceSpace");
        XrReferenceSpaceCreateInfo rs{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
        rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_STAGE; rs.poseInReferenceSpace.orientation.w = 1;
        if (!ref || XR_FAILED(ref(S.sess, &rs, &w.stage))) w.stage = XR_NULL_HANDLE;
    }
    if (w.stage == XR_NULL_HANDLE) return;
    if (!R3D.wallUploaded) wallsPicture(w);
    const float dt = w.last ? std::max(.004f, std::min(.05f, (float) (t - w.last) * 1e-9f)) : .014f;
    w.last = t;

    auto where = [&](XrSpace s, V3 &p, Q4 *q) {
        XrSpaceLocation l{XR_TYPE_SPACE_LOCATION};
        if (!s || XR_FAILED(loc(s, w.stage, t, &l)) || !(l.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT)) return false;
        p = {l.pose.position.x, l.pose.position.y, l.pose.position.z};
        if (q) *q = {l.pose.orientation.x, l.pose.orientation.y, l.pose.orientation.z, l.pose.orientation.w};
        return true;
    };
    V3 dev[3]{}; bool ok[3] = {where(S.viewSpace, dev[0], nullptr), false, false};
    V3 lp{}; Q4 lq{0, 0, 0, 1}; const bool local = where(S.localSpace, lp, &lq);
    XrSpace grip[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE}, aim[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
    {
        std::lock_guard<std::mutex> lk(S.gameBindMtx);
        for (auto &e : S.gameSpaces) {
            if (e.second.isDetached) continue;
            auto a = S.gameActs.find(e.second.action);
            if (a == S.gameActs.end()) continue;
            const int h = e.second.subHand >= 0 ? e.second.subHand : a->second.hand;
            if (h < 0 || h > 1) continue;
            if (a->second.role == GAR_GRIP) grip[h] = e.first; else if (a->second.role == GAR_AIM) aim[h] = e.first;
        }
    }
    for (int h = 0; h < 2; h++) {
        const BareHandState b = snapshotBareHand(h);
        if (b.active && local) { dev[h + 1] = vadd(lp, vrot(lq, b.gripPos)); ok[h + 1] = true; }
        else ok[h + 1] = where(S.sGrip[h], dev[h + 1], nullptr) || where(grip[h], dev[h + 1], nullptr) || where(aim[h], dev[h + 1], nullptr);
    }
    if (ok[0] && !w.placed) wallsCircle(w, dev[0]);

    // how strong each piece is, by the headset's own rule (guard.h, tickGuard)
    float want[4] = {}; WallHit hit[4];
    if (w.placed) for (int i = 0; i < 3; i++) {
        if (!ok[i]) { w.prevIn[i] = 9.f; continue; }
        const W2 q{dev[i].x, dev[i].z};
        hit[i] = wallsHit(w.poly, q, nullptr);
        const float in = wallsInside(w.poly, q) ? hit[i].d : -hit[i].d, speed = w.prevIn[i] < 8.f ? std::max(0.f, std::min(2.5f, (w.prevIn[i] - in) / dt)) : 0.f;
        w.prevIn[i] = in;
        const float base = (i == 0 ? (w.circle ? .38f : .55f) : (w.circle ? .20f : .32f)) * w.sens;
        auto strength = [&](float d) { return std::max(0.f, std::min(1.f, (base + speed * .22f - d) / .20f)); };
        want[i] = strength(in);
        if (i == 0) {
            w.out = in < (w.out ? .06f : -.04f);
            if (!w.circle) { hit[3] = wallsHit(w.poly, q, &hit[0].dir); if (hit[3].d < 8.f) want[3] = strength(in < 0 ? -hit[3].d : hit[3].d); }
        }
    }
    const V3 step = vsub(dev[0], w.headWas); w.headWas = dev[0];
    if (w.out && w.circle && ok[0] && vlen(step) / dt < .35f) { w.outFor += dt; if (w.outFor > 2.5f) wallsCircle(w, dev[0]); }       // standing still in another place: the circle comes along
    else w.outFor = 0;

#ifdef METULAS_TEST
    static XrTime said = 0;
    if (t - said > 1500000000LL) { said = t; SLOGI("walls: head %d (%.2f %.2f %.2f) hands %d %d in %.2f want %.2f %.2f %.2f %.2f out %d layers %d", ok[0], dev[0].x, dev[0].y, dev[0].z, ok[1], ok[2], w.prevIn[0], want[0], want[1], want[2], want[3], w.out, (int) layers.size()); }
#endif
    if (w.out) {
        const bool room = wallsRoom(w, true);
        std::vector<const XrCompositionLayerBaseHeader *> keep;
        if (!room) for (auto *l : layers) if (l && l->type == XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB) keep.push_back(l);        // the game shows the room itself
        layers.swap(keep);
        if (room) {
            w.ptLayer = {XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB};
            w.ptLayer.flags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT; w.ptLayer.layerHandle = w.ptl;
            layers.push_back((const XrCompositionLayerBaseHeader *) &w.ptLayer);
        }
    } else if (w.ptRuns) wallsRoom(w, false);

    for (int k = 0; k < 4; k++) {
        w.fade[k] += (want[k] - w.fade[k]) * (1.f - expf(-dt * (want[k] > w.fade[k] ? 14.f : 4.f)));
        if (w.fade[k] < (S.extColorScale ? .015f : .5f)) continue;
        if (want[k] > 0.f && hit[k].d < 8.f) {              // else it fades where it was
            const WallHit &h = hit[k];
            const float slip = roundf(h.along / .2f) * .2f - h.along;         // the grid stands still, the piece of it that you see goes along
            W2 n{-h.dir.z, h.dir.x};
            if ((dev[0].x - h.at.x) * n.x + (dev[0].z - h.at.z) * n.z < 0) n = {-n.x, -n.z};
            const float yaw = atan2f(n.x, n.z);
            w.pose[k].orientation = {0, sinf(yaw * .5f), 0, cosf(yaw * .5f)};
            w.pose[k].position = {h.at.x + h.dir.x * slip, w.floor + 1.2f, h.at.z + h.dir.z * slip};
        }
        const float a = w.fade[k], red = std::max(0.f, std::min(1.f, (.16f - (k < 3 ? w.prevIn[k] : hit[3].d)) / .10f));
        w.tint[k] = {XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR};
        w.tint[k].colorScale = {a * (w.rgb[0] + (1.f - w.rgb[0]) * red), a * w.rgb[1] * (1.f - .9f * red), a * w.rgb[2] * (1.f - .9f * red), a};
        XrCompositionLayerQuad &q = w.quad[k];
        q = {XR_TYPE_COMPOSITION_LAYER_QUAD};
        q.next = S.extColorScale ? &w.tint[k] : nullptr;
        q.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        q.space = w.stage; q.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        q.subImage.swapchain = R3D.wallSc; q.subImage.imageRect = {{0, 0}, {WALL_W, WALL_H}};
        q.pose = w.pose[k]; q.size = {1.6f, 2.4f};
        layers.push_back((const XrCompositionLayerBaseHeader *) &q);
    }
}

/** Has the game taken another OpenXR loader than this one? Then there is no menu in it and no boundary, and it must not go on inside Metulas. */
static void *aroundThread(void *) {
    struct Look { const char *me, *real; std::string other; } l{};
    Dl_info di{};
    if (!dladdr((void *) &aroundThread, &di) || !di.dli_fname) return nullptr;
    l.me = di.dli_fname; l.real = "libopenxr_real19.so";
    for (int i = 0; i < 60 && l.other.empty(); i++) {
        usleep(i < 20 ? 500000 : 3000000);
        dl_iterate_phdr([](struct dl_phdr_info *p, size_t, void *d) {
            Look &k = *(Look *) d;
            const char *n = p->dlpi_name;
            if (!n || !strstr(n, "libopenxr_loader") || strstr(n, "/games/")) return 0;           // ours lies in files/games/<game>/lib
            k.other = n; return 1;
        }, &l);
    }
    if (l.other.empty()) return nullptr;
    SLOGI("the game goes around the menu library: %s", l.other.c_str());
    if (const char *x = getenv("METULAS_GAME_XR")) {
        std::string f(x); f = f.substr(0, f.find_last_of('/')) + "/around";
        if (FILE *o = fopen(f.c_str(), "w")) fclose(o);
    }
    jniStartPackage("com.stormwiwormpi.metulas", false);
    usleep(180000);
    _exit(0);
}
static void wallsStart() {
    if (!getenv("METULAS_GAME_XR")) return;
    wallsRead();
    pthread_t t = 0; if (pthread_create(&t, nullptr, aroundThread, nullptr) == 0) pthread_detach(t);
}
