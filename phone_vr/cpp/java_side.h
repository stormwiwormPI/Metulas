// The Java half (GameView) and the motion sensor. Part of phone_xr.cpp.
#pragma once
static std::atomic<bool> gHasPicture{false};
static void dropScreen();

static void callView(jmethodID m) { Env e; if (e.e && gView && m) { e.e->CallVoidMethod(gView, m); e.bad(); } }

static void JNICALL nSurface(JNIEnv *e, jclass, jobject s) {           // comes back only when nothing draws on the old one any more
    std::lock_guard<std::recursive_mutex> lk(gMx);
    dropScreen();
    if (gWin) ANativeWindow_release(gWin);
    gWin = s ? ANativeWindow_fromSurface(e, s) : nullptr;
    gWinRev++;
    steer();
}
static void JNICALL nPause(JNIEnv *, jclass, jboolean p) { std::lock_guard<std::recursive_mutex> lk(gMx); gPaused = p; steer(); }
static void JNICALL nScreen(JNIEnv *, jclass, jint w, jint h, jint rot, jfloat hz) {
    std::lock_guard<std::mutex> lk(gIn.mx);
    gIn.w = std::max(w, h); gIn.h = std::min(w, h); gIn.rot = rot; if (hz > 20) gIn.hz = hz;
}
static void JNICALL nLook(JNIEnv *, jclass, jfloat yaw, jfloat pitch) { std::lock_guard<std::mutex> lk(gIn.mx); gIn.yaw += yaw; gIn.pitch = clampf(gIn.pitch + pitch, -1.45f, 1.45f); }
static void JNICALL nStick(JNIEnv *, jclass, jint h, jfloat x, jfloat y) { std::lock_guard<std::mutex> lk(gIn.mx); gIn.stick[h & 1][0] = clampf(x, -1, 1); gIn.stick[h & 1][1] = clampf(y, -1, 1); }
static void JNICALL nAnalog(JNIEnv *, jclass, jint h, jfloat t, jfloat g) { std::lock_guard<std::mutex> lk(gIn.mx); gIn.trig[h & 1] = clampf(t, 0, 1); gIn.grip[h & 1] = clampf(g, 0, 1); }
static void JNICALL nButtons(JNIEnv *, jclass, jint b) { std::lock_guard<std::mutex> lk(gIn.mx); gIn.buttons = b; }
static void JNICALL nPoint(JNIEnv *, jclass, jboolean on, jfloat x, jfloat y) { std::lock_guard<std::mutex> lk(gIn.mx); gIn.pointing = on; if (on) { gIn.px = x; gIn.py = y; } }
static void JNICALL nReach(JNIEnv *, jclass, jint h, jfloat x, jfloat y, jfloat z, jfloat yaw, jfloat pitch) {
    std::lock_guard<std::mutex> lk(gIn.mx);
    float *r = gIn.reach[h & 1], *t = gIn.turn[h & 1];
    r[0] = clampf(r[0] + x, -.6f, .6f); r[1] = clampf(r[1] + y, -.6f, .7f); r[2] = clampf(r[2] + z, -.3f, .6f);
    t[0] = clampf(t[0] + yaw, -1.4f, 1.4f); t[1] = clampf(t[1] + pitch, -1.4f, 1.4f);
}
static void JNICALL nMode(JNIEnv *e, jclass, jboolean gyro, jboolean viewer, jfloatArray lens) {
    float f[7]; const bool ok = lens && e->GetArrayLength(lens) >= 7;
    if (ok) e->GetFloatArrayRegion(lens, 0, 7, f);
    std::lock_guard<std::mutex> lk(gIn.mx);
    gIn.gyro = gyro; gIn.lens.on = viewer; gIn.pitch = 0;
    if (ok) { auto &o = gIn.lens; o.ipdMm = f[0]; o.k1 = f[1]; o.k2 = f[2]; o.scale = f[3]; o.vert = f[4]; o.shape = f[5]; o.eyeFov = f[6]; }
}
static void JNICALL nRecenter(JNIEnv *, jclass) {
    std::lock_guard<std::mutex> lk(gIn.mx);
    gIn.yaw = gIn.pitch = 0;
    if (gIn.sensorOk) gIn.yaw0 = yawOf(sensorToXr(gIn.sensor, gIn.rot));
    memset(gIn.reach, 0, sizeof gIn.reach); memset(gIn.turn, 0, sizeof gIn.turn);
}

static void JNICALL nPad(JNIEnv *, jclass, jboolean on) { std::lock_guard<std::mutex> lk(gIn.mx); gIn.pad = on; }
/** The menu over the game: 1 opens or closes it, 0 asks. 0 back: it can't show here. */
static jint JNICALL nMenu(JNIEnv *, jclass, jint toggle) { return gMenu ? gMenu->ask(toggle) : 0; }
/** Is there a menu window under this place on the screen? */
static jboolean JNICALL nHit(JNIEnv *, jclass, jfloat x, jfloat y) {
    if (!gMenu) return false;
    float o[3], d[3];
    {
        std::lock_guard<std::mutex> lk(gIn.mx);
        const Pose head = headAt(nowNs()); float tx, ty; halfView(tx, ty);
        const V3 v = qrot(head.q, v3(x * tx, y * ty, -1.f));
        o[0] = head.p.x; o[1] = head.p.y - gIn.height; o[2] = head.p.z; d[0] = v.x; d[1] = v.y; d[2] = v.z;       // LOCAL space
    }
    return gMenu->hit(o, d);
}

static jobject loader(JNIEnv *e, jobject activity) {
    jclass c = e->GetObjectClass(activity), k = e->FindClass("java/lang/Class");
    return e->CallObjectMethod(c, e->GetMethodID(k, "getClassLoader", "()Ljava/lang/ClassLoader;"));
}
/** Puts Metulas' screen over the game's window: the picture, and the buttons on it. */
static void startView(jobject activity) {
    Env env; JNIEnv *e = env.e;
    if (!e || !activity) return;
    if (gActivity && gView && e->IsSameObject(gActivity, activity)) return;
    if (gActivity) e->DeleteGlobalRef(gActivity);
    gActivity = e->NewGlobalRef(activity);
    e->PushLocalFrame(24);
    if (!gViewCls) {
        jclass dl = e->FindClass("dalvik/system/InMemoryDexClassLoader");
        jobject buf = e->NewDirectByteBuffer((void *) GAMEVIEW_DEX, sizeof GAMEVIEW_DEX);
        jobject l = e->NewObject(dl, e->GetMethodID(dl, "<init>", "(Ljava/nio/ByteBuffer;Ljava/lang/ClassLoader;)V"), buf, loader(e, activity));
        if (!env.bad()) {
            jclass cl = e->FindClass("java/lang/ClassLoader");
            jclass v = (jclass) e->CallObjectMethod(l, e->GetMethodID(cl, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;"), e->NewStringUTF("com.stormwiwormpi.metulas.vr.GameView"));
            if (!env.bad() && v) gViewCls = (jclass) e->NewGlobalRef(v);
        }
        static const JNINativeMethod N[] = {{"nSurface", "(Landroid/view/Surface;)V", (void *) nSurface}, {"nPause", "(Z)V", (void *) nPause}, {"nScreen", "(IIIF)V", (void *) nScreen}, {"nLook", "(FF)V", (void *) nLook},
            {"nStick", "(IFF)V", (void *) nStick}, {"nAnalog", "(IFF)V", (void *) nAnalog}, {"nButtons", "(I)V", (void *) nButtons}, {"nPoint", "(ZFF)V", (void *) nPoint}, {"nReach", "(IFFFFF)V", (void *) nReach},
            {"nMode", "(ZZ[F)V", (void *) nMode}, {"nRecenter", "()V", (void *) nRecenter}, {"nPad", "(Z)V", (void *) nPad}, {"nMenu", "(I)I", (void *) nMenu}, {"nHit", "(FF)Z", (void *) nHit}};
        if (gViewCls) { e->RegisterNatives(gViewCls, N, sizeof N / sizeof *N); env.bad(); gShown = e->GetMethodID(gViewCls, "onPicture", "()V"); gMenuShown = e->GetMethodID(gViewCls, "onMenu", "(Z)V"); gEnded = e->GetMethodID(gViewCls, "onEnded", "()V"); gBuzz = e->GetMethodID(gViewCls, "buzz", "(IFJ)V"); env.bad(); }
    }
    if (gViewCls) {
        jobject v = e->CallStaticObjectMethod(gViewCls, e->GetStaticMethodID(gViewCls, "open", "(Landroid/app/Activity;)Lcom/stormwiwormpi/metulas/vr/GameView;"), activity);
        if (!env.bad() && v) { if (gView) e->DeleteGlobalRef(gView); gView = e->NewGlobalRef(v); }
    } else LOGE("GameView could not be loaded");
    e->PopLocalFrame(nullptr);
}
static void waitScreen() { for (int i = 0; i < 40; i++) { { std::lock_guard<std::mutex> lk(gIn.mx); if (gIn.w) return; } usleep(25000); } }

/** The motion sensor, on a thread of its own: it sleeps while the game is away. */
static void startSensor() {
    static std::once_flag once;
    std::call_once(once, [] { std::thread([] {
        pthread_setname_np(pthread_self(), "metulas-head");
        ASensorManager *m = ASensorManager_getInstanceForPackage("com.stormwiwormpi.metulas");
        if (!m) return;
        const ASensor *s = ASensorManager_getDefaultSensor(m, 15);          // turning without the compass, which would make the view creep
        if (!s) s = ASensorManager_getDefaultSensor(m, 11);
        if (!s) { LOGI("no motion sensor: looking around works with a finger"); return; }
        ASensorEventQueue *q = ASensorManager_createEventQueue(m, ALooper_prepare(ALOOPER_PREPARE_ALLOW_NON_CALLBACKS), 1, nullptr, nullptr);
        bool on = false; Q4 before{0, 0, 0, 1}; int64_t beforeAt = 0;
        for (;;) {
            bool want; { std::lock_guard<std::recursive_mutex> lk(gMx); want = gWin; }
            if (want != on) { on = want; if (on) { ASensorEventQueue_enableSensor(q, s); ASensorEventQueue_setEventRate(q, s, std::max(ASensor_getMinDelay(s), 5000)); } else ASensorEventQueue_disableSensor(q, s); }
            ALooper_pollOnce(on ? 100 : 250, nullptr, nullptr, nullptr);
            ASensorEvent ev[8]; ssize_t n;
            while ((n = ASensorEventQueue_getEvents(q, ev, 8)) > 0) for (ssize_t i = 0; i < n; i++) {
                const float *d = ev[i].data;
                const float w2 = 1.f - d[0] * d[0] - d[1] * d[1] - d[2] * d[2];
                const Q4 r = qnorm({d[0], d[1], d[2], d[3] != 0.f ? d[3] : w2 > 0 ? sqrtf(w2) : 0.f});
                std::lock_guard<std::mutex> lk(gIn.mx);
                const float dt = (ev[i].timestamp - beforeAt) * 1e-9f;
                if (dt > .002f) {
                    if (dt < .1f) {
                        Q4 x = qmul(qconj(before), r); if (x.w < 0) x = {-x.x, -x.y, -x.z, -x.w};
                        const V3 v = v3(x.x, x.y, x.z); const float l = len(v);
                        const V3 now = l > 1e-7f ? mul(v, 2.f * atan2f(l, x.w) / (l * dt)) : v3(0, 0, 0);
                        gIn.spin = add(mul(gIn.spin, .6f), mul(now, .4f));
                    } else gIn.spin = v3(0, 0, 0);
                    before = r; beforeAt = ev[i].timestamp;
                }
                gIn.sensor = r; gIn.sensorAt = nowNs(); gIn.sensorOk = true;
                if (!gIn.zeroed) { gIn.zeroed = true; gIn.yaw0 = yawOf(sensorToXr(r, gIn.rot)); }
            }
        }
    }).detach(); });
}
