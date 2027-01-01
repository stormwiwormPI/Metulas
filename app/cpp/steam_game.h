// Valve's real SteamVR interface inside a game on a headset. The page itself runs in Metulas (SteamUi.java) and is drawn into a surface that belongs to
// the headset's own compositor: the game never touches the picture, so it stays as sharp as in Metulas and costs the game nothing. Metulas says where
// every window of the page stands (packet 30), the game says where the head and the hands are, and a window that is carried moves here, at full frame rate.

static inline V3 add(V3 a, V3 b) { return vadd(a, b); }
static inline V3 sub(V3 a, V3 b) { return vsub(a, b); }
static inline V3 mul(V3 a, float s) { return vmul(a, s); }
static inline V3 cross(V3 a, V3 b) { return vcross(a, b); }
static inline V3 norm(V3 a) { return vnorm(a); }
static inline V3 qrot(Q4 q, V3 v) { return vrot(q, v); }
static inline float dot(V3 a, V3 b) { return vdot(a, b); }
static inline float len(V3 a) { return vlen(a); }
#include "steam_room.h"

struct SteamPose { V3 p; Q4 q; };
static SteamPose gSteamHead{{0, 1.6f, 0}, {0, 0, 0, 1}}, gSteamGrip[2], gSteamRay[2];
static struct SteamGame {
    std::mutex mx;
    std::vector<float> list; int n = 0;             // the newest places of the page's windows, as steamPlace wants them
    float pageW = 2200, pageH = 2350;
    int64_t ticket = 0; int pxW = 0, pxH = 0;       // Metulas has the page and asks for a surface to draw it into
    std::atomic<int> asked{0}; int given = 0;
    XrSession had = XR_NULL_HANDLE;
    XrSwapchain sc = XR_NULL_HANDLE;
    jobject surface = nullptr;
    bool failed = false;
    SteamIn now{};
} gSg;

static bool steamOwn(int panel, float &u, float &v) {
    if (panel < 1 || panel >= NP || !S.panels[panel].hasData) return false;
    const ShimPanel &p = S.panels[panel];
    u = p.uw > 0 ? p.uw / (float) p.wpx : 1.f; v = p.uh > 0 ? p.uh / (float) p.hpx : 1.f;
    return true;
}
/** The windows as the last finished tick left them. Most games read their buttons on one thread and hand in their frames on another: while the first one
 * puts the list together anew, the second one would find it empty, and the whole menu would be gone for that frame. */
static struct { std::mutex mx; decltype(gSteam) s; std::atomic<bool> on{false}; } gSteamShown;
static void steamShow() { { std::lock_guard<std::mutex> lk(gSteamShown.mx); gSteamShown.s = gSteam; } gSteamShown.on.store(gSteam.on); }
/** Panels of the shell that Valve's interface shows in its own way. */
static bool steamHides(int p) { return S.menuVer == 6 && !gPhone && p != P_LEFT && p != P_RIGHT && (gSteamShown.on.load() || p != P_TOAST); }

/** From Metulas (network thread): 30 where the windows are, 31 one was picked up, 32 it wants a surface. */
static void steamPacket(int type, const uint8_t *b, uint32_t len) {
    if (type == 30 && len >= 12) {
        int n = 0; memcpy(&n, b, 4);
        if (n < 0 || n > STEAM_MAX || len < 12 + (uint32_t) n * STEAM_N * 4) return;
        std::lock_guard<std::mutex> lk(gSg.mx);
        memcpy(&gSg.pageW, b + 4, 4); memcpy(&gSg.pageH, b + 8, 4);
        gSg.list.resize((size_t) n * STEAM_N); if (n) memcpy(gSg.list.data(), b + 12, (size_t) n * STEAM_N * 4);
        gSg.n = n;
    } else if (type == 31 && len >= 56) {
        std::lock_guard<std::mutex> lk(gGrab.mx);
        memcpy(gGrab.in, b, 56); gGrab.fresh = true;
    } else if (type == 32 && len >= 16) {
        std::lock_guard<std::mutex> lk(gSg.mx);
        memcpy(&gSg.ticket, b, 8); memcpy(&gSg.pxW, b + 8, 4); memcpy(&gSg.pxH, b + 12, 4);
        gSg.asked++;
    }
}

/** Hands our surface to Metulas. Android passes a surface to another app only through a call like this one, not over a socket. */
static bool steamGive(JNIEnv *env, jobject surface, int64_t ticket) {
    env->PushLocalFrame(24);
    auto bad = [&](const char *w) { if (!env->ExceptionCheck()) return false; SLOGW("steam: %s failed", w); env->ExceptionDescribe(); env->ExceptionClear(); return true; };
    bool ok = false;
    do {
        jclass cUri = env->FindClass("android/net/Uri"), cB = env->FindClass("android/os/Bundle"), cR = env->FindClass("android/content/ContentResolver");
        if (bad("classes") || !gAppCtx) break;
        jobject uri = env->CallStaticObjectMethod(cUri, env->GetStaticMethodID(cUri, "parse", "(Ljava/lang/String;)Landroid/net/Uri;"), env->NewStringUTF("content://com.stormwiwormpi.metulas.windows/steam"));
        jobject b = env->NewObject(cB, env->GetMethodID(cB, "<init>", "()V"));
        env->CallVoidMethod(b, env->GetMethodID(cB, "putParcelable", "(Ljava/lang/String;Landroid/os/Parcelable;)V"), env->NewStringUTF("surface"), surface);
        env->CallVoidMethod(b, env->GetMethodID(cB, "putLong", "(Ljava/lang/String;J)V"), env->NewStringUTF("ticket"), (jlong) ticket);
        if (bad("bundle")) break;
        jobject cr = env->CallObjectMethod(gAppCtx, env->GetMethodID(env->GetObjectClass(gAppCtx), "getContentResolver", "()Landroid/content/ContentResolver;"));
        if (bad("resolver") || !cr) break;
        jobject r = env->CallObjectMethod(cr, env->GetMethodID(cR, "call", "(Landroid/net/Uri;Ljava/lang/String;Ljava/lang/String;Landroid/os/Bundle;)Landroid/os/Bundle;"), uri, env->NewStringUTF("steam"), nullptr, b);
        if (bad("call")) break;
        ok = r != nullptr;
    } while (false);
    env->PopLocalFrame(nullptr);
    return ok;
}

/** A surface that the headset's compositor shows. */
static bool surfaceMake(JNIEnv *env, int w, int h, XrSwapchain &sc, jobject &surface) {
    PFN_xrCreateSwapchainAndroidSurfaceKHR make = nullptr;
    if (auto g = realSym<PFN_xrGetInstanceProcAddr>("xrGetInstanceProcAddr")) g(S.inst, "xrCreateSwapchainAndroidSurfaceKHR", (PFN_xrVoidFunction *) &make);
    XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    ci.usageFlags = XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
    ci.width = (uint32_t) w; ci.height = (uint32_t) h;
    jobject s = nullptr;
    XrResult r = make ? make(S.sess, &ci, &sc, &s) : XR_ERROR_FUNCTION_UNSUPPORTED;
    if (XR_FAILED(r) && make) {                 // this runtime wants the numbers a normal swapchain has
        ci.format = 0x8C43; ci.sampleCount = ci.faceCount = ci.arraySize = ci.mipCount = 1;
        r = make(S.sess, &ci, &sc, &s);
    }
    SLOGI("surface %d x %d -> %d", w, h, (int) r);
    if (XR_FAILED(r) || !s) { sc = XR_NULL_HANDLE; return false; }
    if (surface) env->DeleteGlobalRef(surface);
    surface = env->NewGlobalRef(s);
    if (env->GetObjectRefType(s) == JNILocalRefType) env->DeleteLocalRef(s);        // Meta's runtime gives a global reference, which belongs to it: deleting that as a local one ends the game
    return true;
}

// ---- the PC's screen in a window of the menu: Metulas' video decoder fills this surface, and the compositor shows it behind a hole in that window
static struct LiveGame {
    std::mutex mx;
    int64_t ticket = 0; int w = 0, h = 0, panel = -1; float r[4]{};
    int64_t done = 0; int scW = 0, scH = 0;     // render thread
    XrSession had = XR_NULL_HANDLE; XrSwapchain sc = XR_NULL_HANDLE; jobject surface = nullptr;
    int at = -1; float u[4]{};                  // this frame: the window, and its part in 0..1 of the whole panel picture
} gLive;
static void livePacket(const uint8_t *b, uint32_t len) {
    if (len < 36) return;
    std::lock_guard<std::mutex> lk(gLive.mx);
    memcpy(&gLive.ticket, b, 8); memcpy(&gLive.w, b + 8, 4); memcpy(&gLive.h, b + 12, 4); memcpy(&gLive.panel, b + 16, 4); memcpy(gLive.r, b + 20, 16);
}
static void liveFrame() {
    int64_t ticket; int w, h;
    { std::lock_guard<std::mutex> lk(gLive.mx); ticket = gLive.ticket; w = gLive.w; h = gLive.h; gLive.at = gLive.panel; memcpy(gLive.u, gLive.r, 16); }
    if (gLive.had != S.sess) { gLive.had = S.sess; gLive.sc = XR_NULL_HANDLE; gLive.done = 0; }        // the old one went with its session
    if (!S.sess || !S.extSurface || !gVm || !ticket || w < 16 || h < 16 || w > 4096 || h > 4096) { gLive.at = -1; return; }
    if (gLive.done != ticket) {
        gLive.done = ticket;
        JNIEnv *env = nullptr; bool attached = false;
        if (gVm->GetEnv((void **) &env, JNI_VERSION_1_6) != JNI_OK) attached = gVm->AttachCurrentThread(&env, nullptr) == JNI_OK;
        if (!env) return;
        if (gLive.sc && (gLive.scW != w || gLive.scH != h)) {
            if (auto del = realSym<PFN_xrDestroySwapchain>("xrDestroySwapchain")) del(gLive.sc);
            gLive.sc = XR_NULL_HANDLE;
        }
        if (gLive.sc || surfaceMake(env, w, h, gLive.sc, gLive.surface)) {
            gLive.scW = w; gLive.scH = h;
            struct Job { jobject s; int64_t t; };
            Job *j = new Job{env->NewGlobalRef(gLive.surface), ticket};
            pthread_t t = 0;
            if (pthread_create(&t, nullptr, [](void *p) -> void * {
                Job *q = (Job *) p; JNIEnv *e = nullptr;
                if (gVm->AttachCurrentThread(&e, nullptr) != JNI_OK) return nullptr;
                for (int i = 0; i < 3; i++) { if (steamGive(e, q->s, q->t)) { SLOGI("live: Metulas draws into it"); break; } usleep(300000); }
                e->DeleteGlobalRef(q->s); delete q;
                gVm->DetachCurrentThread();
                return nullptr;
            }, j) == 0) pthread_detach(t); else { env->DeleteGlobalRef(j->s); delete j; }
        }
        if (attached) gVm->DetachCurrentThread();
    }
    if (!gLive.sc) gLive.at = -1;
}
static XrSwapchainSubImage liveImage() { XrSwapchainSubImage i{}; i.swapchain = gLive.sc; i.imageRect = {{0, 0}, {gLive.scW, gLive.scH}}; return i; }

/** Render thread: makes the surface once Metulas asked for one, again for each new session. */
static void steamSurface() {
    const int asked = gSg.asked.load();
    if (!S.extSurface || !S.sess || !asked || !gVm) return;
    if (gSg.had != S.sess) { gSg.had = S.sess; gSg.sc = XR_NULL_HANDLE; gSg.failed = false; gSg.given = 0; }        // the old one went with its session
    if (gSg.failed || gSg.given == asked) return;
    JNIEnv *env = nullptr; bool attached = false;
    if (gVm->GetEnv((void **) &env, JNI_VERSION_1_6) != JNI_OK) attached = gVm->AttachCurrentThread(&env, nullptr) == JNI_OK;
    if (!env) return;
    if (!gSg.sc) {
        gSg.failed = !surfaceMake(env, gSg.pxW, gSg.pxH, gSg.sc, gSg.surface);
    }
    if (gSg.sc && gSg.surface) {
        gSg.given = asked;
        pthread_t t = 0;
        if (pthread_create(&t, nullptr, [](void *) -> void * {
            JNIEnv *e = nullptr;
            if (gVm->AttachCurrentThread(&e, nullptr) != JNI_OK) return nullptr;
            jobject mine = e->NewLocalRef(gSg.surface);
            for (int i = 0; i < 4 && mine; i++) {
                int64_t ticket; { std::lock_guard<std::mutex> lk(gSg.mx); ticket = gSg.ticket; }
                if (steamGive(e, mine, ticket)) { SLOGI("steam: Metulas draws into it"); break; }
                usleep(500000);
            }
            gVm->DetachCurrentThread();
            return nullptr;
        }, nullptr) == 0) pthread_detach(t);
    }
    if (attached) gVm->DetachCurrentThread();
}

/** Head, hands and pointers for the page, and where a carried window is. */
static void steamSend(XrTime t) {
    V3 hp = gSteamHead.p; Q4 hq = gSteamHead.q;
    auto loc = realSym<PFN_xrLocateSpace>("xrLocateSpace");
    XrSpaceLocation hl{XR_TYPE_SPACE_LOCATION};
    if (loc && S.viewSpace && S.localSpace && XR_SUCCEEDED(loc(S.viewSpace, S.localSpace, t, &hl)) && (hl.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT)) {
        hp = {hl.pose.position.x, hl.pose.position.y, hl.pose.position.z};
        hq = {hl.pose.orientation.x, hl.pose.orientation.y, hl.pose.orientation.z, hl.pose.orientation.w};
    }
    gSteamHead = {hp, hq};
    float f[48]; int k = 0;
    auto put = [&](V3 p, Q4 q) { f[k++] = p.x; f[k++] = p.y; f[k++] = p.z; f[k++] = q.w; f[k++] = q.x; f[k++] = q.y; f[k++] = q.z; };
    put(hp, hq);
    for (int i = 0; i < 2; i++) {
        const HandState &h = S.hands[i];
        gSteamGrip[i] = h.gripValid ? SteamPose{h.gripPos, h.gripRot} : h.aimValid ? SteamPose{h.aimPos, h.aimRot} : SteamPose{add(hp, qrot(hq, v3(i ? .22f : -.22f, -.35f, -.35f))), hq};
        put(gSteamGrip[i].p, gSteamGrip[i].q);
    }
    for (int i = 0; i < 2; i++) {
        const HandState &h = S.hands[i];
        gSteamRay[i] = h.aimValid ? SteamPose{h.aimPos, h.aimRot} : gSteamGrip[i];
        put(gSteamRay[i].p, gSteamRay[i].q);
        gSg.now.h[i] = {gSteamRay[i].p, gSteamRay[i].q, h.aimValid, h.trigger, h.thumbY};
    }
    gSg.now.head = hp; gSg.now.time = (double) monotonicMs() * .001;
    f[k++] = (float) (S.activeHand + 2); f[k++] = S.hands[S.activeHand].thumbY; f[k++] = 0.f;
    {
        std::lock_guard<std::mutex> lk(gGrab.mx);
        const SteamGrab &g = gGrab;
        f[k++] = g.live && !g.fresh ? (float) g.id : 0.f;
        f[k++] = g.p.x; f[k++] = g.p.y; f[k++] = g.p.z; f[k++] = g.q.w; f[k++] = g.q.x; f[k++] = g.q.y; f[k++] = g.q.z; f[k++] = (float) g.frames;
    }
    ipcSend(30, f, (uint32_t) k * 4);
}

/** Once per frame while the menu is there, after the hands are known. */
static void steamTick(XrTime t) {
    const bool had = gSteam.n > 0;
    gSteam.on = false; gSteam.n = 0;
    if (S.menuVer != 6 || gPhone) return;
    steamSend(t);
    static std::vector<float> l;
    int n; { std::lock_guard<std::mutex> lk(gSg.mx); n = gSg.n; l = gSg.list; gSteam.w = gSg.pageW; gSteam.h = gSg.pageH; }
    if (!gSg.sc || n <= 0) return;
    const V3 hp[2] = {gSteamGrip[0].p, gSteamGrip[1].p}, rp[2] = {gSteamRay[0].p, gSteamRay[1].p};
    const Q4 hq[2] = {gSteamGrip[0].q, gSteamGrip[1].q}, rq[2] = {gSteamRay[0].q, gSteamRay[1].q};
    gSteam.on = true;
    steamPlace(l.data(), n, gSteamHead.p, gSteamHead.q, hp, hq, rp, rq);
    {
        ShimPanel &P = S.panels[P_RIGHT];
        V3 p; Q4 q; float w;
        if ((P.targetAlpha > .003f || P.alpha > .003f) && P.uw > 0 && P.uh > 0 && P.wpx > 0 && !S.custom[P_RIGHT].active
                && steamBeside((P.uh / (float) P.hpx * P.hm) / (P.uw / (float) P.wpx * P.wm), p, q, w)) {
            const Home h{p, q, w / (P.uw / (float) P.wpx * P.wm)};
            S.homes[P_RIGHT] = h;
            setTarget(P, h);
            if (P.alpha < .05f) setPose(P, h);
        }
    }
    const SteamIn::Hand &h = gSg.now.h[S.activeHand];
    steamLaser(h.ok, h.p, qrot(h.q, v3(0, 0, -1)), gSg.now.time, had);
}

/** A hit as the shell wants it: 64 and a place on the page, or one of its panels and a place on that. */
static int steamPointer(const SteamHit &h, float &x, float &y) {
    const SteamLayer &l = gSteam.l[h.i];
    const float u = l.s[0] + (l.s[2] - l.s[0]) * h.x, v = l.s[1] + (l.s[3] - l.s[1]) * h.y;
    if (l.own > 0) { x = u * S.panels[l.own - 1].wpx; y = v * S.panels[l.own - 1].hpx; return l.own - 1; }
    x = u * gSteam.w; y = v * gSteam.h;
    return 64;
}

/** Every window becomes a layer of the headset's compositor. room: how many it still takes. */
static void steamLayers(std::vector<const XrCompositionLayerBaseHeader *> &out, int room, float menu, XrColor4f tint, XrColor4f bias) {
    static XrCompositionLayerCylinderKHR cyl[STEAM_MAX + 1]; static XrCompositionLayerQuad quad[STEAM_MAX + 1];
    static XrCompositionLayerColorScaleBiasKHR csb[STEAM_MAX + 1]; static XrCompositionLayerSettingsFB fine[STEAM_MAX + 1];
    if (gLive.at >= 0) room--;
    static decltype(gSteam) gSteam;             // from here on the copy
    { std::lock_guard<std::mutex> lk(gSteamShown.mx); gSteam = gSteamShown.s; }
    if (!gSteam.on || room <= 0) return;
    int use[STEAM_MAX], n = 0; float size[STEAM_MAX];
    for (int i = 0; i < gSteam.n; i++) {
        const SteamLayer &l = gSteam.l[i];
        if (l.a * (l.laser ? gSteam.laser : 1.f) * menu <= .004f || l.x1 - l.x0 < 1e-4f || l.y1 - l.y0 < 1e-4f) continue;
        const float s = len(v3(l.w.m[0], l.w.m[1], l.w.m[2]));
        size[n] = (l.x1 - l.x0) * (l.y1 - l.y0) * s * s; use[n++] = i;
    }
    while (n > room) {                              // more than the headset can show at once: the smallest one stays away
        int k = 0; for (int i = 1; i < n; i++) if (size[i] < size[k]) k = i;
        for (int i = k; i + 1 < n; i++) { use[i] = use[i + 1]; size[i] = size[i + 1]; }
        n--;
    }
    bool live = false;
    for (int k = 0; k < n; k++) {
        SteamLayer l = gSteam.l[use[k]];
        int j = k;
        // the PC's screen stands behind its window: first a piece of that window with the picture, then the window itself with the hole in it
        bool film = !live && l.own > 0 && l.own - 1 == gLive.at && l.s[2] - l.s[0] > 1e-4f && l.s[3] - l.s[1] > 1e-4f;
        if (film) {
            live = true; k--; j = STEAM_MAX;
            const float du = l.s[2] - l.s[0], dv = l.s[3] - l.s[1], w = l.x1 - l.x0, h = l.y1 - l.y0, x0 = l.x0, y0 = l.y0;
            l.x0 = x0 + w * (gLive.u[0] - l.s[0]) / du; l.x1 = x0 + w * (gLive.u[2] - l.s[0]) / du;
            l.y0 = y0 + h * (1.f - (gLive.u[3] - l.s[1]) / dv); l.y1 = y0 + h * (1.f - (gLive.u[1] - l.s[1]) / dv);
        }
        const float a = std::min(1.f, l.a * (l.laser ? gSteam.laser : 1.f) * menu);
        XrSwapchainSubImage img{};
        if (film) img = liveImage();
        else if (l.own > 0) {
            const ShimPanel &p = S.panels[l.own - 1];
            if (!p.sc) continue;
            const int w = std::max(1, (int) lroundf((l.s[2] - l.s[0]) * p.wpx)), h = std::max(1, (int) lroundf((l.s[3] - l.s[1]) * p.hpx));
            img.swapchain = p.sc; img.imageRect = {{0, S.gfx == GFX_GLES ? p.hpx - h : 0}, {w, h}};
        } else {
            const int x0 = (int) lroundf(l.s[0] * gSg.pxW), y0 = (int) lroundf(l.s[1] * gSg.pxH), x1 = (int) lroundf(l.s[2] * gSg.pxW), y1 = (int) lroundf(l.s[3] * gSg.pxH);
            img.swapchain = gSg.sc; img.imageRect = {{std::max(0, x0), std::max(0, STEAM_FLIP ? gSg.pxH - y1 : y0)}, {std::max(1, std::min(gSg.pxW, x1) - std::max(0, x0)), std::max(1, std::min(gSg.pxH, y1) - std::max(0, y0))}};
        }
        csb[j] = {XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR};
        csb[j].colorScale = {a * tint.r * l.tint[0], a * tint.g * l.tint[1], a * tint.b * l.tint[2], a};
        csb[j].colorBias = {bias.r * a, bias.g * a, bias.b * a, 0};
        const void *next = S.extColorScale ? &csb[j] : nullptr;
        if (S.extLayerFine) {
            fine[j] = {XR_TYPE_COMPOSITION_LAYER_SETTINGS_FB}; fine[j].next = next;
            fine[j].layerFlags = XR_COMPOSITION_LAYER_SETTINGS_QUALITY_SUPER_SAMPLING_BIT_FB;       // small text stays calm when the head moves
            next = &fine[j];
        }
        const float *m = l.w.m, s = len(v3(m[0], m[1], m[2])), xm = (l.x0 + l.x1) / 2, ym = (l.y0 + l.y1) / 2;
        if (l.R > 0.f && l.pitch == 0.f && S.extCylinder && (l.x1 - l.x0) / l.R < 3.f) {
            const Q4 q = qmul(steamTurn(norm(v3(m[0], m[1], m[2])), norm(v3(m[4], m[5], m[6]))), qaxis(v3(0, 1, 0), -xm / l.R));
            const V3 c = v3(m[4] * ym + m[8] * l.R + m[12], m[5] * ym + m[9] * l.R + m[13], m[6] * ym + m[10] * l.R + m[14]);       // the middle of the circle it stands on
            XrCompositionLayerCylinderKHR &y = cyl[j];
            y = {XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR};
            y.next = next; y.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT; y.space = S.localSpace; y.eyeVisibility = XR_EYE_VISIBILITY_BOTH; y.subImage = img;
            y.pose = {{q.x, q.y, q.z, q.w}, {c.x, c.y, c.z}};
            y.radius = l.R * s; y.centralAngle = (l.x1 - l.x0) / l.R; y.aspectRatio = (l.x1 - l.x0) / (l.y1 - l.y0);
            out.push_back((const XrCompositionLayerBaseHeader *) &y);
        } else {
            // flat, or a tilted piece of a wide curve (the bar): its bend is about a centimetre, so a flat piece through the middle of it looks the same
            const V3 p0 = steamPoint(l, l.x0, ym), p1 = steamPoint(l, l.x1, ym), pm = steamPoint(l, xm, ym), v0 = steamPoint(l, xm, l.y0), v1 = steamPoint(l, xm, l.y1);
            const V3 X = sub(p1, p0), Yr = sub(v1, v0), xn = norm(X), Y = sub(Yr, mul(xn, dot(Yr, xn))), c = add(mul(pm, 2.f / 3.f), mul(add(p0, p1), 1.f / 6.f));
            const Q4 q = steamTurn(xn, norm(Y));
            XrCompositionLayerQuad &y = quad[j];
            y = {XR_TYPE_COMPOSITION_LAYER_QUAD};
            y.next = next; y.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT; y.space = S.localSpace; y.eyeVisibility = XR_EYE_VISIBILITY_BOTH; y.subImage = img;
            y.pose = {{q.x, q.y, q.z, q.w}, {c.x, c.y, c.z}}; y.size = {len(X), len(Y)};
            out.push_back((const XrCompositionLayerBaseHeader *) &y);
        }
    }
}
