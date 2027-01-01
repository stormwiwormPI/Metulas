// Metulas OpenXR In-Game 3D Menu + Controller + Hands Compositor Shim (libopenxr_loader.so) v5
// Drop-in OpenXR 1.0 proxy injected into arm64-v8a & armeabi-v7a VR APKs by Metulas ApkOpenXrPatcher.
// Features:
//  - Strict Metulas-only cryptographic host lock (menu never opens & APK exits without Metulas)
//  - Seamless 2-second 3-loading-dot fade overlay when entering a game (menu openable even while loading!)
//  - Exact Metulas main.cpp layout (gUiSc=0.58, DOCK_OFS tilted -0.36 rad, KEY_OFS tilted -0.44 rad,
//    curved concentric cylinder windows in Full View / flat angled windows in Close View)
//  - Full Metulas window & menu dragging (drag Dock to move whole menu, drag any window, thumbstick push/pull,
//    window slot swapping, per-panel smooth alpha/pos/rot/scale animations)
//  - Exact Metulas controller haptics (hover, click, grab vibrations via xrApplyHapticFeedback)
//  - Full stereo 3D Metulas Controllers (all 6 Procrustes-aligned models) + VrShell 3D Hands (hand_poses.bin
//    + xrGetHandMeshFB real Quest hand mesh with 26-joint fallback + capacitive touches) + tapered laser & cursor
//  - Clean instant foreground Quit straight back into Metulas Home

#include <android/log.h>
#include <dlfcn.h>
#include <link.h>
#include <sys/resource.h>
#include <sys/system_properties.h>
#include <jni.h>
#include <pthread.h>
#include <unistd.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/socket.h>
#include <poll.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>

#include <EGL/egl.h>
#include <GLES3/gl3.h>

#include <atomic>
#include <memory>
#include <condition_variable>
#include <thread>
#include <mutex>
#include <string>
#include <vector>
#include <deque>
#include <unordered_map>
#include <algorithm>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES
#define XR_USE_GRAPHICS_API_VULKAN

#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include "fov_warp_spv.h"
// METULAS_RUNTIME: not packed into a game, but handed to the unchanged game by Android as "the headset" (PhoneVr.java). The menu then stands in front of
// the real VR system: libmetulas_xr.so, which lies next to this library.
#ifdef METULAS_RUNTIME
#include <openxr/openxr_loader_negotiation.h>
#include "../../phone_vr/cpp/menu_link.h"
static MenuLink gLink{};
static bool gPhone = false;
static PFN_xrGetInstanceProcAddr gRealAsk = nullptr;        // the real system's own function table
static std::atomic<XrInstance> gRealInst{XR_NULL_HANDLE};
#else
static constexpr bool gPhone = false;
#endif
// 7 = the v50 menu: the older layout with the cursor and movements of v57
// The first Quest showed its pause card at home. The menu now opens inside the game in every version; true brings the old way back.
static constexpr bool V1_GOES_HOME = false;
static inline bool feel57(int menuVer) { return menuVer == 1 || menuVer == 7; }

#define SLOGI(...) __android_log_print(ANDROID_LOG_INFO, "MetulasShim", __VA_ARGS__)
#define SLOGW(...) __android_log_print(ANDROID_LOG_WARN, "MetulasShim", __VA_ARGS__)
#define SLOGE(...) __android_log_print(ANDROID_LOG_ERROR, "MetulasShim", __VA_ARGS__)
#define SHIM_EXPORT __attribute__((visibility("default")))

static int64_t monotonicMs() {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t) ts.tv_sec * 1000LL + (int64_t) (ts.tv_nsec / 1000000LL);
}

static uint64_t computeAuthToken(uint64_t nonce) {
    uint64_t x = nonce ^ 0x5A3F91C7B2E48D19ULL;
    x ^= (x >> 33);
    x *= 0xff51afd7ed558ccdULL;
    x ^= (x >> 33);
    x *= 0xc4ceb9fe1a85ec53ULL;
    x ^= (x >> 33);
    return x;
}

// ---- Math helpers (exact main.cpp conventions) ----
struct V3 { float x, y, z; };
struct Q4 { float x, y, z, w; };
struct M4 { float m[16]; };

static inline V3 v3(float x, float y, float z) { return {x, y, z}; }
static inline V3 vadd(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
static inline V3 vsub(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static inline V3 vmul(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
static inline float vdot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline float vlen(V3 a) { return sqrtf(vdot(a, a)); }
static inline V3 vcross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static inline V3 vnorm(V3 a) { float l = vlen(a); return l > 1e-6f ? vmul(a, 1.f / l) : v3(0, 1, 0); }
static inline V3 vrot(Q4 q, V3 v) {
    V3 u = {q.x, q.y, q.z};
    V3 t = vmul(vcross(u, v), 2.0f);
    return vadd(vadd(v, vmul(t, q.w)), vcross(u, t));
}
static inline Q4 qmul(Q4 a, Q4 b) {
    return {
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z
    };
}
static inline Q4 qaxis(V3 ax, float rad) {
    float h = rad * 0.5f, s = sinf(h);
    return {ax.x * s, ax.y * s, ax.z * s, cosf(h)};
}
static inline Q4 qconj(Q4 q) { return {-q.x, -q.y, -q.z, q.w}; }
static inline Q4 qnlerp(Q4 a, Q4 b, float t) {
    float d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (d < 0.f) { b = {-b.x, -b.y, -b.z, -b.w}; }
    Q4 r = {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t};
    float l = sqrtf(r.x * r.x + r.y * r.y + r.z * r.z + r.w * r.w);
    return l > 1e-6f ? Q4{r.x / l, r.y / l, r.z / l, r.w / l} : Q4{0, 0, 0, 1};
}
static inline Q4 qLookAt(V3 fwd, V3 upHint) {
    V3 z = vnorm(vmul(fwd, -1.f)); // OpenXR -Z is forward
    V3 x = vcross(upHint, z);
    if (vlen(x) < 1e-4f) x = vcross(v3(0, 1, 0), z);
    if (vlen(x) < 1e-4f) x = v3(1, 0, 0);
    x = vnorm(x);
    V3 y = vnorm(vcross(z, x));
    float m00 = x.x, m01 = y.x, m02 = z.x;
    float m10 = x.y, m11 = y.y, m12 = z.y;
    float m20 = x.z, m21 = y.z, m22 = z.z;
    float tr = m00 + m11 + m22;
    Q4 q{0, 0, 0, 1};
    if (tr > 0.f) {
        float s = sqrtf(tr + 1.f) * 2.f;
        q = {(m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s, 0.25f * s};
    } else if (m00 > m11 && m00 > m22) {
        float s = sqrtf(1.f + m00 - m11 - m22) * 2.f;
        q = {0.25f * s, (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s};
    } else if (m11 > m22) {
        float s = sqrtf(1.f + m11 - m00 - m22) * 2.f;
        q = {(m01 + m10) / s, 0.25f * s, (m12 + m21) / s, (m02 - m20) / s};
    } else {
        float s = sqrtf(1.f + m22 - m00 - m11) * 2.f;
        q = {(m02 + m20) / s, (m12 + m21) / s, 0.25f * s, (m10 - m01) / s};
    }
    float l = sqrtf(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return l > 1e-6f ? Q4{q.x / l, q.y / l, q.z / l, q.w / l} : Q4{0, 0, 0, 1};
}
static inline M4 ident() { M4 r{}; r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.f; return r; }
static inline M4 mmul(const M4 &a, const M4 &b) {
    M4 r{};
    for (int c = 0; c < 4; c++)
        for (int row = 0; row < 4; row++)
            r.m[c * 4 + row] = a.m[row] * b.m[c * 4] + a.m[4 + row] * b.m[c * 4 + 1]
                             + a.m[8 + row] * b.m[c * 4 + 2] + a.m[12 + row] * b.m[c * 4 + 3];
    return r;
}
static inline M4 trs(V3 t, Q4 q, V3 s) {
    float x = q.x, y = q.y, z = q.z, w = q.w;
    M4 r{};
    r.m[0] = (1 - 2 * (y * y + z * z)) * s.x; r.m[1] = (2 * (x * y + z * w)) * s.x;     r.m[2] = (2 * (x * z - y * w)) * s.x;
    r.m[4] = (2 * (x * y - z * w)) * s.y;     r.m[5] = (1 - 2 * (x * x + z * z)) * s.y; r.m[6] = (2 * (y * z + x * w)) * s.y;
    r.m[8] = (2 * (x * z + y * w)) * s.z;     r.m[9] = (2 * (y * z - x * w)) * s.z;     r.m[10] = (1 - 2 * (x * x + y * y)) * s.z;
    r.m[12] = t.x; r.m[13] = t.y; r.m[14] = t.z; r.m[15] = 1.f;
    return r;
}
static inline M4 viewFromPose(V3 p, Q4 q) {
    Q4 iq = qconj(q);
    V3 it = vrot(iq, vmul(p, -1.f));
    return trs(it, iq, v3(1, 1, 1));
}
static inline M4 projFov(XrFovf f, float zn, float zf) {
    float l = tanf(f.angleLeft), r = tanf(f.angleRight), u = tanf(f.angleUp), d = tanf(f.angleDown);
    M4 m{};
    m.m[0] = 2.f / (r - l); m.m[5] = 2.f / (u - d);
    m.m[8] = (r + l) / (r - l); m.m[9] = (u + d) / (u - d);
    m.m[10] = -(zf + zn) / (zf - zn); m.m[11] = -1.f;
    m.m[14] = -2.f * zf * zn / (zf - zn);
    return m;
}
template<typename T> static inline T rd(const uint8_t *&p) { T v; memcpy(&v, p, sizeof(T)); p += sizeof(T); return v; }

// ---- Original loader dynamic dispatch ----
static void *gRealLib = nullptr;
static std::mutex gInitMtx;
static JavaVM *gVm = nullptr;
static jobject gAppCtx = nullptr;

static bool gTestScale = false;                // test builds: world scale and field of view come from a system property
static bool gGameWalls = false;                // the game runs inside Metulas and has no boundary but ours (walls.h)
static constexpr int WALL_W = 512, WALL_H = 768;
static void wallsStart();

/** Which extensions a process may use, Meta's runtime reads from the manifest of the package that the activity names. In a game inside Metulas that is Metulas'. */
struct AsMetulas {
    JNIEnv *env = nullptr; bool attached = false; jclass cls = nullptr; jfieldID f = nullptr;
    AsMetulas() {
        if (!gVm || !gAppCtx || !getenv("METULAS_GAME_XR")) return;
        if (gVm->GetEnv((void **) &env, JNI_VERSION_1_6) != JNI_OK) attached = gVm->AttachCurrentThread(&env, nullptr) == JNI_OK;
        if (!env || env->PushLocalFrame(16) < 0) { env = nullptr; return; }
        jobject c = gAppCtx;
        for (int i = 0; i < 8 && c && !f; i++) {                // activity or application -> its base: GameHost.Ctx
            jclass k = env->GetObjectClass(c);
            f = env->GetStaticFieldID(k, "asMetulas", "I");
            if (env->ExceptionCheck()) env->ExceptionClear();
            if (f) { cls = k; break; }
            jclass w = env->FindClass("android/content/ContextWrapper");
            c = w && env->IsInstanceOf(c, w) ? env->CallObjectMethod(c, env->GetMethodID(w, "getBaseContext", "()Landroid/content/Context;")) : nullptr;
            if (env->ExceptionCheck()) env->ExceptionClear();
        }
        if (f) env->SetStaticIntField(cls, f, (jint) gettid());
    }
    ~AsMetulas() {
        if (!env) return;
        if (f) env->SetStaticIntField(cls, f, 0);
        env->PopLocalFrame(nullptr);
        if (attached) gVm->DetachCurrentThread();
    }
};

#ifdef METULAS_RUNTIME
/** On a headset: the library of its VR system, as the loader in a game would find it. Games that have the loader inside a library of their own come here that way (PhoneVr.java). */
static std::string headsetRuntime() {
    if (!getenv("METULAS_GAME_XR")) return "";              // a phone
    for (const char *f : {"/odm/etc/openxr/1/active_runtime.aarch64.json", "/vendor/etc/openxr/1/active_runtime.aarch64.json", "/system/etc/openxr/1/active_runtime.aarch64.json",
                          "/odm/etc/openxr/1/active_runtime.json", "/vendor/etc/openxr/1/active_runtime.json", "/system/etc/openxr/1/active_runtime.json"}) {
        FILE *in = fopen(f, "r");
        if (!in) continue;
        char b[2048]; const size_t n = fread(b, 1, sizeof b - 1, in); fclose(in); b[n] = 0;
        const char *k = strstr(b, "\"library_path\""), *q = k ? strchr(k + 14, '"') : nullptr, *e = q ? strchr(q + 1, '"') : nullptr;
        if (e) return std::string(q + 1, e);
    }
    return "";
}
#endif

/** The menu stands in front of the game's loader. When that one asks Metulas for the headset now, it must not get the menu a second time (PhoneVr.java). */
static void inFront() {
#ifndef METULAS_RUNTIME
    static const int once = setenv("METULAS_GAME_ASKS", "1", 1); (void) once;
#endif
}

static void ensureRealLib() {
    if (gRealLib) return;
    std::lock_guard<std::mutex> lk(gInitMtx);
    if (gRealLib) return;
#ifdef METULAS_RUNTIME
    Dl_info me{};
    if (dladdr((const void *) &ensureRealLib, &me) && me.dli_fname) {
        std::string p = me.dli_fname;
        p = p.substr(0, p.rfind('/') + 1) + "libmetulas_xr.so";
        const std::string own = headsetRuntime();
        if (!own.empty()) p = own;
        gRealLib = dlopen(p.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!gRealLib) SLOGE("%s", dlerror());
        else if (!own.empty()) { SLOGI("the headset's VR system: %s", p.c_str()); wallsStart(); }
    }
    return;
#endif
    if (const char *own = getenv("METULAS_GAME_XR")) {         // GameHost has put the game's own loader there
        gRealLib = dlopen(own, RTLD_NOW | RTLD_LOCAL);
        if (gRealLib) { SLOGI("the game's own loader: %s", own); wallsStart(); return; }
        SLOGW("not %s: %s", own, dlerror());
    }
#if defined(__aarch64__)
    const char *cands[] = {
        "libopenxr_real19.so",
        "libopenxr_realforwarder.oculus.so",
        "/vendor/lib64/libopenxr_loader.so",
        "/system/lib64/libopenxr_loader.so",
        "/system_ext/lib64/libopenxr_loader.so",
        "/product/lib64/libopenxr_loader.so",
        "/vendor/lib64/libopenxr_oculus.so",
        "libopenxr_oculus.so"
    };
#else
    const char *cands[] = {
        "libopenxr_real19.so",
        "libopenxr_realforwarder.oculus.so",
        "/vendor/lib/libopenxr_loader.so",
        "/system/lib/libopenxr_loader.so",
        "/system_ext/lib/libopenxr_loader.so",
        "/product/lib/libopenxr_loader.so",
        "/vendor/lib/libopenxr_oculus.so",
        "libopenxr_oculus.so"
    };
#endif
    for (const char *path : cands) {
        gRealLib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
        if (gRealLib) {
            SLOGI("Loaded original OpenXR loader: %s", path);
            return;
        }
    }
    SLOGE("Failed to dlopen any underlying OpenXR loader: %s", dlerror());
}

template<typename Fn>
static Fn realSym(const char *name) {
    ensureRealLib();
    if (!gRealLib) return nullptr;
#ifdef METULAS_RUNTIME
    if (gRealAsk) {         // a VR system gives its functions through its table, not by name
        if (!strcmp(name, "xrGetInstanceProcAddr")) return reinterpret_cast<Fn>(gRealAsk);
        PFN_xrVoidFunction f = nullptr;
        if (XR_SUCCEEDED(gRealAsk(gRealInst.load(), name, &f)) && f) return reinterpret_cast<Fn>(f);
    }
#endif
    return reinterpret_cast<Fn>(dlsym(gRealLib, name));
}

// ---- Android JNI helpers ----
static void jniStartPackage(const char *targetPkg, bool finishSelf) {
    if (!gVm || !gAppCtx) return;
    JNIEnv *env = nullptr;
    bool attached = false;
    if (gVm->GetEnv((void **) &env, JNI_VERSION_1_6) != JNI_OK) {
        if (gVm->AttachCurrentThread(&env, nullptr) != JNI_OK) return;
        attached = true;
    }
    if (env) {
        jclass ctxCls = env->GetObjectClass(gAppCtx);
        if (ctxCls) {
            jmethodID mGetPkg = env->GetMethodID(ctxCls, "getPackageName", "()Ljava/lang/String;");
            jmethodID mGetPm = env->GetMethodID(ctxCls, "getPackageManager", "()Landroid/content/pm/PackageManager;");
            jmethodID mStartAct = env->GetMethodID(ctxCls, "startActivity", "(Landroid/content/Intent;)V");
            if (targetPkg && mGetPm && mStartAct) {
                jstring pkg = (!strcmp(targetPkg, "@self") && mGetPkg)
                        ? (jstring) env->CallObjectMethod(gAppCtx, mGetPkg)
                        : env->NewStringUTF(targetPkg);
                jobject pm = env->CallObjectMethod(gAppCtx, mGetPm);
                if (pkg && pm) {
                    jclass pmCls = env->GetObjectClass(pm);
                    jmethodID mLaunch = pmCls ? env->GetMethodID(pmCls, "getLaunchIntentForPackage", "(Ljava/lang/String;)Landroid/content/Intent;") : nullptr;
                    jobject intent = mLaunch ? env->CallObjectMethod(pm, mLaunch, pkg) : nullptr;
                    if (intent) {
                        jclass intCls = env->GetObjectClass(intent);
                        jmethodID mAddFlags = intCls ? env->GetMethodID(intCls, "addFlags", "(I)Landroid/content/Intent;") : nullptr;
                        if (mAddFlags) {
                            jint flags = 0x10000000 | 0x00020000 | 0x20000000 | 0x00010000;
                            env->CallObjectMethod(intent, mAddFlags, flags);
                        }
                        env->CallVoidMethod(gAppCtx, mStartAct, intent);
                        if (env->ExceptionCheck()) env->ExceptionClear();
                        if (intCls) env->DeleteLocalRef(intCls);
                        env->DeleteLocalRef(intent);
                    }
                    if (pmCls) env->DeleteLocalRef(pmCls);
                }
                if (pkg) env->DeleteLocalRef(pkg);
                if (pm) env->DeleteLocalRef(pm);
            }
            if (finishSelf) {
                jmethodID mFinish = env->GetMethodID(ctxCls, "finishAndRemoveTask", "()V");
                if (env->ExceptionCheck()) { env->ExceptionClear(); mFinish = nullptr; }
                if (!mFinish) {
                    mFinish = env->GetMethodID(ctxCls, "finish", "()V");
                    if (env->ExceptionCheck()) { env->ExceptionClear(); mFinish = nullptr; }
                }
                if (mFinish) {
                    env->CallVoidMethod(gAppCtx, mFinish);
                    if (env->ExceptionCheck()) env->ExceptionClear();
                }
            }
            env->DeleteLocalRef(ctxCls);
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
    }
    if (attached) gVm->DetachCurrentThread();
}

/** Starts the app that was chosen in the menu. The game does it when Metulas, which lies in the background, may not. */
static void jniStartUri(const std::string &uri) {
    JNIEnv *env = nullptr; bool attached = false;
    if (!gVm || !gAppCtx) return;
    if (gVm->GetEnv((void **) &env, JNI_VERSION_1_6) != JNI_OK) { if (gVm->AttachCurrentThread(&env, nullptr) != JNI_OK) return; attached = true; }
    if (env->PushLocalFrame(8) == 0) {
        jclass ic = env->FindClass("android/content/Intent");
        jmethodID parse = ic ? env->GetStaticMethodID(ic, "parseUri", "(Ljava/lang/String;I)Landroid/content/Intent;") : nullptr;
        jobject in = parse ? env->CallStaticObjectMethod(ic, parse, env->NewStringUTF(uri.c_str()), 1) : nullptr;
        jmethodID go = env->ExceptionCheck() ? nullptr : env->GetMethodID(env->GetObjectClass(gAppCtx), "startActivity", "(Landroid/content/Intent;)V");
        if (in && go) env->CallVoidMethod(gAppCtx, go, in);
        if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); }
        env->PopLocalFrame(nullptr);
    }
    if (attached) gVm->DetachCurrentThread();
}

static void *dismissQuestBarThread(void *) {
    usleep(45000);
    if (const char *self = getenv("METULAS_GAME_SELF")) jniStartUri(self); else jniStartPackage("@self", false);
    return nullptr;
}
static void triggerDismissQuestBarAsync() { pthread_t t = 0; if (pthread_create(&t, nullptr, dismissQuestBarThread, nullptr) == 0) pthread_detach(t); }

static void *quitToMetulasThread(void *) {
    SLOGI("Clean foreground Quit -> returning to Metulas Home");
    jniStartPackage("com.stormwiwormpi.metulas", true);
    usleep(180000);
    _exit(0);
    return nullptr;
}
static void triggerCleanQuitAsync() { pthread_t t = 0; if (pthread_create(&t, nullptr, quitToMetulasThread, nullptr) == 0) pthread_detach(t); }

static void *v1ReturnToHomeThread(void *) {
    SLOGI("v1 mode -> Pausing game & returning straight to Metulas Home environment");
    jniStartPackage("com.stormwiwormpi.metulas", false);
    return nullptr;
}
static void triggerV1ReturnToHomeAsync() { pthread_t t = 0; if (pthread_create(&t, nullptr, v1ReturnToHomeThread, nullptr) == 0) pthread_detach(t); }

// ---- Vulkan dynamic uploader ----
struct VkFns {
    bool ready = false;
    VkInstance inst = VK_NULL_HANDLE;
    VkPhysicalDevice phys = VK_NULL_HANDLE;
    VkDevice dev = VK_NULL_HANDLE;
    uint32_t qFam = 0, qIdx = 0;
    VkQueue queue = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkBuffer stageBuf = VK_NULL_HANDLE;
    VkDeviceMemory stageMem = VK_NULL_HANDLE;
    VkDeviceSize stageCap = 0;
    void *stagePtr = nullptr;

    PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties = nullptr;
    PFN_vkGetDeviceQueue GetDeviceQueue = nullptr;
    PFN_vkCreateCommandPool CreateCommandPool = nullptr;
    PFN_vkAllocateCommandBuffers AllocateCommandBuffers = nullptr;
    PFN_vkCreateFence CreateFence = nullptr;
    PFN_vkResetFences ResetFences = nullptr;
    PFN_vkWaitForFences WaitForFences = nullptr;
    PFN_vkCreateBuffer CreateBuffer = nullptr;
    PFN_vkGetBufferMemoryRequirements GetBufferMemoryRequirements = nullptr;
    PFN_vkAllocateMemory AllocateMemory = nullptr;
    PFN_vkBindBufferMemory BindBufferMemory = nullptr;
    PFN_vkMapMemory MapMemory = nullptr;
    PFN_vkBeginCommandBuffer BeginCommandBuffer = nullptr;
    PFN_vkEndCommandBuffer EndCommandBuffer = nullptr;
    PFN_vkResetCommandBuffer ResetCommandBuffer = nullptr;
    PFN_vkCmdPipelineBarrier CmdPipelineBarrier = nullptr;
    PFN_vkCmdCopyBufferToImage CmdCopyBufferToImage = nullptr;
    PFN_vkQueueSubmit QueueSubmit = nullptr;
};

// ---- Exact Shell.java / main.cpp panel constants ----
enum GfxApi { GFX_NONE = 0, GFX_GLES = 1, GFX_VULKAN = 2 };
enum { P_BOOT = 0, P_DOCK = 1, P_MAIN = 2, P_KEY = 3, P_LEFT = 4, P_RIGHT = 5, P_TOAST = 6, NP = 7 };

static constexpr float CURV_R_NORM = 1.28f;
static constexpr float CURV_HALF_ANG = 0.5f / CURV_R_NORM;
static constexpr float NEAR_K = 1.22f;
static constexpr V3 DOCK_OFS = {0.f, -0.49f, -1.12f * NEAR_K};
static constexpr V3 KEY_OFS  = {0.f, -0.39f, -0.82f * NEAR_K};
static constexpr float KEY_REL_SC = 0.78f;

struct Home { V3 pos; Q4 rot; float scale; };
struct CustomPose { bool active = false; V3 relPos{}; Q4 relRot{0, 0, 0, 1}; float relScale = 1.f; };

struct ShimPanel {
    int wpx = 0, hpx = 0;
    float wm = 1.f, hm = 1.f;
    float uw = 0.f, uh = 0.f;
    V3 pos{}, tpos{};
    Q4 rot{0, 0, 0, 1}, trot{0, 0, 0, 1};
    float scale = 0.58f, tscale = 0.58f;
    float alpha = 0.f;
    float targetAlpha = 0.f;
    XrSwapchain sc = XR_NULL_HANDLE;
    std::vector<uint32_t> glImgs;
    std::vector<VkImage> vkImgs;
    std::vector<uint8_t> cpuBuf;
    bool hasData = false;
    bool dirty = false;
    uint32_t seq = 0;                    // grows with every change, for photos of the menu
    bool imgInit[8] = {false};
    int dirtyY0[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    int dirtyY1[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
    std::mutex mtx;
};

// ---- 3D Controller + 3D Hands + Laser Stereo Overlay Renderer ----
static const int OV_EYE_SZ = 640;

struct CtrlGpuMesh { GLuint vao = 0, vbo = 0, ibo = 0; int count = 0; };
struct JointPose { V3 p; Q4 q; };
enum { HP_DEFAULT, HP_TRIGGER_REST, HP_TRIGGER_PULL, HP_POINT, HP_GRIP_REST, HP_GRIP_PULL, HP_THUMB_REST, HP_THUMB_UP,
       HP_B1_REST, HP_B1_PRESS, HP_B2_REST, HP_B2_PRESS, HP_B12_REST, HP_B12_PRESS, HP_B3_PRESS,
       HP_JOY_C, HP_JOY_N, HP_COUNT = HP_JOY_N + 8 };

struct HandMeshGpu {
    GLuint vao = 0, vbo = 0, ibo = 0;
    int count = 0;
    M4 invBind[XR_HAND_JOINT_COUNT_EXT];
    V3 fadeDir{0, 0, -1};
    float fadeStart = 0.03f;
    bool ok = false;
};

struct HandState {
    bool aimValid = false, gripValid = false, isBareHand = false;
    V3 aimPos{}, gripPos{};
    Q4 aimRot{0, 0, 0, 1}, gripRot{0, 0, 0, 1};
    float trigger = 0, squeeze = 0, thumbX = 0, thumbY = 0;
    float press[7] = {0}; // 1 A/X, 2 B/Y, 3 menu, 4 stick, 5 trigger, 6 grip
    float touch[5] = {0}; // 0 A/X, 1 B/Y, 2 stick, 3 trigger, 4 thumbrest
};

static struct {
    bool inited = false;
    bool usePbuffer = false;
    EGLDisplay eglDpy = EGL_NO_DISPLAY;
    EGLContext eglCtx = EGL_NO_CONTEXT;
    EGLSurface eglSurf = EGL_NO_SURFACE;
    GLuint fbo = 0, depthRb = 0, pbufColorTex = 0;

    GLuint progCtrl = 0, progShape = 0, progHand = 0;
    GLint uCtVP = -1, uCtModel = -1, uCtPart = -1, uCtTex = -1, uCtEye = -1, uCtTint = -1, uCtMat = -1, uCtAlpha = -1;
    GLint uShVP = -1, uShModel = -1, uShAlpha = -1, uShMode = -1;
    GLint uHaVP = -1, uHaJ = -1, uHaEye = -1, uHaAlpha = -1, uHaPass = -1, uHaInflate = -1, uHaFade = -1, uHaPinch = -1;
    GLint uHaTop = -1, uHaBottom = -1, uHaOpacity = -1, uHaOutline = -1;
    GLuint dynVao = 0, dynVbo = 0;

    std::mutex ctrlMtx;
    bool ctrlPending = false;
    int ctrlIdx = 0;
    std::vector<uint8_t> pendingBin;
    int pendingTw = 0, pendingTh = 0;
    std::vector<uint8_t> pendingTexL, pendingTexR;

    bool ctrlReady = false;
    int loadedCtrlIdx = 0;
    CtrlGpuMesh mesh[2];
    V3 pivot[2][7];
    GLuint tex[2] = {0, 0};

    // 3D Hands on controllers + live bare tracked translucent hands!
    HandMeshGpu handMesh[2];
    XrHandTrackerEXT handTracker[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
    PFN_xrLocateHandJointsEXT fnLocateHands = nullptr;
    M4 bareSkin[2][XR_HAND_JOINT_COUNT_EXT];
    bool bareHandActive[2] = {false, false};
    JointPose handPoses[2][HP_COUNT][XR_HAND_JOINT_COUNT_EXT];
    JointPose curHandPose[2][XR_HAND_JOINT_COUNT_EXT];
    bool handPosesLoaded = false;
    bool handPoseInit[2] = {false, false};
    float trigTouchSm[2] = {0, 0};

    bool ovScReady = false;
    XrSwapchain ovSc[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
    std::vector<uint32_t> ovGlImgs[2];
    std::vector<VkImage> ovVkImgs[2];
    std::vector<uint8_t> readBuf;

    // 2-second 3-loading-dots overlay swapchain (384x160 quad + black backdrop)
    XrSwapchain loadSc = XR_NULL_HANDLE;
    std::vector<uint32_t> loadGlImgs;
    std::vector<VkImage> loadVkImgs;
    XrSwapchain blackSc = XR_NULL_HANDLE, wallSc = XR_NULL_HANDLE;
    std::vector<uint32_t> blackGlImgs, wallGlImgs;
    std::vector<VkImage> blackVkImgs, wallVkImgs;
    bool blackUploaded = false, wallUploaded = false;
} R3D;

// ---- Universal Bare-Hand Virtual Controller Emulation (put controllers on the floor & play ANY patched game!) ----
enum GameActRole : uint8_t {
    GAR_NONE = 0, GAR_GRIP, GAR_AIM, GAR_TRIG_F, GAR_TRIG_B,
    GAR_SQZ_F, GAR_SQZ_B, GAR_BTN1, GAR_BTN2, GAR_STICK_V2, GAR_STICK_X, GAR_STICK_Y, GAR_STICK_CLK, GAR_MENU, GAR_TRIG_TOUCH, GAR_THUMB_TOUCH
};
struct GameActBind { GameActRole role = GAR_NONE; int hand = -1; /* 0=L, 1=R, 2=BOTH */ XrPath boundPath[2] = {XR_NULL_PATH, XR_NULL_PATH}; };
struct GameSpaceInfo { XrAction action = XR_NULL_HANDLE; int subHand = -1; bool isDetached = false; XrPosef poseInAct{{0,0,0,1},{0,0,0}}; };
struct BareHandState {
    bool active = false;
    int64_t lastSeenMs = 0;
    V3 gripPos{}, aimPos{}, prevGripPos{}, linVel{};
    bool hasPrevPos = false;
    Q4 palmRot{0, 0, 0, 1}, gripRot{0, 0, 0, 1}, aimRot{0, 0, 0, 1};
    float trigger = 0.f, pinchStrict = 0.f, squeeze = 0.f;
    bool btn1 = false, btn2 = false, pinkyPinch = false, thumbTouch = false;
    V3 stickOrigin{};
    bool stickOrigValid = false;
    float stickX = 0.f, stickY = 0.f;
};

// ---- Main Shim State ----
static struct {
    XrInstance inst = XR_NULL_HANDLE;
    XrSession sess = XR_NULL_HANDLE;
    GfxApi gfx = GFX_NONE;
    VkFns vk;
    bool extCylinder = false, extSurface = false, extLayerFine = false;
    bool extColorScale = false;
    bool extHandTrack = false;
    bool extHandMesh = false;
    bool extPassthrough = false;
    bool extRefreshRate = false;
    bool extPerfSettings = false;

    XrSpace localSpace = XR_NULL_HANDLE;
    XrSpace viewSpace = XR_NULL_HANDLE;

    XrActionSet toggleSet = XR_NULL_HANDLE;
    XrActionSet uiSet = XR_NULL_HANDLE;
    XrAction aMenu = XR_NULL_HANDLE;
    XrAction aAim[2] = {}, aGrip[2] = {};
    XrAction aTrig[2] = {}, aSqueeze[2] = {}, aStickX[2] = {}, aStickY[2] = {}, aStickClk[2] = {};
    XrAction aBtn1[2] = {}, aBtn2[2] = {};
    XrAction aTouch[2][5] = {};
    XrAction aHaptic[2] = {};
    XrSpace sAim[2] = {}, sGrip[2] = {};
    HandState hands[2];
    bool touchSuggested = false;
    bool actionsAttached = false;

    XrSessionState sessionState = XR_SESSION_STATE_UNKNOWN;
    int64_t focusedSinceMs = 0;
    int64_t lastMetaToggleMs = 0;
    std::atomic<int64_t> lastLocalMs{0};     // the menu was opened or closed here, in the game: what Metulas sends just after that may still be older
    std::atomic<int64_t> lastSyncMs{0};      // the game asked for its buttons itself
    std::atomic<bool> leaving{false};        // the game is closing its session: then nobody pressed the Meta button
    int64_t firstFrameMs = 0;
    int64_t lastEndFrameMs = 0;
    float steadyRenderMs = 0.f;
    float loadDoneAtSec = -1.f;

    // Strict Metulas-only host lock
    std::atomic<bool> authVerified{false};
    uint64_t authNonce = 0;

    // UI Anchor & exact main.cpp layout/drag state
    std::atomic<bool> menuOpen{false};
    float menuAnim = 0.f;
    int64_t lastFrameMs = 0;
    bool prevMenuDown = false;
    bool prevBackDown = false;
    bool uiValid = false;
    V3 uiHead{};
    Q4 uiRot{0, 0, 0, 1};
    float uiSc = 0.58f;
    bool fullView = false;
    int menuVer = 0;
    float hapticsScale = 1.f;
    std::atomic<float> worldScale{1.f};
    std::atomic<float> wsLive{1.f}, hoLive{0.f};   // eased values actually applied; they only change between frames
    std::atomic<float> fovScale{1.f};
    int64_t openedAtMs = 0;                    // for the log: how long until the menu can be seen
    std::atomic<bool> navOn{false};             // the stick walks through the menu: no laser
    std::atomic<float> resScale{1.f};
    std::atomic<bool> nightDisplay{false};
    std::atomic<int> colorFilter{0};
    std::atomic<int> capEye{0};
    std::atomic<int> videoFlags{0};
    std::atomic<float> refreshHz{0.f};
    std::atomic<int> recenterSeq{0};
    std::atomic<float> heightOfs{0.f};
    std::atomic<float> brightnessDim{1.f};
    float appliedRefreshHz = 0.f;
    int appliedVideoFlags = -1;
    int appliedRecenterSeq = 0;
    XrFovf realEyeFov[2] = {};
    bool hasRealEyeFov = false;
    float lastFovC = 0.f, lastFovAx0 = 0.85f, lastFovKx = 0.f, lastFovPx = 3.f;
    float lastFovAy0 = 0.85f, lastFovKy = 0.f, lastFovPy = 3.f;
    XrFovf lastGameFov[2] = {};
    float lastFovScale = 1.f;

    // Universal bare-hand tracking -> game controller emulation state
    std::mutex bareMtx;
    BareHandState bare[2];
    XrTime lastBareTime = 0;
    int64_t lastBareMs = 0;
    float menuGestureHold = 0.f;
    bool menuGestureLatched = false;
    XrPath pathLeftHand = XR_NULL_PATH, pathRightHand = XR_NULL_PATH, pathTouchProf = XR_NULL_PATH;
    XrPath pathDetachedLeft = XR_NULL_PATH, pathDetachedRight = XR_NULL_PATH;
    XrPath lastCtrlProf[2] = {XR_NULL_PATH, XR_NULL_PATH};
    XrPath suggestedCtrlProf = XR_NULL_PATH;
    std::atomic<bool> profChangedPending{false};
    bool loggedBareLocate[2] = {false, false};
    bool loggedProfAny = false;
    bool loggedProfOverride[2] = {false, false};
    bool loggedSuppressHt = false;
    bool loggedBareAct = false;
    int64_t lastDiagLogMs = 0;
    std::mutex gameBindMtx;
    std::unordered_map<XrAction, GameActBind> gameActs;
    std::unordered_map<XrSpace, GameSpaceInfo> gameSpaces;
    std::unordered_map<uint64_t, float> prevActFloat;
    std::unordered_map<uint64_t, uint8_t> prevActBool;

    ShimPanel panels[NP];
    Home homes[NP];
    CustomPose custom[NP];
    float solid[NP][16] = {{0}};

    // Drag & swap state (exact main.cpp!)
    int dragPanel = -1;
    int swapTarget = -1;
    int smPanel = -1;
    float dragDist = 1.f;
    float dragScaleRatio = 1.f;
    V3 smTarget{};
    V3 dragLocalU{};
    Home dragOrig{}, swapPose{};
    std::atomic<int> pendingFeedbackPr{0};

    // Laser & smooth cursor
    int activeHand = 1;
    bool laserShow = false;
    bool laserHit = false;
    bool laserActive = false;
    float laserTrigger = 0.f;
    V3 laserA{}, laserB{};
    V3 smoothDotPos{};
    bool smoothDotInit = false;
    float dotAlpha = 0.f;
    int lastCurPanel = -2;

    bool swapchainsReady = false;
    int64_t swapFmt = 0;

    // IPC & in-game capture (Photo / Video / Screen Share)
    std::atomic<bool> ipcRunning{false};
    std::atomic<bool> ipcConnected{false};
    std::atomic<int> capFlags{0}; // bit0=share, bit1=record
    std::atomic<bool> photoPending{false};
    std::atomic<bool> v1PauseShotPending{false};
    std::atomic<bool> v1ReturnSent{false};
    int sockFd = -1;
    std::mutex sendMtx;
    pthread_t ipcThread = 0;
    XrTime lastDisplayTime = 0;
    XrTime lastPolledTime = 0;
} S;

// ---- Tracked game swapchains + async GLES eye capture (Photo / Video / Screen Share) ----
struct GameScInfo {
    uint32_t w = 0, h = 0, arraySize = 1, sampleCount = 1;
    int64_t format = 0;
    std::vector<uint32_t> glImgs;
    std::vector<VkImage> vkImgs;
    uint32_t lastAcqIdx = 0, lastRelIdx = 0;
    bool hasRel = false;
};
static std::mutex gScMtx;
static std::unordered_map<uint64_t, GameScInfo> gGameScs;

#include "cap_menu.h"
/** Where the menu stood when the game's picture was taken. */
struct CapSnap { CapView view; std::vector<CapLayer> layers; CapView eye; bool on = false; };
static struct {
    // the controllers and the laser of this frame, for the eye that is photographed
    int wantEye = -1; bool wantNow = false, eyeNow = false, eyeIn[2] = {false, false}; CapView eyeView; std::vector<uint8_t> eyeBuf; GLuint eyePbo[2] = {0, 0};
    CapSnap snap[2]; GLuint smp = 0; GLint uLayArr = -1;
    bool inited = false;
    GLuint fbo = 0, vao = 0, prog2D = 0, progArr = 0;
    bool raw = false; GLint uEnc2D = -1, uEncArr = -1;
    GLint uRect2D = -1, uTex2D = -1, uRectArr = -1, uTexArr = -1;
    GLuint streamTex = 0, photoTex = 0;
    int streamW = 0, streamH = 0;
    GLuint pbo[2] = {0, 0};
    int pboIdx = 0;
    bool pboPrimed = false;
    int pboMask = 0;
    int64_t lastStreamMs = 0;
    int64_t lastV1CacheMs = 0;
    std::mutex v1CacheMtx;
    std::vector<uint8_t> v1CachePkt; // silent rolling 640x360 gameplay frame for 0ms v1 pause fallback
    std::vector<uint8_t> pktBuf;
    // Vulkan eye capture (Photo 1280x720 + 30FPS Video/Share 640x360 + v1 pause shot!)
    bool vkCapFnsLoaded = false;
    VkImage vkBlitImg = VK_NULL_HANDLE;
    VkDeviceMemory vkBlitMem = VK_NULL_HANDLE;
    uint32_t vkBlitW = 0, vkBlitH = 0;
    VkFormat vkBlitFmt = VK_FORMAT_UNDEFINED;
    PFN_vkCreateImage CreateImage = nullptr;
    PFN_vkDestroyImage DestroyImage = nullptr;
    PFN_vkGetImageMemoryRequirements GetImageMemoryRequirements = nullptr;
    PFN_vkBindImageMemory BindImageMemory = nullptr;
    PFN_vkFreeMemory FreeMemory = nullptr;
    PFN_vkCmdBlitImage CmdBlitImage = nullptr;
    PFN_vkCmdCopyImageToBuffer CmdCopyImageToBuffer = nullptr;
} gCap;

// ---- Exact main.cpp layout helpers ----
static inline void setPose(ShimPanel &p, Home h) { p.pos = h.pos; p.rot = h.rot; p.scale = h.scale; }
static inline void setTarget(ShimPanel &p, Home h) { p.tpos = h.pos; p.trot = h.rot; p.tscale = h.scale; }

static void initPanelSpecs() {
    static const int PW[NP] = {1024, 1440, 1920, 1280, 1920, 1920, 960};
    static const int PH[NP] = {1024, 420,  1280, 624,  1280, 1280, 176};
    static const float PWM[NP] = {0.9f, 1.2f, 1.6f, 0.92f, 1.6f, 1.6f, 0.62f};
    for (int i = 0; i < NP; i++) {
        ShimPanel &p = S.panels[i];
        std::lock_guard<std::mutex> lk(p.mtx);
        p.wpx = PW[i]; p.hpx = PH[i];
        p.wm = PWM[i]; p.hm = PWM[i] * (float) PH[i] / (float) PW[i];
        if (p.uw <= 0) p.uw = (i == P_MAIN || i == P_LEFT || i == P_RIGHT) ? 1536.f : (float) PW[i];
        if (p.uh <= 0) p.uh = (i == P_MAIN || i == P_LEFT || i == P_RIGHT) ? 1056.f : (float) PH[i];
    }
}

static Home resolveCustom(int p) {
    const CustomPose &cp = S.custom[p];
    return {vadd(S.uiHead, vrot(S.uiRot, vmul(cp.relPos, S.uiSc))), qmul(S.uiRot, cp.relRot), cp.relScale * S.uiSc};
}

static void saveCustomPose(int p, Home h) {
    S.custom[p].active = true;
    S.custom[p].relPos = vmul(vrot(qconj(S.uiRot), vsub(h.pos, S.uiHead)), 1.f / std::max(0.1f, S.uiSc));
    S.custom[p].relRot = qmul(qconj(S.uiRot), h.rot);
    S.custom[p].relScale = h.scale / std::max(0.1f, S.uiSc);
}

// The layout below is the one of Metulas itself (main.cpp: updateWindowHomes, layoutUi), so the menu looks the same in a game as at home.
static float slotRelShim(int p) { const ShimPanel &P = S.panels[p]; return S.solid[p][10] <= S.solid[p][8] && P.uw >= 1900.f && fabsf(P.uh - 1080.f) < 4.f ? 1.05f : 1.f; }
/** Middle of the window's card: windows with and without a bar below them stand at the same height. */
static float winYShim(int p, float curScale, float cardCenterY) {
    const ShimPanel &P = S.panels[p];
    if (S.solid[p][6] <= S.solid[p][4]) return cardCenterY;
    const bool deep = P.uh - S.solid[p][3] > 76.f;
    const float barPx = S.menuVer == 1 ? (deep ? 96.f : 64.f) : (deep ? 160.f : 64.f);
    return cardCenterY - (barPx * 0.5f / (float) std::max(1, P.hpx)) * P.hm * curScale;
}
struct WinLay { float scale, dist, y; };
static WinLay winLayShim() {
    const bool fv = S.fullView, stUi = S.menuVer == 6, r2 = S.menuVer == 5, v1 = S.menuVer == 3 || S.menuVer == 4, v57 = S.menuVer == 1;
    return {stUi ? 1.04f : r2 ? 1.02f : v1 ? 1.04f : (v57 ? (fv ? 1.14f : 0.68f) : (fv ? 0.96f : 0.84f)),
            (stUi ? 1.48f : r2 ? 1.48f : v1 ? 1.38f : (v57 ? (fv ? 1.80f : 0.88f) : (fv ? 1.50f : 1.18f))) * NEAR_K,
            stUi ? 0.11f : r2 ? -0.01f : v1 ? 0.04f : (v57 ? (fv ? 0.06f : -0.04f) : (fv ? 0.04f : 0.02f))};
}

static V3 dockOfsShim() {
    if (S.menuVer == 5) return v3(0.f, -0.49f, -0.78f * NEAR_K);
    if (S.menuVer == 6) return v3(0.f, -0.47f, -1.36f * NEAR_K);
    if (S.menuVer == 3 || S.menuVer == 4) return v3(0.f, -0.46f, -1.08f * NEAR_K);
    if (S.menuVer != 1) return DOCK_OFS;
    if (S.fullView) return v3(0.f, -0.49f, -1.24f * NEAR_K);
    // v57 near: the bar stands right below the window, on the same plane
    const WinLay w = winLayShim(); const ShimPanel &pm = S.panels[P_MAIN]; const float cur = w.scale * slotRelShim(P_MAIN);
    const float h = (pm.uh > 0 && pm.hpx > 0) ? pm.uh / (float) pm.hpx * pm.hm * cur : 0.56f * cur;
    return v3(0.f, winYShim(P_MAIN, cur, w.y) - (h * 0.5f + 0.036f), -w.dist + 0.002f);
}
static float dockPitchShim() {
    if (S.menuVer == 5) return -1.22f;
    if (S.menuVer == 6) return -0.09f;
    if (S.menuVer == 1 && !S.fullView) return 0.f;
    const V3 o = dockOfsShim();
    return -atan2f(-o.y, std::max(0.1f, -o.z)) * 0.55f;
}
static float dockRelScShim() {
    if (S.menuVer == 5) return 1.00f;
    if (S.menuVer == 6) return 0.94f;
    return S.menuVer == 1 ? (S.fullView ? 0.94f : 0.72f) : 0.78f;
}

static void updateWindowHomes(bool instant) {
    if (!S.uiValid) return;
    const bool fv = S.fullView;
    const V3 eye = gPhone && S.menuVer == 5 ? vadd(S.uiHead, v3(0.f, 0.11f * S.uiSc, 0.f)) : S.uiHead;        // a phone shows less below: the bar of the Rift lies deep
    const WinLay w = winLayShim();
    const float winSc = S.uiSc * w.scale, distM = w.dist * S.uiSc, gap = (fv ? 0.085f : 0.11f) * S.uiSc;
    auto put = [&](int p, Home home, float sc) {
        S.homes[p] = home;
        Home h = (p != P_DOCK && S.custom[p].active) ? resolveCustom(p) : Home{home.pos, home.rot, sc};
        setTarget(S.panels[p], h);
        if (instant) setPose(S.panels[p], h);
    };
    const float mainRel = slotRelShim(P_MAIN);
    put(P_MAIN, {vadd(eye, vrot(S.uiRot, vmul(v3(S.menuVer == 6 ? -0.114f : 0.f, winYShim(P_MAIN, w.scale * mainRel, w.y), -w.dist), S.uiSc))), S.uiRot, winSc}, winSc * mainRel);
    const float dockSc = S.uiSc * dockRelScShim();
    put(P_DOCK, {vadd(eye, vrot(S.uiRot, vmul(dockOfsShim(), S.uiSc))), qmul(S.uiRot, qaxis(v3(1, 0, 0), dockPitchShim())), dockSc}, dockSc);

    const ShimPanel &pm = S.panels[P_MAIN];
    const float mainW = (pm.uw > 0 && pm.wpx > 0) ? (pm.uw / (float) pm.wpx * pm.wm * winSc * mainRel) : (1.28f * winSc);
    for (int k = 0; k < 2; k++) {
        const int sp = k == 0 ? P_LEFT : P_RIGHT;
        const ShimPanel &ps = S.panels[sp];
        const float rel = slotRelShim(sp), sideW = (ps.uw > 0 && ps.wpx > 0) ? (ps.uw / (float) ps.wpx * ps.wm * winSc * rel) : (1.28f * winSc);
        const float ang = fv ? ((mainW * 0.5f + sideW * 0.5f + gap) / std::max(0.4f, distM)) : (atanf((mainW * 0.5f + gap) / distM) + atanf((sideW * 0.5f) / distM));
        const float a = (k == 0) ? ang : -ang;
        put(sp, {vadd(eye, vrot(S.uiRot, v3(-sinf(a) * distM, winYShim(sp, w.scale * rel, w.y) * S.uiSc, -cosf(a) * distM))), qmul(S.uiRot, qaxis(v3(0, 1, 0), a)), winSc}, winSc * rel);
    }
}

static void layoutUi(V3 head, Q4 R, float sc, bool instant) {
    S.uiHead = head; S.uiRot = R; S.uiSc = sc; S.uiValid = true;
    const bool near57 = S.menuVer == 1 && !S.fullView;
    V3 k = S.menuVer == 5 ? v3(0.f, -0.27f, -0.70f * NEAR_K) : S.menuVer == 6 ? v3(0.f, -0.38f, -1.04f * NEAR_K) : near57 ? v3(0.f, -0.35f, -0.74f * NEAR_K) : KEY_OFS;
    const float tilt = -atan2f(-k.y, std::max(0.1f, -k.z)) * 0.45f - 0.12f, rel = S.menuVer == 5 ? 0.74f : S.menuVer == 6 ? 0.72f : near57 ? 0.64f : KEY_REL_SC;
    if (gPhone) k.y += 0.022f;           // all of it has to fit on the phone
    S.homes[P_KEY] = {vadd(head, vrot(R, vmul(k, sc))), qmul(R, qaxis(v3(1, 0, 0), tilt)), sc * rel};
    Home h = S.custom[P_KEY].active ? resolveCustom(P_KEY) : S.homes[P_KEY];
    setTarget(S.panels[P_KEY], h);
    if (instant) setPose(S.panels[P_KEY], h);
    updateWindowHomes(instant);
}

static void placeUiInFrontOfHead(XrTime t) {
    auto fnLoc = realSym<PFN_xrLocateSpace>("xrLocateSpace");
    if (!fnLoc || !S.viewSpace || !S.localSpace) return;
    XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
    if (XR_SUCCEEDED(fnLoc(S.viewSpace, S.localSpace, t, &loc)) && (loc.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT)) {
        V3 hp = {loc.pose.position.x, loc.pose.position.y, loc.pose.position.z};
        Q4 hq = {loc.pose.orientation.x, loc.pose.orientation.y, loc.pose.orientation.z, loc.pose.orientation.w};
        V3 f = vrot(hq, v3(0, 0, -1));
        float pitch = asinf(std::max(-0.9f, std::min(0.9f, f.y)));
        V3 fh = v3(f.x, 0, f.z);
        fh = vlen(fh) < 1e-3f ? v3(0, 0, -1) : vnorm(fh);
        Q4 qy = qaxis(v3(0, 1, 0), atan2f(-fh.x, -fh.z));
        float clampedPitch = std::max(-0.55f, std::min(0.45f, pitch)) - 0.10f;
        float liftY = sinf(clampedPitch) * 1.18f * NEAR_K * 0.58f;
        for (int i = 0; i < NP; i++) S.custom[i].active = false;
        layoutUi(vadd(hp, v3(0, liftY, 0)), qy, 0.58f, true);
    }
}

static bool rayPanel(int pi, V3 o, V3 d, float &dist, float &px, float &py, V3 &hit) {
    const ShimPanel &p = S.panels[pi];
    Q4 inv = qconj(p.rot);
    V3 lo = vrot(inv, vsub(o, p.pos));
    V3 ld = vrot(inv, d);
    float uw = p.uw > 0 ? p.uw : (float) p.wpx;
    float uh = p.uh > 0 ? p.uh : (float) p.hpx;
    float wm = p.wm * (uw / (float) p.wpx) * p.scale;
    float hm = p.hm * (uh / (float) p.hpx) * p.scale;
    if (wm < 1e-4f || hm < 1e-4f) return false;
    bool curved = ((S.fullView || S.menuVer == 2 || S.menuVer == 5 || S.menuVer == 6) && (pi == P_MAIN || pi == P_LEFT || pi == P_RIGHT))
               || ((S.menuVer == 2 || S.menuVer == 5 || S.menuVer == 6) && pi == P_DOCK);
    if (curved) {
        const float chord = 2.f * CURV_R_NORM * sinf(CURV_HALF_ANG);
        const float R = (CURV_R_NORM / chord) * wm;
        float oz = lo.z - R;
        float A = ld.x * ld.x + ld.z * ld.z;
        if (A < 1e-7f) return false;
        float B = 2.f * (lo.x * ld.x + oz * ld.z);
        float C = lo.x * lo.x + oz * oz - R * R;
        float disc = B * B - 4.f * A * C;
        if (disc < 0.f) return false;
        float sq = sqrtf(disc);
        float t1 = (-B + sq) / (2.f * A), t2 = (-B - sq) / (2.f * A), t = -1.f;
        auto okR = [&](float c) { return c > 0.02f && (lo.z + ld.z * c) < R; };
        if (okR(t1) && (!okR(t2) || t1 < t2)) t = t1;
        else if (okR(t2)) t = t2;
        if (t <= 0.f || t > 6.f) return false;
        float x = lo.x + ld.x * t, y = lo.y + ld.y * t, z = lo.z + ld.z * t;
        if (fabsf(y) > hm * 0.5f) return false;
        float th = atan2f(x, R - z);
        if (fabsf(th) > CURV_HALF_ANG) return false;
        float u = 0.5f + th / (2.f * CURV_HALF_ANG);
        float v = 0.5f - y / hm;
        dist = t; px = u * uw; py = v * uh; hit = vadd(o, vmul(d, t));
        return true;
    }
    if (fabsf(ld.z) < 1e-4f) return false;
    float t = -lo.z / ld.z;
    if (t <= 0.02f || t > 6.f) return false;
    V3 lp = vadd(lo, vmul(ld, t));
    float u = lp.x / wm + 0.5f, v = 0.5f - lp.y / hm;
    if (u < 0.f || u > 1.f || v < 0.f || v > 1.f) return false;
    dist = t; px = u * uw; py = v * uh; hit = vadd(o, vmul(d, t));
    return true;
}

static bool hitInSolid(int pi, float px, float py) {
    const float *sr = S.solid[pi];
    bool anyRect = false;
    for (int k = 0; k < 4; k++) {
        const float *r = sr + k * 4;
        if (r[2] > r[0]) {
            anyRect = true;
            if (px >= r[0] && px <= r[2] && py >= r[1] && py <= r[3]) return true;
        }
    }
    return !anyRect; // Fallback if solid rects haven't arrived yet
}

static void applyHaptic(int hand, float amp, int64_t durNs) {
    if (hand < 0 || hand > 1 || !S.sess || !S.aHaptic[hand] || !S.actionsAttached) return;
    auto fnHap = realSym<PFN_xrApplyHapticFeedback>("xrApplyHapticFeedback");
    if (!fnHap) return;
    XrHapticActionInfo hi{XR_TYPE_HAPTIC_ACTION_INFO};
    hi.action = S.aHaptic[hand];
    XrHapticVibration vib{XR_TYPE_HAPTIC_VIBRATION};
    vib.duration = durNs;
    vib.frequency = XR_FREQUENCY_UNSPECIFIED;
    vib.amplitude = std::max(0.f, std::min(1.f, amp));
    fnHap(S.sess, &hi, (const XrHapticBaseHeader *) &vib);
}

static void resetInstanceState() {
    S.inst = XR_NULL_HANDLE;
    S.sess = XR_NULL_HANDLE;
    S.gfx = GFX_NONE;
    S.vk = VkFns{};
    S.extCylinder = S.extColorScale = S.extHandTrack = S.extHandMesh = S.extPassthrough = S.extSurface = S.extLayerFine = false;
    S.localSpace = S.viewSpace = XR_NULL_HANDLE;
    S.toggleSet = S.uiSet = XR_NULL_HANDLE;
    S.aMenu = XR_NULL_HANDLE;
    for (int h = 0; h < 2; h++) {
        S.aAim[h] = S.aGrip[h] = S.aTrig[h] = S.aSqueeze[h] = S.aStickX[h] = S.aStickY[h] = S.aStickClk[h] = XR_NULL_HANDLE;
        S.aBtn1[h] = S.aBtn2[h] = S.aHaptic[h] = XR_NULL_HANDLE;
        for (int k = 0; k < 5; k++) S.aTouch[h][k] = XR_NULL_HANDLE;
        S.sAim[h] = S.sGrip[h] = XR_NULL_HANDLE;
        S.hands[h] = HandState{};
    }
    S.touchSuggested = S.actionsAttached = false;
    S.sessionState = XR_SESSION_STATE_UNKNOWN;
    S.focusedSinceMs = S.lastMetaToggleMs = S.firstFrameMs = S.lastEndFrameMs = 0;
    S.leaving = false; S.lastSyncMs = 0;
    S.steadyRenderMs = 0.f;
    S.loadDoneAtSec = -1.f;
    R3D.handTracker[0] = R3D.handTracker[1] = XR_NULL_HANDLE;
    R3D.fnLocateHands = nullptr;
    R3D.bareHandActive[0] = R3D.bareHandActive[1] = false;
    {
        std::lock_guard<std::mutex> blk(S.bareMtx);
        S.bare[0] = BareHandState{}; S.bare[1] = BareHandState{};
        S.lastBareTime = 0; S.lastBareMs = 0; S.menuGestureHold = 0.f; S.menuGestureLatched = false;
    }
    S.hasRealEyeFov = false;
    S.pathLeftHand = S.pathRightHand = S.pathTouchProf = XR_NULL_PATH;
    S.pathDetachedLeft = S.pathDetachedRight = XR_NULL_PATH;
    S.lastCtrlProf[0] = S.lastCtrlProf[1] = S.suggestedCtrlProf = XR_NULL_PATH;
    S.profChangedPending.store(false);
    S.loggedBareLocate[0] = S.loggedBareLocate[1] = false;
    S.loggedProfAny = false;
    S.loggedProfOverride[0] = S.loggedProfOverride[1] = false;
    S.loggedSuppressHt = false;
    S.loggedBareAct = false;
    S.appliedRefreshHz = 0.f;
    S.appliedVideoFlags = -1;
    S.appliedRecenterSeq = 0;
    S.lastDiagLogMs = 0;
    { std::lock_guard<std::mutex> lk(S.gameBindMtx); S.gameActs.clear(); S.gameSpaces.clear(); S.prevActFloat.clear(); S.prevActBool.clear(); }
    S.menuOpen.store(false);
    S.menuAnim = 0.f;
    S.prevMenuDown = S.prevBackDown = false;
    S.uiValid = false;
    S.dragPanel = S.swapTarget = S.smPanel = -1;
    S.swapchainsReady = false;
    R3D.ovScReady = false;
    R3D.ovSc[0] = R3D.ovSc[1] = R3D.loadSc = R3D.blackSc = R3D.wallSc = XR_NULL_HANDLE;
    R3D.blackUploaded = R3D.wallUploaded = false;
    for (int i = 0; i < NP; i++) {
        std::lock_guard<std::mutex> lk(S.panels[i].mtx);
        S.panels[i].sc = XR_NULL_HANDLE;
        S.panels[i].glImgs.clear();
        S.panels[i].vkImgs.clear();
        S.panels[i].dirty = false;
        for (int k = 0; k < 8; k++) { S.panels[i].imgInit[k] = false; S.panels[i].dirtyY0[k] = 0; S.panels[i].dirtyY1[k] = -1; }
        S.panels[i].alpha = S.panels[i].targetAlpha = 0.f;
        S.custom[i].active = false;
    }
}

// ---- IPC helpers ----
static bool sendAll(int fd, const void *buf, size_t n) {
    const uint8_t *p = (const uint8_t *) buf;
    while (n > 0) {
        ssize_t w = send(fd, p, n, MSG_NOSIGNAL);
        if (w <= 0) return false;
        p += w; n -= (size_t) w;
    }
    return true;
}

static bool recvAll(int fd, void *buf, size_t n) {
    uint8_t *p = (uint8_t *) buf;
    while (n > 0) {
        ssize_t r = recv(fd, p, n, 0);
        if (r <= 0) return false;
        p += r; n -= (size_t) r;
    }
    return true;
}

static void ipcSend(uint8_t type, const void *payload, uint32_t len) {
    std::lock_guard<std::mutex> lk(S.sendMtx);
    if (S.sockFd < 0) return;
    uint8_t hdr[5];
    hdr[0] = type;
    memcpy(hdr + 1, &len, 4);
    if (!sendAll(S.sockFd, hdr, 5) || (len > 0 && !sendAll(S.sockFd, payload, len))) {
        shutdown(S.sockFd, SHUT_RDWR);
        S.sockFd = -1;
        S.ipcConnected.store(false);
    }
}

static std::string readProcessName() {
    if (const char *g = getenv("METULAS_GAME_PKG")) return g;          // a game that runs inside Metulas
    if (gVm) {          // where ARM code is translated the library has an environment of its own: ask Java's
        JNIEnv *env = nullptr; bool attached = false; std::string name;
        if (gVm->GetEnv((void **) &env, JNI_VERSION_1_6) != JNI_OK) attached = gVm->AttachCurrentThread(&env, nullptr) == JNI_OK;
        if (env) {
            jclass os = env->FindClass("android/system/Os");
            jmethodID m = os ? env->GetStaticMethodID(os, "getenv", "(Ljava/lang/String;)Ljava/lang/String;") : nullptr;
            jstring k = m ? env->NewStringUTF("METULAS_GAME_PKG") : nullptr;
            jstring v = k ? (jstring) env->CallStaticObjectMethod(os, m, k) : nullptr;
            if (env->ExceptionCheck()) { env->ExceptionClear(); v = nullptr; }
            if (v) if (const char *c = env->GetStringUTFChars(v, nullptr)) { name = c; env->ReleaseStringUTFChars(v, c); }
            if (v) env->DeleteLocalRef(v);
            if (k) env->DeleteLocalRef(k);
            if (os) env->DeleteLocalRef(os);
        }
        if (attached) gVm->DetachCurrentThread();
        if (!name.empty()) return name;
    }
    char buf[256] = {0};
    int fd = open("/proc/self/cmdline", O_RDONLY);
    if (fd >= 0) {
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        close(fd);
        if (n > 0) return std::string(buf);
    }
    return "unknown.openxr.app";
}

static std::atomic<bool> gRelayout{false};
/** The game waits in the background: another one may have the menu meanwhile. */
static std::atomic<bool> gAway{false};
static void setAway(bool away) {
    static std::atomic<int> turn{0};
    const int mine = ++turn;
    if (!away) { gAway.store(false); return; }
    // Coming to the front again after the Meta button stops the game for a moment too: that is no going away, and its menu stays open.
    pthread_t t = 0;
    if (pthread_create(&t, nullptr, [](void *m) -> void * {
        usleep(1200000);
        if (turn.load() != (int) (intptr_t) m || gAway.exchange(true)) return nullptr;
        S.menuOpen.store(false);
        std::lock_guard<std::mutex> lk(S.sendMtx);
        if (S.sockFd >= 0) shutdown(S.sockFd, SHUT_RDWR);
        return nullptr;
    }, (void *) (intptr_t) mine) == 0) pthread_detach(t);
}

/**
 * Games can end their VR session and begin a new one while they load. The new one gets a line to Metulas of its own, and the old one's has to stop then:
 * Metulas talks with a game over one line, so two would keep cutting each other off, and the menu with them. Only the thread of a line closes its socket.
 */
static std::atomic<unsigned> gLine{0};
static bool lineOn(unsigned me) { return S.ipcRunning.load() && gLine.load() == me; }

/** While the game waits it only listens for one thing: that it was closed in Metulas. Android lets no app close another one. */
static void waitAway(const std::string &name, unsigned me) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { usleep(300000); return; }
    sockaddr_in sa{}; sa.sin_family = AF_INET; sa.sin_port = htons(44041); sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (sockaddr *) &sa, sizeof(sa)) == 0) {
        const uint64_t nonce = ((uint64_t) monotonicMs() << 20) ^ ((uint64_t) getpid() * 0x9E3779B97F4A7C15ULL);
        const uint32_t len = (uint32_t) (8 + name.size());
        std::vector<uint8_t> m(5 + len);
        m[0] = 20; memcpy(&m[1], &len, 4); memcpy(&m[5], &nonce, 8); memcpy(&m[13], name.data(), name.size());
        bool known = false, on = send(fd, m.data(), m.size(), MSG_NOSIGNAL) == (ssize_t) m.size();
        while (on && gAway.load() && lineOn(me)) {
            pollfd p{fd, POLLIN, 0};
            if (poll(&p, 1, 150) <= 0) continue;
            uint8_t hdr[5]; uint32_t n = 0; uint64_t tok = 0;
            if (!recvAll(fd, hdr, 5)) break;
            memcpy(&n, hdr + 1, 4);
            if (hdr[0] == 9 && n == 8) { if (!recvAll(fd, &tok, 8)) break; known = tok == computeAuthToken(nonce); }
            else if (hdr[0] == 12 && n == 0) { if (known) { SLOGI("closed in Metulas"); _exit(0); } }
            else break;
        }
    }
    close(fd);
    for (int i = 0; i < 12 && gAway.load(); i++) usleep(50000);         // Metulas isn't there: ask again a bit later
}

static void steamPacket(int type, const uint8_t *b, uint32_t len);
static void livePacket(const uint8_t *b, uint32_t len);
static void capPicture(const uint8_t *b, uint32_t len);
static void *ipcLoop(void *line) {
    const unsigned me = (unsigned) (uintptr_t) line;
    std::string procName = readProcessName();
    SLOGI("To the menu this game is %s", procName.c_str());
    while (lineOn(me)) {
        if (gAway.load()) { waitAway(procName, me); continue; }
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) { usleep(250000); continue; }
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        int bufSz = 2 * 1024 * 1024;
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &bufSz, sizeof(bufSz));
        setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &bufSz, sizeof(bufSz));
        sockaddr_in sa{};
        sa.sin_family = AF_INET;
        sa.sin_port = htons(44041);
        sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (connect(fd, (sockaddr *) &sa, sizeof(sa)) != 0) {
            close(fd);
            usleep(150000);
            continue;
        }
        {
            std::lock_guard<std::mutex> lk(S.sendMtx);
            if (!lineOn(me)) { close(fd); break; }
            S.sockFd = fd;
        }
        S.ipcConnected.store(true);
        uint64_t nonce = ((uint64_t) monotonicMs() << 20) ^ ((uint64_t) getpid() * 0x9E3779B97F4A7C15ULL);
        S.authNonce = nonce;
        std::vector<uint8_t> hello(8 + procName.size());
        memcpy(hello.data(), &nonce, 8);
        memcpy(hello.data() + 8, procName.data(), procName.size());
        ipcSend(1, hello.data(), (uint32_t) hello.size());

        while (lineOn(me)) {
            uint8_t hdr[5];
            if (!recvAll(fd, hdr, 5)) break;
            uint8_t type = hdr[0];
            uint32_t len = 0;
            memcpy(&len, hdr + 1, 4);
            if (len > 16 * 1024 * 1024) break;
            std::vector<uint8_t> body(len);
            if (len > 0 && !recvAll(fd, body.data(), len)) break;

            if (type == 9 && len >= 8) { // AUTH_OK
                uint64_t tok = 0;
                memcpy(&tok, body.data(), 8);
                if (tok == computeAuthToken(S.authNonce)) {
                    S.authVerified.store(true);
                    SLOGI("Metulas host authorization verified!");
                    if (S.menuOpen.load()) { uint8_t op = 1; ipcSend(2, &op, 1); }
                }
            } else if (type == 10 && len >= 56) { // STATE
                bool srvMenu = body[0] != 0;
                float f[13];
                memcpy(f, body.data() + 2, sizeof(f));
                S.panels[P_DOCK].targetAlpha  = f[0];
                S.panels[P_MAIN].targetAlpha  = f[1];
                S.panels[P_LEFT].targetAlpha  = f[2];
                S.panels[P_RIGHT].targetAlpha = f[3];
                S.panels[P_KEY].targetAlpha   = f[4];
                S.panels[P_TOAST].targetAlpha = f[5];
                if (f[6] > 64.f && f[7] > 64.f)   { S.panels[P_MAIN].uw  = f[6];  S.panels[P_MAIN].uh  = f[7]; }
                if (f[8] > 64.f && f[9] > 64.f)   { S.panels[P_LEFT].uw  = f[8];  S.panels[P_LEFT].uh  = f[9]; }
                if (f[10] > 64.f && f[11] > 64.f) { S.panels[P_RIGHT].uw = f[10]; S.panels[P_RIGHT].uh = f[11]; }
                {
                    static float was[6] = {0};      // a window with another size: the others and the bar make room
                    if (memcmp(was, f + 6, sizeof was)) { memcpy(was, f + 6, sizeof was); gRelayout.store(true); }
                }
                S.hapticsScale = f[12];
                bool newFv = (body[54] & 1) != 0;
                int newMv = (body[54] >> 1) & 7;
                if (newMv != S.menuVer) { S.menuVer = newMv; if (S.uiValid) layoutUi(S.uiHead, S.uiRot, S.uiSc, false); }
                if (newFv != S.fullView) { S.fullView = newFv; updateWindowHomes(false); }
                S.capFlags.store((int) (body[55] & 0x03));
                S.navOn.store((body[55] & 4) != 0);
                if (len >= 56 + NP * 16 * 4) {
                    memcpy(&S.solid[0][0], body.data() + 56, NP * 16 * 4);
                }
                // Shell.NP is 8 (includes P_CALL), so worldScale/fovScale/resScale trail at offsets 568/572/576
                const size_t extBase = 56 + 8 * 16 * 4;
                if (len >= extBase + 4) {
                    float ws = 1.f;
                    memcpy(&ws, body.data() + extBase, 4);
                    if (std::isfinite(ws) && ws >= 0.09f && ws <= 10.5f) { if (!gTestScale) S.worldScale.store(ws); }
                }
                if (len >= extBase + 8) {
                    float fs = 1.f;
                    memcpy(&fs, body.data() + extBase + 4, 4);
                    if (std::isfinite(fs) && fs >= 0.45f && fs <= 1.55f) { if (!gTestScale) S.fovScale.store(fs); }
                }
                if (len >= extBase + 12) {
                    float rs = 1.f;
                    memcpy(&rs, body.data() + extBase + 8, 4);
                    if (std::isfinite(rs) && rs >= 0.20f && rs <= 2.20f) S.resScale.store(rs);
                }
                if (len >= extBase + 32) {
                    int32_t dispBits = 0, recSeq = 0;
                    float hz = 0.f, hOfs = 0.f, bDim = 1.f;
                    memcpy(&dispBits, body.data() + extBase + 12, 4);
                    memcpy(&hz,       body.data() + extBase + 16, 4);
                    memcpy(&recSeq,   body.data() + extBase + 20, 4);
                    memcpy(&hOfs,     body.data() + extBase + 24, 4);
                    memcpy(&bDim,     body.data() + extBase + 28, 4);
                    S.nightDisplay.store((dispBits & 1) != 0);
                    S.colorFilter.store((dispBits >> 1) & 7);
                    S.capEye.store((dispBits >> 4) & 1);
                    S.videoFlags.store((dispBits >> 8) & 0xFF);
                    if (std::isfinite(hz) && hz >= 60.f && hz <= 144.f) S.refreshHz.store(hz);
                    S.recenterSeq.store(recSeq);
                    if (std::isfinite(hOfs) && hOfs >= -0.6f && hOfs <= 0.8f) S.heightOfs.store(hOfs);
                    if (std::isfinite(bDim) && bDim >= 0.25f && bDim <= 1.0f) S.brightnessDim.store(bDim);
                }
                if (monotonicMs() - S.lastLocalMs.load() < 400) {
                } else if (!srvMenu && S.menuOpen.load()) {
                    S.menuOpen.store(false);
                } else if (srvMenu && !S.menuOpen.load() && S.authVerified.load()) {
                    S.uiValid = false;
                    S.menuOpen.store(true);
                }
            } else if (type == 11 && len >= 9) { // PANEL_ROWS (raw fallback)
                uint8_t sp = body[0];
                uint16_t pw, ph, y0, y1;
                memcpy(&pw, body.data() + 1, 2);
                memcpy(&ph, body.data() + 3, 2);
                memcpy(&y0, body.data() + 5, 2);
                memcpy(&y1, body.data() + 7, 2);
                if (sp >= 1 && sp < NP && y1 >= y0 && y1 < ph) {
                    size_t rowBytes = (size_t) pw * 4;
                    size_t need = (size_t) (y1 - y0 + 1) * rowBytes;
                    if (len >= 9 + need) {
                        ShimPanel &p = S.panels[sp];
                        std::lock_guard<std::mutex> lk(p.mtx);
                        if (p.wpx == pw && p.hpx == ph) {
                            if (p.cpuBuf.size() < (size_t) pw * ph * 4) p.cpuBuf.resize((size_t) pw * ph * 4, 0);
                            memcpy(p.cpuBuf.data() + (size_t) y0 * rowBytes, body.data() + 9, need);
                            for (int k = 0; k < 8; k++) {
                                if (p.dirtyY1[k] < p.dirtyY0[k]) { p.dirtyY0[k] = y0; p.dirtyY1[k] = y1; }
                                else { p.dirtyY0[k] = std::min(p.dirtyY0[k], (int) y0); p.dirtyY1[k] = std::max(p.dirtyY1[k], (int) y1); }
                            }
                            p.dirty = true; p.seq++;
                            p.hasData = true;
                        }
                    }
                }
            } else if (type == 16 && len >= 9) { // PANEL_ROWS_RLE (ultra-fast 72Hz delta RLE!)
                uint8_t sp = body[0];
                uint16_t pw, ph, y0, y1;
                memcpy(&pw, body.data() + 1, 2);
                memcpy(&ph, body.data() + 3, 2);
                memcpy(&y0, body.data() + 5, 2);
                memcpy(&y1, body.data() + 7, 2);
                if (sp >= 1 && sp < NP && y1 >= y0 && y1 < ph) {
                    ShimPanel &p = S.panels[sp];
                    std::lock_guard<std::mutex> lk(p.mtx);
                    if (p.wpx == pw && p.hpx == ph) {
                        if (p.cpuBuf.size() < (size_t) pw * ph * 4) p.cpuBuf.resize((size_t) pw * ph * 4, 0);
                        uint32_t *dst = (uint32_t *) p.cpuBuf.data() + (size_t) y0 * pw;
                        size_t maxPx = (size_t) (y1 - y0 + 1) * pw;
                        size_t outPx = 0;
                        const uint8_t *rp = body.data() + 9, *rend = body.data() + len;
                        while (rp + 4 <= rend && outPx < maxPx) {
                            uint32_t tag = 0;
                            memcpy(&tag, rp, 4); rp += 4;
                            if (tag & 0x80000000u) {
                                uint32_t cnt = tag & 0x7FFFFFFFu;
                                if (rp + 4 > rend) break;
                                uint32_t pix = 0;
                                memcpy(&pix, rp, 4); rp += 4;
                                size_t n = std::min((size_t) cnt, maxPx - outPx);
                                for (size_t k = 0; k < n; k++) dst[outPx++] = pix;
                            } else {
                                size_t n = std::min((size_t) tag, maxPx - outPx);
                                size_t nb = n * 4;
                                if (rp + nb > rend) break;
                                memcpy(dst + outPx, rp, nb);
                                rp += nb;
                                outPx += n;
                            }
                        }
                        for (int k = 0; k < 8; k++) {
                            if (p.dirtyY1[k] < p.dirtyY0[k]) { p.dirtyY0[k] = y0; p.dirtyY1[k] = y1; }
                            else { p.dirtyY0[k] = std::min(p.dirtyY0[k], (int) y0); p.dirtyY1[k] = std::max(p.dirtyY1[k], (int) y1); }
                        }
                        p.dirty = true; p.seq++;
                        p.hasData = true;
                    }
                }
            } else if (type >= 30 && type <= 32) {
                if (S.authVerified.load()) steamPacket(type, body.data(), len);
            } else if (type == 33) {
                if (S.authVerified.load()) livePacket(body.data(), len);
            } else if (type == 34) {
                if (S.authVerified.load()) capPicture(body.data(), len);
            } else if (type == 22 && len > 0) { // CMD_START
                if (S.authVerified.load()) jniStartUri(std::string((const char *) body.data(), len));
            } else if (type == 12) { // CMD_QUIT
                S.leaving.store(true);
                S.menuOpen.store(false);
                triggerCleanQuitAsync();
                break;
            } else if (type == 13 && len > 16) { // CTRL_MODEL
                uint8_t cmIdx = body[0];
                uint32_t binLen = 0;
                memcpy(&binLen, body.data() + 1, 4);
                if (5 + (size_t) binLen + 4 <= len) {
                    uint16_t tw = 0, th = 0;
                    size_t toff = 5 + binLen;
                    memcpy(&tw, body.data() + toff, 2);
                    memcpy(&th, body.data() + toff + 2, 2);
                    size_t tbytes = (size_t) tw * th * 4;
                    if (tw > 0 && th > 0 && toff + 4 + tbytes * 2 <= len) {
                        std::lock_guard<std::mutex> lk(R3D.ctrlMtx);
                        R3D.ctrlIdx = cmIdx;
                        R3D.pendingBin.assign(body.data() + 5, body.data() + 5 + binLen);
                        R3D.pendingTw = tw; R3D.pendingTh = th;
                        R3D.pendingTexL.assign(body.data() + toff + 4, body.data() + toff + 4 + tbytes);
                        R3D.pendingTexR.assign(body.data() + toff + 4 + tbytes, body.data() + toff + 4 + tbytes * 2);
                        R3D.ctrlPending = true;
                    }
                }
            } else if (type == 14 && len >= 8) { // FEEDBACK (instant haptics + grab!)
                int32_t pr = 0;
                float hk = 1.f;
                memcpy(&pr, body.data(), 4);
                memcpy(&hk, body.data() + 4, 4);
                S.hapticsScale = hk;
                S.pendingFeedbackPr.fetch_or(pr);
            } else if (type == 15 && len >= 8 + 2 * HP_COUNT * 26 * 28) { // HAND_POSES
                if (!memcmp(body.data(), "V4H2", 4)) {
                    const float *fp = (const float *) (body.data() + 8);
                    for (int h = 0; h < 2; h++)
                        for (int p = 0; p < HP_COUNT; p++)
                            for (int j = 0; j < XR_HAND_JOINT_COUNT_EXT; j++, fp += 7)
                                R3D.handPoses[h][p][j] = {{fp[0], fp[1], fp[2]}, {fp[3], fp[4], fp[5], fp[6]}};
                    R3D.handPosesLoaded = true;
                    SLOGI("Loaded hand_poses.bin for in-game 3D hands!");
                }
            } else if (type == 17) { // CMD_CAPTURE_PHOTO
                S.photoPending.store(true);
            }
        }
        {
            std::lock_guard<std::mutex> lk(S.sendMtx);
            if (S.sockFd == fd) S.sockFd = -1;
            close(fd);
            if (gLine.load() == me) S.ipcConnected.store(false);
        }
        usleep(300000);
    }
    return nullptr;
}

// ---- Vulkan uploader ----
static bool initVulkanUploader() {
    if (S.vk.ready) return true;
    if (!S.vk.dev || !S.vk.inst || !S.vk.phys) return false;
    void *vkLib = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    if (!vkLib) return false;
    auto gipa = (PFN_vkGetInstanceProcAddr) dlsym(vkLib, "vkGetInstanceProcAddr");
    auto gdpa = (PFN_vkGetDeviceProcAddr) dlsym(vkLib, "vkGetDeviceProcAddr");
    if (!gipa || !gdpa) return false;

    S.vk.GetPhysicalDeviceMemoryProperties = (decltype(S.vk.GetPhysicalDeviceMemoryProperties)) gipa(S.vk.inst, "vkGetPhysicalDeviceMemoryProperties");
    S.vk.GetDeviceQueue = (decltype(S.vk.GetDeviceQueue)) gdpa(S.vk.dev, "vkGetDeviceQueue");
    S.vk.CreateCommandPool = (decltype(S.vk.CreateCommandPool)) gdpa(S.vk.dev, "vkCreateCommandPool");
    S.vk.AllocateCommandBuffers = (decltype(S.vk.AllocateCommandBuffers)) gdpa(S.vk.dev, "vkAllocateCommandBuffers");
    S.vk.CreateFence = (decltype(S.vk.CreateFence)) gdpa(S.vk.dev, "vkCreateFence");
    S.vk.ResetFences = (decltype(S.vk.ResetFences)) gdpa(S.vk.dev, "vkResetFences");
    S.vk.WaitForFences = (decltype(S.vk.WaitForFences)) gdpa(S.vk.dev, "vkWaitForFences");
    S.vk.CreateBuffer = (decltype(S.vk.CreateBuffer)) gdpa(S.vk.dev, "vkCreateBuffer");
    S.vk.GetBufferMemoryRequirements = (decltype(S.vk.GetBufferMemoryRequirements)) gdpa(S.vk.dev, "vkGetBufferMemoryRequirements");
    S.vk.AllocateMemory = (decltype(S.vk.AllocateMemory)) gdpa(S.vk.dev, "vkAllocateMemory");
    S.vk.BindBufferMemory = (decltype(S.vk.BindBufferMemory)) gdpa(S.vk.dev, "vkBindBufferMemory");
    S.vk.MapMemory = (decltype(S.vk.MapMemory)) gdpa(S.vk.dev, "vkMapMemory");
    S.vk.BeginCommandBuffer = (decltype(S.vk.BeginCommandBuffer)) gdpa(S.vk.dev, "vkBeginCommandBuffer");
    S.vk.EndCommandBuffer = (decltype(S.vk.EndCommandBuffer)) gdpa(S.vk.dev, "vkEndCommandBuffer");
    S.vk.ResetCommandBuffer = (decltype(S.vk.ResetCommandBuffer)) gdpa(S.vk.dev, "vkResetCommandBuffer");
    S.vk.CmdPipelineBarrier = (decltype(S.vk.CmdPipelineBarrier)) gdpa(S.vk.dev, "vkCmdPipelineBarrier");
    S.vk.CmdCopyBufferToImage = (decltype(S.vk.CmdCopyBufferToImage)) gdpa(S.vk.dev, "vkCmdCopyBufferToImage");
    S.vk.QueueSubmit = (decltype(S.vk.QueueSubmit)) gdpa(S.vk.dev, "vkQueueSubmit");

    if (!S.vk.GetDeviceQueue || !S.vk.CreateCommandPool || !S.vk.CmdCopyBufferToImage || !S.vk.QueueSubmit) return false;
    S.vk.GetDeviceQueue(S.vk.dev, S.vk.qFam, S.vk.qIdx, &S.vk.queue);

    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, S.vk.qFam};
    if (S.vk.CreateCommandPool(S.vk.dev, &pci, nullptr, &S.vk.pool) != VK_SUCCESS) return false;
    VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, S.vk.pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    if (S.vk.AllocateCommandBuffers(S.vk.dev, &cai, &S.vk.cmd) != VK_SUCCESS) return false;
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, 0};
    if (S.vk.CreateFence(S.vk.dev, &fci, nullptr, &S.vk.fence) != VK_SUCCESS) return false;

    VkDeviceSize cap = 1920ULL * 1280ULL * 4ULL;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, cap, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, nullptr};
    if (S.vk.CreateBuffer(S.vk.dev, &bci, nullptr, &S.vk.stageBuf) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    S.vk.GetBufferMemoryRequirements(S.vk.dev, S.vk.stageBuf, &req);
    VkPhysicalDeviceMemoryProperties mp{};
    S.vk.GetPhysicalDeviceMemoryProperties(S.vk.phys, &mp);
    uint32_t memIdx = UINT32_MAX;
    const uint32_t want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
        if ((req.memoryTypeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) { memIdx = i; break; }
    }
    if (memIdx == UINT32_MAX) return false;
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, memIdx};
    if (S.vk.AllocateMemory(S.vk.dev, &mai, nullptr, &S.vk.stageMem) != VK_SUCCESS) return false;
    if (S.vk.BindBufferMemory(S.vk.dev, S.vk.stageBuf, S.vk.stageMem, 0) != VK_SUCCESS) return false;
    if (S.vk.MapMemory(S.vk.dev, S.vk.stageMem, 0, cap, 0, &S.vk.stagePtr) != VK_SUCCESS) return false;
    S.vk.stageCap = cap;
    S.vk.ready = true;
    return true;
}

static bool vkUploadImageSub(VkImage img, int w, int h, int y0, int y1, const uint8_t *rgba, bool flipY, bool wasInit) {
    if (!initVulkanUploader() || !img || !rgba || y1 < y0 || y0 < 0 || y1 >= h) return false;
    int rows = y1 - y0 + 1;
    size_t rowBytes = (size_t) w * 4, bytes = rowBytes * (size_t) rows;
    if (bytes > S.vk.stageCap) return false;
    uint8_t *dst = (uint8_t *) S.vk.stagePtr;
    if (!flipY) memcpy(dst, rgba + (size_t) y0 * rowBytes, bytes);
    else for (int r = 0; r < rows; r++) memcpy(dst + (size_t) r * rowBytes, rgba + (size_t) (h - 1 - (y0 + r)) * rowBytes, rowBytes);

    S.vk.ResetCommandBuffer(S.vk.cmd, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
    S.vk.BeginCommandBuffer(S.vk.cmd, &bi);
    VkImageMemoryBarrier toDst{
        VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr,
        wasInit ? (VkAccessFlags) VK_ACCESS_SHADER_READ_BIT : (VkAccessFlags) 0, VK_ACCESS_TRANSFER_WRITE_BIT,
        wasInit ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, img, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}
    };
    S.vk.CmdPipelineBarrier(S.vk.cmd,
        wasInit ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &toDst);
    VkBufferImageCopy cp{};
    cp.bufferRowLength = (uint32_t) w; cp.bufferImageHeight = (uint32_t) rows;
    cp.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    cp.imageOffset = {0, y0, 0};
    cp.imageExtent = {(uint32_t) w, (uint32_t) rows, 1};
    S.vk.CmdCopyBufferToImage(S.vk.cmd, S.vk.stageBuf, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cp);
    VkImageMemoryBarrier toRead{
        VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, img, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}
    };
    S.vk.CmdPipelineBarrier(S.vk.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &toRead);
    S.vk.EndCommandBuffer(S.vk.cmd);
    S.vk.ResetFences(S.vk.dev, 1, &S.vk.fence);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 0, nullptr, nullptr, 1, &S.vk.cmd, 0, nullptr};
    if (S.vk.QueueSubmit(S.vk.queue, 1, &si, S.vk.fence) != VK_SUCCESS) return false;
    S.vk.WaitForFences(S.vk.dev, 1, &S.vk.fence, VK_TRUE, 500000000ULL);
    return true;
}

static bool vkUploadImage(VkImage img, int w, int h, const uint8_t *rgba, bool flipY) {
    return vkUploadImageSub(img, w, h, 0, h - 1, rgba, flipY, false);
}

// ---- GLES3 Shaders (EXACT match to Metulas main.cpp & hands.h!) ----
static const char *SH_CTRL_VS = R"(#version 300 es
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNrm; layout(location=2) in vec2 aUV; layout(location=3) in float aBtn;
uniform mat4 uVP; uniform mat4 uModel; uniform mat4 uPart[7]; out vec2 vUV; out vec3 vN; out vec3 vW;
void main() {
  mat4 pm = uModel * uPart[int(aBtn + 0.5)];
  vec4 w = pm * vec4(aPos, 1.0); gl_Position = uVP * w; vUV = aUV; vN = mat3(pm) * aNrm; vW = w.xyz;
})";
static const char *SH_CTRL_FS = R"(#version 300 es
precision mediump float;
in vec2 vUV; in vec3 vN; in vec3 vW; uniform sampler2D uTex; uniform vec3 uEye; uniform vec3 uTint; uniform vec2 uMat; uniform float uAlpha;
out vec4 o;
void main() {
  vec3 n = normalize(vN);
  vec3 L = normalize(vec3(0.3, 0.9, 0.35));
  vec3 V = normalize(uEye - vW);
  vec3 base = texture(uTex, vUV).rgb * uTint;
  float diff = 0.42 + 0.58 * max(dot(n, L), 0.0);
  float spec = pow(max(dot(reflect(-L, n), V), 0.0), 24.0) * uMat.x;
  float rim = pow(1.0 - max(dot(n, V), 0.0), 3.0) * uMat.y;
  vec3 c = base * diff + vec3(spec + rim);
  o = vec4(c * uAlpha, uAlpha);
})";

static const char *SH_HAND_VS = R"(#version 300 es
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNrm; layout(location=2) in vec4 aJ; layout(location=3) in vec4 aW;
uniform mat4 uVP; uniform mat4 uJ[26];
uniform float uInflate; uniform vec4 uFade; uniform vec4 uPinch;
out vec3 vN; out vec3 vW; out float vFade; out float vPinch;
void main() {
  vec4 pos = vec4(aPos + aNrm * uInflate, 1.0);
  mat4 s = uJ[int(aJ.x)] * aW.x + uJ[int(aJ.y)] * aW.y + uJ[int(aJ.z)] * aW.z + uJ[int(aJ.w)] * aW.w;
  vec4 w = s * pos;
  gl_Position = uVP * w; vN = mat3(s) * aNrm; vW = w.xyz;
  vFade = clamp((dot(aPos, uFade.xyz) - uFade.w) * 20.0, 0.0, 1.0);
  vPinch = 1.0;
})";
static const char *SH_HAND_FS = R"(#version 300 es
precision highp float;
in vec3 vN; in vec3 vW; in float vFade; in float vPinch;
uniform vec3 uEye; uniform float uAlpha; uniform int uPass;
uniform vec3 uColorTop; uniform vec3 uColorBottom; uniform float uOpacity; uniform vec4 uOutline; uniform vec4 uPinch;
out vec4 o;
void main() {
  if (uPass == 0) {
    vec3 normal = normalize(vN), view = normalize(uEye - vW);
    float fresnel = pow(max(1.0 - dot(view, normal), 0.0), 0.32);
    vec3 c = mix(uColorTop, uColorBottom, fresnel);
    float a = uOpacity * vFade * uAlpha;
    o = vec4(c * a, a);
  } else {
    float a = uOutline.a * vFade * uAlpha;
    o = vec4(uOutline.rgb * a, a);
  }
})";

static const char *SH_SHAPE_VS = R"(#version 300 es
layout(location=0) in vec3 aPos; layout(location=1) in vec2 aUV; layout(location=2) in vec4 aCol;
uniform mat4 uVP; uniform mat4 uModel; out vec2 vUV; out vec4 vCol;
void main() { gl_Position = uVP * uModel * vec4(aPos, 1.0); vUV = aUV; vCol = aCol; })";
static const char *SH_SHAPE_FS = R"(#version 300 es
precision mediump float;
in vec2 vUV; in vec4 vCol; uniform float uAlpha; uniform int uMode; out vec4 o;
void main() {
  float a = vCol.a * uAlpha;
  if (uMode == 1) { float r = length(vUV); a *= 1.0 - smoothstep(0.76, 1.0, r); }
  if (uMode == 2) {
    float r = length(vUV);
    float outerA = 1.0 - smoothstep(0.86, 1.0, r);
    float ringA = smoothstep(0.58, 0.72, r) * outerA;
    float tf = clamp(vCol.r, 0.0, 1.0);
    float dotRad = tf * 0.74;
    float dotA = (tf > 0.02) ? (1.0 - smoothstep(max(0.0, dotRad - 0.10), dotRad + 0.03, r)) : 0.0;
    float fa = max(ringA, dotA) * vCol.a * uAlpha;
    o = vec4(vec3(fa), fa);
    return;
  }
  if (uMode == 3) {
    float r = length(vUV);
    float fa = smoothstep(vCol.r, vCol.g, r) * uAlpha;
    o = vec4(0.0, 0.0, 0.0, fa);
    return;
  }
  o = vec4(vCol.rgb * a, a);
})";

static GLuint compileProg(const char *vsSrc, const char *fsSrc) {
    auto mk = [](GLenum ty, const char *src) {
        GLuint s = glCreateShader(ty);
        glShaderSource(s, 1, &src, nullptr);
        glCompileShader(s);
        GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) { glDeleteShader(s); return (GLuint) 0; }
        return s;
    };
    GLuint vs = mk(GL_VERTEX_SHADER, vsSrc), fs = mk(GL_FRAGMENT_SHADER, fsSrc);
    if (!vs || !fs) return 0;
    GLuint p = glCreateProgram();
    glAttachShader(p, vs); glAttachShader(p, fs); glLinkProgram(p);
    glDeleteShader(vs); glDeleteShader(fs);
    return p;
}

static void buildFallbackHandMesh(HandMeshGpu &t, int handIdx) {
    if (t.ok) return;
    const float side = (handIdx == 0) ? -1.f : 1.f;
    V3 bp[XR_HAND_JOINT_COUNT_EXT] = {};
    bp[XR_HAND_JOINT_PALM_EXT] = {0, 0, -0.045f};
    bp[XR_HAND_JOINT_WRIST_EXT] = {0, 0, 0.0f};
    bp[2] = {side * -0.022f, -0.008f, -0.015f};
    bp[3] = {side * -0.036f, -0.012f, -0.042f};
    bp[4] = {side * -0.046f, -0.014f, -0.068f};
    bp[5] = {side * -0.054f, -0.015f, -0.090f};
    const float fx[4] = {side * -0.024f, side * -0.006f, side * 0.012f, side * 0.029f};
    const float fl[4] = {0.092f, 0.100f, 0.092f, 0.075f};
    for (int f = 0; f < 4; f++) {
        int base = 6 + f * 5;
        bp[base + 0] = {fx[f] * 0.72f, 0.002f, -0.032f};
        bp[base + 1] = {fx[f], 0.0f, -0.078f};
        bp[base + 2] = {fx[f], 0.0f, -0.078f - fl[f] * 0.44f};
        bp[base + 3] = {fx[f], 0.0f, -0.078f - fl[f] * 0.74f};
        bp[base + 4] = {fx[f], 0.0f, -0.078f - fl[f]};
    }
    for (int j = 0; j < XR_HAND_JOINT_COUNT_EXT; j++) t.invBind[j] = viewFromPose(bp[j], {0, 0, 0, 1});
    t.fadeDir = {0, 0, -1}; t.fadeStart = 0.03f;

    struct HV { float x, y, z, nx, ny, nz, j0, j1, j2, j3, w0, w1, w2, w3; };
    std::vector<HV> verts; std::vector<uint16_t> idxs;
    auto addCaps = [&](int jA, int jB, float rA, float rB, float sy = 1.f) {
        V3 a = bp[jA], b = bp[jB], d = vsub(b, a);
        float L = vlen(d);
        V3 fwd = L > 1e-4f ? vmul(d, 1.f / L) : v3(0, 0, -1);
        V3 up = fabsf(fwd.y) < 0.9f ? v3(0, 1, 0) : v3(1, 0, 0);
        V3 rt = vnorm(vcross(up, fwd));
        up = vnorm(vcross(fwd, rt));
        const int seg = 8, ring = 4;
        uint16_t base = (uint16_t) verts.size();
        for (int ir = 0; ir <= ring; ir++) {
            float u = (float) ir / ring, r = rA + (rB - rA) * u;
            V3 c = vadd(a, vmul(d, u));
            for (int is = 0; is < seg; is++) {
                float ang = (float) is / seg * 6.2831853f;
                V3 n = vnorm(vadd(vmul(rt, cosf(ang)), vmul(up, sinf(ang) * sy)));
                V3 p = vadd(c, vmul(n, r));
                verts.push_back({p.x, p.y, p.z, n.x, n.y, n.z, (float) jA, (float) jB, 0, 0, 1.f - u, u, 0, 0});
            }
        }
        for (int ir = 0; ir < ring; ir++)
            for (int is = 0; is < seg; is++) {
                int ns = (is + 1) % seg;
                uint16_t a0 = base + ir * seg + is, a1 = base + ir * seg + ns;
                uint16_t b0 = base + (ir + 1) * seg + is, b1 = base + (ir + 1) * seg + ns;
                idxs.push_back(a0); idxs.push_back(b0); idxs.push_back(b1);
                idxs.push_back(a0); idxs.push_back(b1); idxs.push_back(a1);
            }
    };
    addCaps(XR_HAND_JOINT_WRIST_EXT, XR_HAND_JOINT_PALM_EXT, 0.028f, 0.036f, 0.42f);
    addCaps(XR_HAND_JOINT_PALM_EXT, 11, 0.034f, 0.032f, 0.38f);
    addCaps(XR_HAND_JOINT_WRIST_EXT, 2, 0.015f, 0.014f);
    addCaps(2, 3, 0.013f, 0.011f); addCaps(3, 4, 0.011f, 0.0095f); addCaps(4, 5, 0.0095f, 0.0075f);
    for (int f = 0; f < 4; f++) {
        int b = 6 + f * 5; float r0 = (f == 3) ? 0.0095f : 0.011f;
        addCaps(b + 0, b + 1, r0 * 1.15f, r0); addCaps(b + 1, b + 2, r0, r0 * 0.86f);
        addCaps(b + 2, b + 3, r0 * 0.86f, r0 * 0.74f); addCaps(b + 3, b + 4, r0 * 0.74f, r0 * 0.62f);
    }
    glGenVertexArrays(1, &t.vao); glBindVertexArray(t.vao);
    glGenBuffers(1, &t.vbo); glBindBuffer(GL_ARRAY_BUFFER, t.vbo);
    glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(HV), verts.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(HV), (void *) 0);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(HV), (void *) 12);
    glEnableVertexAttribArray(2); glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(HV), (void *) 24);
    glEnableVertexAttribArray(3); glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, sizeof(HV), (void *) 40);
    glGenBuffers(1, &t.ibo); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, t.ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, idxs.size() * 2, idxs.data(), GL_STATIC_DRAW);
    glBindVertexArray(0);
    t.count = (int) idxs.size();
    t.ok = true;
}

static void initHandTrackersEarly() {
    auto gipa = realSym<PFN_xrGetInstanceProcAddr>("xrGetInstanceProcAddr");
    if (!S.extHandTrack || !gipa || !S.inst || !S.sess) return;
    PFN_xrCreateHandTrackerEXT pCreateHT = nullptr;
    gipa(S.inst, "xrCreateHandTrackerEXT", (PFN_xrVoidFunction *) &pCreateHT);
    if (!R3D.fnLocateHands) gipa(S.inst, "xrLocateHandJointsEXT", (PFN_xrVoidFunction *) &R3D.fnLocateHands);
    if (!pCreateHT) return;
    for (int h = 0; h < 2; h++) {
        if (R3D.handTracker[h] != XR_NULL_HANDLE) continue;
        XrHandTrackerCreateInfoEXT ci{XR_TYPE_HAND_TRACKER_CREATE_INFO_EXT};
        ci.hand = (h == 0) ? XR_HAND_LEFT_EXT : XR_HAND_RIGHT_EXT;
        ci.handJointSet = XR_HAND_JOINT_SET_DEFAULT_EXT;
        XrHandTrackerEXT tr = XR_NULL_HANDLE;
        if (XR_SUCCEEDED(pCreateHT(S.sess, &ci, &tr))) {
            R3D.handTracker[h] = tr;
            SLOGI("Early bare-hand tracker %d ready (put controllers down to use hands!)", h);
        }
    }
}

static void initQuestHandMeshes() {
    initHandTrackersEarly();
    auto gipa = realSym<PFN_xrGetInstanceProcAddr>("xrGetInstanceProcAddr");
    PFN_xrGetHandMeshFB pGetHM = nullptr;
    if (S.extHandTrack && S.extHandMesh && gipa && S.inst && S.sess) {
        gipa(S.inst, "xrGetHandMeshFB", (PFN_xrVoidFunction *) &pGetHM);
    }
    for (int h = 0; h < 2; h++) {
        HandMeshGpu &t = R3D.handMesh[h];
        if (t.ok) continue;
        XrHandTrackerEXT tr = R3D.handTracker[h];
        if (tr != XR_NULL_HANDLE) {
            if (pGetHM) {
                XrHandTrackingMeshFB m{XR_TYPE_HAND_TRACKING_MESH_FB};
                if (XR_SUCCEEDED(pGetHM(tr, &m)) && m.vertexCountOutput > 0 && m.indexCountOutput > 0) {
                    uint32_t nj = m.jointCountOutput, nv = m.vertexCountOutput, ni = m.indexCountOutput;
                    std::vector<XrPosef> bind(nj);
                    std::vector<float> radii(nj);
                    std::vector<XrHandJointEXT> parents(nj);
                    std::vector<XrVector3f> pos(nv), nrm(nv);
                    std::vector<XrVector2f> uv(nv);
                    std::vector<XrVector4sFB> bi(nv);
                    std::vector<XrVector4f> bw(nv);
                    std::vector<int16_t> idx(ni);
                    m.jointCapacityInput = nj; m.jointBindPoses = bind.data(); m.jointRadii = radii.data(); m.jointParents = parents.data();
                    m.vertexCapacityInput = nv; m.vertexPositions = pos.data(); m.vertexNormals = nrm.data(); m.vertexUVs = uv.data();
                    m.vertexBlendIndices = bi.data(); m.vertexBlendWeights = bw.data();
                    m.indexCapacityInput = ni; m.indices = idx.data();
                    if (XR_SUCCEEDED(pGetHM(tr, &m))) {
                        if (nj > XR_HAND_JOINT_WRIST_EXT) {
                            const XrVector3f &w = bind[XR_HAND_JOINT_WRIST_EXT].position, &pm = bind[XR_HAND_JOINT_PALM_EXT].position;
                            V3 d = vsub({pm.x, pm.y, pm.z}, {w.x, w.y, w.z});
                            if (vlen(d) > 1e-4f) {
                                    t.fadeDir = vmul(d, 1.f / vlen(d));
                                    t.fadeStart = w.x * t.fadeDir.x + w.y * t.fadeDir.y + w.z * t.fadeDir.z - 0.04f;
                                }
                            }
                            for (uint32_t j = 0; j < nj && j < XR_HAND_JOINT_COUNT_EXT; j++)
                                t.invBind[j] = viewFromPose({bind[j].position.x, bind[j].position.y, bind[j].position.z},
                                                            {bind[j].orientation.x, bind[j].orientation.y, bind[j].orientation.z, bind[j].orientation.w});
                            std::vector<float> vb(nv * 14);
                            for (uint32_t v = 0; v < nv; v++) {
                                float *o = &vb[v * 14];
                                o[0] = pos[v].x; o[1] = pos[v].y; o[2] = pos[v].z;
                                o[3] = nrm[v].x; o[4] = nrm[v].y; o[5] = nrm[v].z;
                                o[6] = bi[v].x; o[7] = bi[v].y; o[8] = bi[v].z; o[9] = bi[v].w;
                                o[10] = bw[v].x; o[11] = bw[v].y; o[12] = bw[v].z; o[13] = bw[v].w;
                            }
                            glGenVertexArrays(1, &t.vao); glBindVertexArray(t.vao);
                            glGenBuffers(1, &t.vbo); glBindBuffer(GL_ARRAY_BUFFER, t.vbo);
                            glBufferData(GL_ARRAY_BUFFER, vb.size() * 4, vb.data(), GL_STATIC_DRAW);
                            glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 56, (void *) 0);
                            glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 56, (void *) 12);
                            glEnableVertexAttribArray(2); glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, 56, (void *) 24);
                            glEnableVertexAttribArray(3); glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, 56, (void *) 40);
                            glGenBuffers(1, &t.ibo); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, t.ibo);
                            glBufferData(GL_ELEMENT_ARRAY_BUFFER, ni * 2, idx.data(), GL_STATIC_DRAW);
                            glBindVertexArray(0);
                            t.count = (int) ni;
                            t.ok = true;
                            SLOGI("Loaded real Quest hand mesh %d (%u verts)", h, nv);
                        }
                    }
                }
            }
        if (!t.ok) buildFallbackHandMesh(t, h);
    }
}

static bool init3DRenderer() {
    if (R3D.inited) return true;
    R3D.usePbuffer = (S.gfx == GFX_VULKAN);
    EGLDisplay prevDpy = eglGetCurrentDisplay();
    EGLSurface prevDraw = eglGetCurrentSurface(EGL_DRAW);
    EGLSurface prevRead = eglGetCurrentSurface(EGL_READ);
    EGLContext prevCtx = eglGetCurrentContext();

    if (R3D.usePbuffer) {
        R3D.eglDpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (R3D.eglDpy == EGL_NO_DISPLAY) return false;
        eglInitialize(R3D.eglDpy, nullptr, nullptr);
        const EGLint cfgAttr[] = {
            EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
            EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
            EGL_DEPTH_SIZE, 24, EGL_NONE
        };
        EGLConfig cfg = nullptr; EGLint nCfg = 0;
        if (!eglChooseConfig(R3D.eglDpy, cfgAttr, &cfg, 1, &nCfg) || nCfg < 1) return false;
        const EGLint pbufAttr[] = { EGL_WIDTH, OV_EYE_SZ, EGL_HEIGHT, OV_EYE_SZ, EGL_NONE };
        R3D.eglSurf = eglCreatePbufferSurface(R3D.eglDpy, cfg, pbufAttr);
        const EGLint ctxAttr[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
        R3D.eglCtx = eglCreateContext(R3D.eglDpy, cfg, EGL_NO_CONTEXT, ctxAttr);
        if (R3D.eglSurf == EGL_NO_SURFACE || R3D.eglCtx == EGL_NO_CONTEXT) return false;
        if (!eglMakeCurrent(R3D.eglDpy, R3D.eglSurf, R3D.eglSurf, R3D.eglCtx)) return false;
        R3D.readBuf.resize((size_t) OV_EYE_SZ * OV_EYE_SZ * 4);
    }

    R3D.progCtrl = compileProg(SH_CTRL_VS, SH_CTRL_FS);
    R3D.progHand = compileProg(SH_HAND_VS, SH_HAND_FS);
    R3D.progShape = compileProg(SH_SHAPE_VS, SH_SHAPE_FS);
    R3D.uCtVP = glGetUniformLocation(R3D.progCtrl, "uVP");
    R3D.uCtModel = glGetUniformLocation(R3D.progCtrl, "uModel");
    R3D.uCtPart = glGetUniformLocation(R3D.progCtrl, "uPart");
    R3D.uCtTex = glGetUniformLocation(R3D.progCtrl, "uTex");
    R3D.uCtEye = glGetUniformLocation(R3D.progCtrl, "uEye");
    R3D.uCtTint = glGetUniformLocation(R3D.progCtrl, "uTint");
    R3D.uCtMat = glGetUniformLocation(R3D.progCtrl, "uMat");
    R3D.uCtAlpha = glGetUniformLocation(R3D.progCtrl, "uAlpha");

    R3D.uHaVP = glGetUniformLocation(R3D.progHand, "uVP");
    R3D.uHaJ = glGetUniformLocation(R3D.progHand, "uJ");
    R3D.uHaEye = glGetUniformLocation(R3D.progHand, "uEye");
    R3D.uHaAlpha = glGetUniformLocation(R3D.progHand, "uAlpha");
    R3D.uHaPass = glGetUniformLocation(R3D.progHand, "uPass");
    R3D.uHaInflate = glGetUniformLocation(R3D.progHand, "uInflate");
    R3D.uHaFade = glGetUniformLocation(R3D.progHand, "uFade");
    R3D.uHaPinch = glGetUniformLocation(R3D.progHand, "uPinch");
    R3D.uHaTop = glGetUniformLocation(R3D.progHand, "uColorTop");
    R3D.uHaBottom = glGetUniformLocation(R3D.progHand, "uColorBottom");
    R3D.uHaOpacity = glGetUniformLocation(R3D.progHand, "uOpacity");
    R3D.uHaOutline = glGetUniformLocation(R3D.progHand, "uOutline");

    R3D.uShVP = glGetUniformLocation(R3D.progShape, "uVP");
    R3D.uShModel = glGetUniformLocation(R3D.progShape, "uModel");
    R3D.uShAlpha = glGetUniformLocation(R3D.progShape, "uAlpha");
    R3D.uShMode = glGetUniformLocation(R3D.progShape, "uMode");

    glGenVertexArrays(1, &R3D.dynVao);
    glGenBuffers(1, &R3D.dynVbo);
    glBindVertexArray(R3D.dynVao);
    glBindBuffer(GL_ARRAY_BUFFER, R3D.dynVbo);
    glBufferData(GL_ARRAY_BUFFER, 64 * 9 * sizeof(float), nullptr, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 36, (void *) 0);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 36, (void *) 12);
    glEnableVertexAttribArray(2); glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, 36, (void *) 20);
    glBindVertexArray(0);

    initQuestHandMeshes();

    glGenFramebuffers(1, &R3D.fbo);
    glGenRenderbuffers(1, &R3D.depthRb);
    glBindRenderbuffer(GL_RENDERBUFFER, R3D.depthRb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, OV_EYE_SZ, OV_EYE_SZ);
    if (R3D.usePbuffer) {
        glGenTextures(1, &R3D.pbufColorTex);
        glBindTexture(GL_TEXTURE_2D, R3D.pbufColorTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, OV_EYE_SZ, OV_EYE_SZ, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glBindFramebuffer(GL_FRAMEBUFFER, R3D.fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, R3D.pbufColorTex, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, R3D.depthRb);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        if (prevCtx != EGL_NO_CONTEXT && prevDpy != EGL_NO_DISPLAY)
            eglMakeCurrent(prevDpy, prevDraw, prevRead, prevCtx);
        else
            eglMakeCurrent(R3D.eglDpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    }

    R3D.inited = (R3D.progCtrl != 0 && R3D.progShape != 0 && R3D.progHand != 0);
    return R3D.inited;
}

static void uploadPendingControllerGpu() {
    std::vector<uint8_t> bin, texL, texR;
    int idx = 0, tw = 0, th = 0;
    {
        std::lock_guard<std::mutex> lk(R3D.ctrlMtx);
        if (!R3D.ctrlPending) return;
        R3D.ctrlPending = false;
        idx = R3D.ctrlIdx;
        bin = std::move(R3D.pendingBin);
        tw = R3D.pendingTw; th = R3D.pendingTh;
        texL = std::move(R3D.pendingTexL); texR = std::move(R3D.pendingTexR);
    }
    if (bin.size() < 16 || memcmp(bin.data(), "V40E", 4) != 0) return;
    const uint8_t *p = bin.data() + 4, *end = bin.data() + bin.size();
    for (int h = 0; h < 2; h++) {
        if (p + 8 > end) return;
        uint32_t nv = rd<uint32_t>(p), ni = rd<uint32_t>(p);
        if (p + nv * 36 + ni * 2 > end) return;
        CtrlGpuMesh &m = R3D.mesh[h];
        if (!m.vao) glGenVertexArrays(1, &m.vao);
        if (!m.vbo) glGenBuffers(1, &m.vbo);
        if (!m.ibo) glGenBuffers(1, &m.ibo);
        m.count = (int) ni;
        glBindVertexArray(m.vao);
        glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
        glBufferData(GL_ARRAY_BUFFER, nv * 36, p, GL_STATIC_DRAW);
        p += nv * 36;
        glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 36, (void *) 0);
        glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 36, (void *) 12);
        glEnableVertexAttribArray(2); glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 36, (void *) 24);
        glEnableVertexAttribArray(3); glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, 36, (void *) 32);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, ni * 2, p, GL_STATIC_DRAW);
        p += ni * 2;
    }
    glBindVertexArray(0);
    if (p + 14 * 12 <= end)
        for (int h = 0; h < 2; h++)
            for (int k = 0; k < 7; k++)
                R3D.pivot[h][k] = {rd<float>(p), rd<float>(p), rd<float>(p)};
    for (int h = 0; h < 2; h++) {
        if (!R3D.tex[h]) glGenTextures(1, &R3D.tex[h]);
        glBindTexture(GL_TEXTURE_2D, R3D.tex[h]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, tw, th, 0, GL_RGBA, GL_UNSIGNED_BYTE, (h == 0 ? texL : texR).data());
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    R3D.loadedCtrlIdx = idx;
    R3D.ctrlReady = true;
}

static void blendJoints(JointPose *dst, const JointPose *a, const JointPose *b, float k, int j0, int j1) {
    for (int j = j0; j <= j1; j++) {
        dst[j].p = vadd(a[j].p, vmul(vsub(b[j].p, a[j].p), k));
        dst[j].q = qnlerp(a[j].q, b[j].q, k);
    }
}

static void updateControllerHandPoses(float dt) {
    if (!R3D.handPosesLoaded) return;
    for (int h = 0; h < 2; h++) {
        const HandState &hd = S.hands[h];
        if (!hd.aimValid && !hd.gripValid) { R3D.handPoseInit[h] = false; continue; }
        const JointPose (*P)[XR_HAND_JOINT_COUNT_EXT] = R3D.handPoses[h];
        JointPose tgt[XR_HAND_JOINT_COUNT_EXT];
        for (int j = 0; j < XR_HAND_JOINT_COUNT_EXT; j++) tgt[j] = P[HP_DEFAULT][j];

        float touchT = (hd.touch[3] > 0.5f || hd.trigger > 0.02f) ? 1.f : 0.f;
        R3D.trigTouchSm[h] += (touchT - R3D.trigTouchSm[h]) * std::min(1.f, dt * 14.f);
        JointPose onTrig[XR_HAND_JOINT_COUNT_EXT];
        blendJoints(onTrig, P[HP_TRIGGER_REST], P[HP_TRIGGER_PULL], hd.trigger, 6, 10);
        blendJoints(tgt, P[HP_POINT], onTrig, R3D.trigTouchSm[h], 6, 10);

        blendJoints(tgt, P[HP_GRIP_REST], P[HP_GRIP_PULL], hd.squeeze, 11, 25);

        bool b1 = hd.touch[0] > 0.5f || hd.press[1] > 0.5f, b2 = hd.touch[1] > 0.5f || hd.press[2] > 0.5f;
        float sx = hd.thumbX, sy = hd.thumbY, mag = std::min(1.f, sqrtf(sx * sx + sy * sy));
        bool stick = hd.touch[2] > 0.5f || hd.press[4] > 0.5f || mag > 0.1f;
        bool pressAny = hd.press[1] > 0.5f || hd.press[2] > 0.5f;
        if (b1 && b2) blendJoints(tgt, P[pressAny ? HP_B12_PRESS : HP_B12_REST], P[pressAny ? HP_B12_PRESS : HP_B12_REST], 0, 2, 5);
        else if (b1) blendJoints(tgt, P[HP_B1_REST], P[HP_B1_PRESS], hd.press[1], 2, 5);
        else if (b2) blendJoints(tgt, P[HP_B2_REST], P[HP_B2_PRESS], hd.press[2], 2, 5);
        else if (stick) {
            float ang = atan2f(sx, sy) * 180.f / 3.14159265f;
            if (ang < 0) ang += 360.f;
            float sec = ang / 45.f;
            int i0 = (int) sec % 8, i1 = (i0 + 1) % 8;
            JointPose dir[XR_HAND_JOINT_COUNT_EXT];
            blendJoints(dir, P[HP_JOY_N + i0], P[HP_JOY_N + i1], sec - floorf(sec), 2, 5);
            blendJoints(tgt, P[HP_JOY_C], dir, mag, 2, 5);
        } else if (h == 0 && hd.press[3] > 0.5f) blendJoints(tgt, P[HP_B3_PRESS], P[HP_B3_PRESS], 0, 2, 5);
        else if (hd.touch[4] > 0.5f) blendJoints(tgt, P[HP_THUMB_REST], P[HP_THUMB_REST], 0, 2, 5);
        else blendJoints(tgt, P[HP_THUMB_UP], P[HP_THUMB_UP], 0, 2, 5);

        JointPose *cur = R3D.curHandPose[h];
        if (!R3D.handPoseInit[h]) {
            for (int j = 0; j < XR_HAND_JOINT_COUNT_EXT; j++) cur[j] = tgt[j];
            R3D.handPoseInit[h] = true;
        } else {
            blendJoints(cur, cur, tgt, std::min(1.f, dt * 22.f), 0, XR_HAND_JOINT_COUNT_EXT - 1);
        }
    }
}

#include "ctrl_grip.h"
/** The frame of the controller models and hand poses in the room. */
static M4 ctrlFrame(const HandState &hd, int h) {
    const CtrlGrip *g = hd.gripValid ? ctrlGrip(h, R3D.loadedCtrlIdx) : nullptr;
    if (g) return trs(vadd(hd.gripPos, vrot(hd.gripRot, g->p)), qmul(hd.gripRot, g->q), v3(1, 1, 1));
    V3 ap = hd.aimValid ? hd.aimPos : hd.gripPos;
    Q4 aq = hd.aimValid ? hd.aimRot : hd.gripRot;
    return trs(vadd(ap, vrot(aq, v3(0, 0, 0.035f))), aq, v3(1, 1, 1));
}

static void draw3DOverlayEye(const M4 &vp, V3 eyePos, float alpha) {
    glViewport(0, 0, OV_EYE_SZ, OV_EYE_SZ);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glClearColor(0.f, 0.f, 0.f, 0.f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_CULL_FACE);

    // 1. Draw both 3D Metulas Controllers (ALL 6 Procrustes-aligned in shared aim space!)
    if (R3D.ctrlReady && alpha > 0.01f) {
        int cm = R3D.loadedCtrlIdx;
        glUseProgram(R3D.progCtrl);
        glUniformMatrix4fv(R3D.uCtVP, 1, GL_FALSE, vp.m);
        glUniform3f(R3D.uCtEye, eyePos.x, eyePos.y, eyePos.z);
        if (cm == 0 || cm == 2) { glUniform3f(R3D.uCtTint, 1.0f, 0.992f, 0.960f); glUniform2f(R3D.uCtMat, 0.16f, 0.12f); }
        else if (cm == 5)       { glUniform3f(R3D.uCtTint, 0.96f, 0.96f, 0.98f);  glUniform2f(R3D.uCtMat, 0.14f, 0.10f); }
        else if (cm == 3)       { glUniform3f(R3D.uCtTint, 1.0f, 1.0f, 1.0f);     glUniform2f(R3D.uCtMat, 0.08f, 0.08f); }
        else                    { glUniform3f(R3D.uCtTint, 1.0f, 1.0f, 1.0f);     glUniform2f(R3D.uCtMat, 0.04f, 0.04f); }
        glUniform1i(R3D.uCtTex, 0);
        glUniform1f(R3D.uCtAlpha, alpha);
        glActiveTexture(GL_TEXTURE0);
        glDisable(GL_BLEND);

        const float deg = 3.14159265f / 180.f;
        for (int h = 0; h < 2; h++) {
            const HandState &hd = S.hands[h];
            if (hd.isBareHand || (!hd.aimValid && !hd.gripValid)) continue;
            M4 m = ctrlFrame(hd, h);
            glUniformMatrix4fv(R3D.uCtModel, 1, GL_FALSE, m.m);
            glBindTexture(GL_TEXTURE_2D, R3D.tex[h]);

            M4 part[7];
            part[0] = ident();
            for (int k = 1; k <= 3; k++) part[k] = trs(v3(0, -0.0016f * hd.press[k], 0), {0, 0, 0, 1}, v3(1, 1, 1));
            auto about = [&](V3 pv, Q4 r, V3 extra) {
                return mmul(trs(vadd(pv, extra), {0, 0, 0, 1}, v3(1, 1, 1)),
                            mmul(trs(v3(0, 0, 0), r, v3(1, 1, 1)), trs(vmul(pv, -1.f), {0, 0, 0, 1}, v3(1, 1, 1))));
            };
            Q4 tilt = (cm == 5)
                    ? qmul(qaxis(v3(0, 0, 1), -hd.thumbX * 6 * deg), qaxis(v3(1, 0, 0), -hd.thumbY * 6 * deg))
                    : qmul(qaxis(v3(0, 0, 1), -hd.thumbX * 20 * deg), qaxis(v3(1, 0, 0), -hd.thumbY * 20 * deg));
            part[4] = about(R3D.pivot[h][4], tilt, v3(0, -0.001f * hd.press[4], 0));
            part[5] = about(R3D.pivot[h][5], qaxis(v3(1, 0, 0), -hd.trigger * 26 * deg), v3(0, 0.0014f * hd.trigger, 0.0024f * hd.trigger));
            float inward = (h == 0) ? -1.f : 1.f;
            part[6] = about(R3D.pivot[h][6], qaxis(v3(0, 1, 0), inward * hd.squeeze * 10 * deg), v3(inward * 0.0024f * hd.squeeze, 0, 0));
            glUniformMatrix4fv(R3D.uCtPart, 7, GL_FALSE, part[0].m);
            glBindVertexArray(R3D.mesh[h].vao);
            glDrawElements(GL_TRIANGLES, R3D.mesh[h].count, GL_UNSIGNED_SHORT, 0);
        }
    }

    // 2. Draw authentic TRANSLUCENT 3D Hands (always shown for bare hand tracking in ALL UIs including Rift/SteamVR blue glass hands!)
    bool anyBare = R3D.bareHandActive[0] || R3D.bareHandActive[1] || S.hands[0].isBareHand || S.hands[1].isBareHand;
    if (alpha > 0.01f && ((S.menuVer != 5 && S.menuVer != 6) || anyBare)) {
        glUseProgram(R3D.progHand);
        glUniformMatrix4fv(R3D.uHaVP, 1, GL_FALSE, vp.m);
        glUniform3f(R3D.uHaEye, eyePos.x, eyePos.y, eyePos.z);
        glUniform1f(R3D.uHaAlpha, alpha);
        bool blueHand = (S.menuVer == 5 || S.menuVer == 6);
        if (blueHand) {
            glUniform3f(R3D.uHaTop, 0.14f, 0.56f, 0.96f);
            glUniform3f(R3D.uHaBottom, 0.04f, 0.22f, 0.55f);
            glUniform1f(R3D.uHaOpacity, 0.42f);
            glUniform4f(R3D.uHaOutline, 0.45f, 0.85f, 1.00f, 0.65f);
        } else {
            glUniform3f(R3D.uHaTop, 0.16f, 0.18f, 0.22f);
            glUniform3f(R3D.uHaBottom, 0.07f, 0.08f, 0.10f);
            glUniform1f(R3D.uHaOpacity, 0.34f);
            glUniform4f(R3D.uHaOutline, 0.78f, 0.85f, 0.96f, 0.46f);
        }
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glEnable(GL_CULL_FACE);

        M4 skin[XR_HAND_JOINT_COUNT_EXT];
        for (int h = 0; h < 2; h++) {
            const HandState &hd = S.hands[h];
            const HandMeshGpu &hm = R3D.handMesh[h];
            if (!hm.ok) continue;
            bool useBare = (hd.isBareHand || (!hd.aimValid && !hd.gripValid)) && R3D.bareHandActive[h];
            bool useCtrl = !blueHand && !useBare && R3D.handPosesLoaded && R3D.handPoseInit[h] && (hd.aimValid || hd.gripValid);
            if (!useCtrl && !useBare) continue;
            if (useCtrl) {
                M4 ctrl = ctrlFrame(hd, h);
                for (int j = 0; j < XR_HAND_JOINT_COUNT_EXT; j++)
                    skin[j] = mmul(mmul(ctrl, trs(R3D.curHandPose[h][j].p, R3D.curHandPose[h][j].q, v3(1, 1, 1))), hm.invBind[j]);
            } else {
                memcpy(skin, R3D.bareSkin[h], sizeof(skin));
            }

            glUniformMatrix4fv(R3D.uHaJ, XR_HAND_JOINT_COUNT_EXT, GL_FALSE, skin[0].m);
            glUniform4f(R3D.uHaFade, hm.fadeDir.x, hm.fadeDir.y, hm.fadeDir.z, hm.fadeStart);
            glUniform4f(R3D.uHaPinch, 0, 0, 0, 0);
            glBindVertexArray(hm.vao);
            glUniform1f(R3D.uHaInflate, 0.f);
            glCullFace(GL_BACK);
            glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
            glDepthMask(GL_TRUE);
            glDrawElements(GL_TRIANGLES, hm.count, GL_UNSIGNED_SHORT, 0);
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            glDepthMask(GL_FALSE);
            glUniform1i(R3D.uHaPass, 0);
            glDrawElements(GL_TRIANGLES, hm.count, GL_UNSIGNED_SHORT, 0);
            glUniform1i(R3D.uHaPass, 1);
            glUniform1f(R3D.uHaInflate, 0.0022f);
            glCullFace(GL_FRONT);
            glDrawElements(GL_TRIANGLES, hm.count, GL_UNSIGNED_SHORT, 0);
            glCullFace(GL_BACK);
        }
        glDisable(GL_CULL_FACE);
        glDepthMask(GL_TRUE);
    }

    // 3. Draw exact Metulas tapered fading laser beam + smooth trigger-reactive cursor dot!
    if (S.laserShow && alpha > 0.01f) {
        struct SV { float x, y, z, u, v, r, g, b, a; };
        glUseProgram(R3D.progShape);
        glUniformMatrix4fv(R3D.uShVP, 1, GL_FALSE, vp.m);
        M4 I = ident();
        glUniformMatrix4fv(R3D.uShModel, 1, GL_FALSE, I.m);
        glUniform1f(R3D.uShAlpha, alpha);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);

        V3 diff = vsub(S.laserB, S.laserA);
        float hitDist = vlen(diff);
        V3 d = hitDist > 1e-4f ? vmul(diff, 1.f / hitDist) : v3(0, 0, -1);
        V3 side = vnorm(vcross(d, vsub(eyePos, S.laserA)));
        bool stBeam = (S.menuVer == 6);
        bool r2Beam = (S.menuVer == 5);
        float maxBeam = stBeam ? (S.laserHit ? std::min(hitDist, 2.2f) : 0.72f)
                      : r2Beam ? (S.laserHit ? std::min(hitDist, 1.8f) : 0.60f)
                      : (S.laserHit ? std::min(hitDist, 0.36f) : 0.28f);
        V3 rayA = vadd(S.laserA, vmul(d, -0.008f));
        V3 rayB = vadd(S.laserA, vmul(d, std::max(0.03f, maxBeam)));
        float w0 = stBeam ? 0.00055f : r2Beam ? 0.00072f : 0.00095f;
        float w1 = stBeam ? 0.00068f : r2Beam ? 0.00088f : 0.0015f;
        V3 p0 = vsub(rayA, vmul(side, w0)), p1 = vadd(rayA, vmul(side, w0));
        V3 p2 = vadd(rayB, vmul(side, w1)), p3 = vsub(rayB, vmul(side, w1));
        float lr = stBeam ? (S.laserActive ? 0.55f : 0.22f) : r2Beam ? (S.laserActive ? 0.35f : 0.55f) : (S.laserActive ? 0.19f : 1.0f);
        float lg = stBeam ? (S.laserActive ? 0.90f : 0.74f) : r2Beam ? (S.laserActive ? 0.78f : 0.85f) : (S.laserActive ? 0.49f : 1.0f);
        float lb = stBeam ? 1.0f : r2Beam ? 1.0f : (S.laserActive ? 0.95f : 1.0f);
        float aEnd = (stBeam || r2Beam) ? (S.laserHit ? 0.52f : 0.0f) : 0.0f;
        SV beam[6] = {
            {p0.x, p0.y, p0.z, 0, 0, lr, lg, lb, stBeam ? 0.78f : 0.62f},
            {p1.x, p1.y, p1.z, 0, 0, lr, lg, lb, stBeam ? 0.78f : 0.62f},
            {p2.x, p2.y, p2.z, 0, 0, lr, lg, lb, aEnd},
            {p0.x, p0.y, p0.z, 0, 0, lr, lg, lb, stBeam ? 0.78f : 0.62f},
            {p2.x, p2.y, p2.z, 0, 0, lr, lg, lb, aEnd},
            {p3.x, p3.y, p3.z, 0, 0, lr, lg, lb, aEnd}
        };
        glUniform1i(R3D.uShMode, 0);
        glBindVertexArray(R3D.dynVao);
        glBindBuffer(GL_ARRAY_BUFFER, R3D.dynVbo);
        glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(beam), beam);
        glDrawArrays(GL_TRIANGLES, 0, 6);

        if (S.dotAlpha > 0.01f) {
            float trigFill = std::max(0.f, std::min(1.f, (S.laserTrigger - 0.03f) / 0.55f));
            float eyeDist = std::max(0.55f, std::min(4.5f, vlen(vsub(S.smoothDotPos, eyePos))));
            float rad = (S.menuVer == 1 ? 0.0076f : stBeam ? 0.0036f : r2Beam ? 0.0046f : 0.0034f) * eyeDist * (S.menuVer == 1 ? (1.0f - 0.10f * trigFill) : (1.0f - 0.17f * trigFill));
            V3 nrm = vnorm(vsub(eyePos, S.smoothDotPos));
            V3 right = vnorm(vcross(v3(0, 1, 0), nrm));
            V3 up = vcross(nrm, right);
            V3 c = vadd(S.smoothDotPos, vmul(nrm, 0.006f));
            V3 c0 = vsub(vsub(c, vmul(right, rad)), vmul(up, rad));
            V3 c1 = vsub(vadd(c, vmul(right, rad)), vmul(up, rad));
            V3 c2 = vadd(vadd(c, vmul(right, rad)), vmul(up, rad));
            V3 c3 = vadd(vsub(c, vmul(right, rad)), vmul(up, rad));
            float da = S.dotAlpha * (0.95f - 0.10f * trigFill);
            float cr = (S.menuVer == 1) ? trigFill : (stBeam ? 0.36f : 1.0f);
            float cg = stBeam ? 0.84f : 1.0f;
            SV dotV[6] = {
                {c0.x, c0.y, c0.z, -1, -1, cr, cg, 1, da},
                {c1.x, c1.y, c1.z,  1, -1, cr, cg, 1, da},
                {c2.x, c2.y, c2.z,  1,  1, cr, cg, 1, da},
                {c0.x, c0.y, c0.z, -1, -1, cr, cg, 1, da},
                {c2.x, c2.y, c2.z,  1,  1, cr, cg, 1, da},
                {c3.x, c3.y, c3.z, -1,  1, cr, cg, 1, da}
            };
            glUniform1i(R3D.uShMode, S.menuVer == 1 ? 2 : 1);
            glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(dotV), dotV);
            glDrawArrays(GL_TRIANGLES, 0, 6);
        }
        glDepthMask(GL_TRUE);
    }
    glBindVertexArray(0);
}

// ---- Swapchains (UI panels + 3D stereo overlay + 2s 3-dot loader) ----
static void ensureSwapchains() {
    if (S.swapchainsReady || !S.sess || S.gfx == GFX_NONE) return;
    initPanelSpecs();
    auto fnEnumFmt = realSym<PFN_xrEnumerateSwapchainFormats>("xrEnumerateSwapchainFormats");
    auto fnCreateSc = realSym<PFN_xrCreateSwapchain>("xrCreateSwapchain");
    auto fnEnumImg = realSym<PFN_xrEnumerateSwapchainImages>("xrEnumerateSwapchainImages");
    if (!fnEnumFmt || !fnCreateSc || !fnEnumImg) return;

    uint32_t nf = 0;
    fnEnumFmt(S.sess, 0, &nf, nullptr);
    std::vector<int64_t> fmts(nf);
    if (nf > 0) fnEnumFmt(S.sess, nf, &nf, fmts.data());
    int64_t pick = 0;
    if (S.gfx == GFX_GLES) {
        const int64_t want[] = {0x8C43, 0x8058};
        for (int64_t w : want) for (int64_t f : fmts) if (f == w && !pick) pick = f;
    } else if (S.gfx == GFX_VULKAN) {
        const int64_t want[] = {43, 37};
        for (int64_t w : want) for (int64_t f : fmts) if (f == w && !pick) pick = f;
    }
    if (!pick && !fmts.empty()) pick = fmts[0];
    S.swapFmt = pick;

    auto mkSc = [&](int w, int h, XrSwapchain &outSc, std::vector<uint32_t> &glV, std::vector<VkImage> &vkV, bool colorAtt) {
        XrSwapchainCreateInfo sci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        sci.usageFlags = XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
        sci.format = pick; sci.sampleCount = 1;
        sci.width = (uint32_t) w; sci.height = (uint32_t) h;
        sci.faceCount = 1; sci.arraySize = 1; sci.mipCount = 1;
        if (XR_FAILED(fnCreateSc(S.sess, &sci, &outSc))) {
            sci.usageFlags = XR_SWAPCHAIN_USAGE_SAMPLED_BIT | (colorAtt ? XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT : XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT);
            if (XR_FAILED(fnCreateSc(S.sess, &sci, &outSc))) return false;
        }
        uint32_t ni = 0; fnEnumImg(outSc, 0, &ni, nullptr);
        if (S.gfx == GFX_GLES) {
            std::vector<XrSwapchainImageOpenGLESKHR> imgs(ni, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
            fnEnumImg(outSc, ni, &ni, (XrSwapchainImageBaseHeader *) imgs.data());
            glV.resize(ni);
            for (uint32_t k = 0; k < ni; k++) glV[k] = imgs[k].image;
        } else if (S.gfx == GFX_VULKAN) {
            std::vector<XrSwapchainImageVulkanKHR> imgs(ni, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR});
            fnEnumImg(outSc, ni, &ni, (XrSwapchainImageBaseHeader *) imgs.data());
            vkV.resize(ni);
            for (uint32_t k = 0; k < ni; k++) vkV[k] = imgs[k].image;
        }
        return true;
    };

    for (int i = 1; i < NP; i++) mkSc(S.panels[i].wpx, S.panels[i].hpx, S.panels[i].sc, S.panels[i].glImgs, S.panels[i].vkImgs, false);
    bool ovOk = true;
    for (int e = 0; e < 2; e++) if (!mkSc(OV_EYE_SZ, OV_EYE_SZ, R3D.ovSc[e], R3D.ovGlImgs[e], R3D.ovVkImgs[e], true)) ovOk = false;
    R3D.ovScReady = ovOk;
    mkSc(320, 128, R3D.loadSc, R3D.loadGlImgs, R3D.loadVkImgs, false);
    mkSc(16, 16, R3D.blackSc, R3D.blackGlImgs, R3D.blackVkImgs, false);
    if (gGameWalls) mkSc(WALL_W, WALL_H, R3D.wallSc, R3D.wallGlImgs, R3D.wallVkImgs, false);
    R3D.blackUploaded = R3D.wallUploaded = false;
    S.swapchainsReady = true;
}

static void uploadRgbaToSwapchain(XrSwapchain sc, const std::vector<uint32_t> &glImgs, const std::vector<VkImage> &vkImgs,
                                  int w, int h, const uint8_t *rgba) {
    if (!sc || !rgba) return;
    auto fnAcq = realSym<PFN_xrAcquireSwapchainImage>("xrAcquireSwapchainImage");
    auto fnWait = realSym<PFN_xrWaitSwapchainImage>("xrWaitSwapchainImage");
    auto fnRel = realSym<PFN_xrReleaseSwapchainImage>("xrReleaseSwapchainImage");
    if (!fnAcq || !fnWait || !fnRel) return;
    uint32_t idx = 0;
    XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    if (XR_FAILED(fnAcq(sc, &ai, &idx))) return;
    XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wi.timeout = 100000000LL;
    if (XR_SUCCEEDED(fnWait(sc, &wi))) {
        if (S.gfx == GFX_GLES && idx < glImgs.size()) {
            GLint prevTex = 0, prevAlign = 4, prevRow = 0, prevSkipRow = 0, prevSkipPx = 0;
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
            glGetIntegerv(GL_UNPACK_ALIGNMENT, &prevAlign);
            glGetIntegerv(GL_UNPACK_ROW_LENGTH, &prevRow);
            glGetIntegerv(GL_UNPACK_SKIP_ROWS, &prevSkipRow);
            glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &prevSkipPx);
            glBindTexture(GL_TEXTURE_2D, glImgs[idx]);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
            glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
            glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
            size_t rowBytes = (size_t) w * 4;
            std::vector<uint8_t> flipped((size_t) h * rowBytes);
            for (int r = 0; r < h; r++)
                memcpy(flipped.data() + (size_t) (h - 1 - r) * rowBytes, rgba + (size_t) r * rowBytes, rowBytes);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, flipped.data());
            glPixelStorei(GL_UNPACK_ALIGNMENT, prevAlign);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, prevRow);
            glPixelStorei(GL_UNPACK_SKIP_ROWS, prevSkipRow);
            glPixelStorei(GL_UNPACK_SKIP_PIXELS, prevSkipPx);
            glBindTexture(GL_TEXTURE_2D, (GLuint) prevTex);
        } else if (S.gfx == GFX_VULKAN && idx < vkImgs.size()) {
            vkUploadImage(vkImgs[idx], w, h, rgba, false);
        }
    }
    XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    fnRel(sc, &ri);
}

static void uploadPanelIfDirty(ShimPanel &p) {
    if (!p.sc) return;
    auto fnAcq = realSym<PFN_xrAcquireSwapchainImage>("xrAcquireSwapchainImage");
    auto fnWait = realSym<PFN_xrWaitSwapchainImage>("xrWaitSwapchainImage");
    auto fnRel = realSym<PFN_xrReleaseSwapchainImage>("xrReleaseSwapchainImage");
    if (!fnAcq || !fnWait || !fnRel) return;

    {
        std::lock_guard<std::mutex> lk(p.mtx);
        if (!p.dirty || p.cpuBuf.empty()) return;
    }

    XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    uint32_t idx = 0;
    if (XR_FAILED(fnAcq(p.sc, &ai, &idx))) return;
    XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wi.timeout = 50000000LL;
    if (XR_SUCCEEDED(fnWait(p.sc, &wi))) {
        static std::vector<uint8_t> gSubCopy, gFlipped;
        int y0 = 0, y1 = -1;
        bool wasInit = false;
        size_t copyBytes = 0;
        {
            std::lock_guard<std::mutex> lk(p.mtx);
            if (!p.cpuBuf.empty()) {
                uint32_t slot = idx < 8 ? idx : 0;
                wasInit = p.imgInit[slot];
                if (!wasInit) {
                    y0 = 0; y1 = p.hpx - 1;
                } else if (p.dirtyY1[slot] >= p.dirtyY0[slot]) {
                    y0 = std::max(0, std::min(p.hpx - 1, p.dirtyY0[slot]));
                    y1 = std::max(y0, std::min(p.hpx - 1, p.dirtyY1[slot]));
                }
                p.dirtyY0[slot] = 0; p.dirtyY1[slot] = -1;
                p.imgInit[slot] = true;
                bool anyLeft = false;
                size_t nImgs = (S.gfx == GFX_GLES) ? p.glImgs.size() : p.vkImgs.size();
                for (size_t k = 0; k < nImgs && k < 8; k++) {
                    if (p.dirtyY1[k] >= p.dirtyY0[k]) { anyLeft = true; break; }
                }
                p.dirty = anyLeft;
                if (y1 >= y0) {
                    size_t rowBytes = (size_t) p.wpx * 4;
                    size_t rows = (size_t) (y1 - y0 + 1);
                    copyBytes = rows * rowBytes;
                    if (gSubCopy.size() < copyBytes) gSubCopy.resize(copyBytes);
                    memcpy(gSubCopy.data(), p.cpuBuf.data() + (size_t) y0 * rowBytes, copyBytes);
                }
            }
        }
        if (copyBytes > 0) {
            int rows = y1 - y0 + 1;
            if (S.gfx == GFX_GLES && idx < p.glImgs.size()) {
                GLint prevTex = 0, prevAlign = 4, prevRow = 0, prevSkipRow = 0, prevSkipPx = 0;
                glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
                glGetIntegerv(GL_UNPACK_ALIGNMENT, &prevAlign);
                glGetIntegerv(GL_UNPACK_ROW_LENGTH, &prevRow);
                glGetIntegerv(GL_UNPACK_SKIP_ROWS, &prevSkipRow);
                glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &prevSkipPx);
                glBindTexture(GL_TEXTURE_2D, p.glImgs[idx]);
                glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
                glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
                glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
                glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
                size_t rowBytes = (size_t) p.wpx * 4;
                if (gFlipped.size() < copyBytes) gFlipped.resize(copyBytes);
                for (int r = 0; r < rows; r++)
                    memcpy(gFlipped.data() + (size_t) (rows - 1 - r) * rowBytes, gSubCopy.data() + (size_t) r * rowBytes, rowBytes);
                int glY = p.hpx - 1 - y1;
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, glY, p.wpx, rows, GL_RGBA, GL_UNSIGNED_BYTE, gFlipped.data());
                glPixelStorei(GL_UNPACK_ALIGNMENT, prevAlign);
                glPixelStorei(GL_UNPACK_ROW_LENGTH, prevRow);
                glPixelStorei(GL_UNPACK_SKIP_ROWS, prevSkipRow);
                glPixelStorei(GL_UNPACK_SKIP_PIXELS, prevSkipPx);
                glBindTexture(GL_TEXTURE_2D, (GLuint) prevTex);
            } else if (S.gfx == GFX_VULKAN && idx < p.vkImgs.size()) {
                if (initVulkanUploader()) {
                    size_t rowBytes = (size_t) p.wpx * 4, bytes = rowBytes * (size_t) rows;
                    if (bytes <= S.vk.stageCap) {
                        memcpy(S.vk.stagePtr, gSubCopy.data(), bytes);
                        S.vk.ResetCommandBuffer(S.vk.cmd, 0);
                        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
                        S.vk.BeginCommandBuffer(S.vk.cmd, &bi);
                        VkImageMemoryBarrier toDst{
                            VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr,
                            wasInit ? (VkAccessFlags) VK_ACCESS_SHADER_READ_BIT : (VkAccessFlags) 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                            wasInit ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, p.vkImgs[idx], {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}
                        };
                        S.vk.CmdPipelineBarrier(S.vk.cmd,
                            wasInit ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &toDst);
                        VkBufferImageCopy cp{};
                        cp.bufferRowLength = (uint32_t) p.wpx; cp.bufferImageHeight = (uint32_t) rows;
                        cp.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                        cp.imageOffset = {0, y0, 0};
                        cp.imageExtent = {(uint32_t) p.wpx, (uint32_t) rows, 1};
                        S.vk.CmdCopyBufferToImage(S.vk.cmd, S.vk.stageBuf, p.vkImgs[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cp);
                        VkImageMemoryBarrier toRead{
                            VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, p.vkImgs[idx], {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}
                        };
                        S.vk.CmdPipelineBarrier(S.vk.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &toRead);
                        S.vk.EndCommandBuffer(S.vk.cmd);
                        S.vk.ResetFences(S.vk.dev, 1, &S.vk.fence);
                        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 0, nullptr, nullptr, 1, &S.vk.cmd, 0, nullptr};
                        if (S.vk.QueueSubmit(S.vk.queue, 1, &si, S.vk.fence) == VK_SUCCESS)
                            S.vk.WaitForFences(S.vk.dev, 1, &S.vk.fence, VK_TRUE, 500000000ULL);
                    }
                }
            }
        }
    }
    XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    fnRel(p.sc, &ri);
}

// ---- Smooth 3-loading-dots frame generator (identical to Metulas's slow fading Quest 3 dots!) ----
static void uploadThreeDotsFrame(float elapsedSec, float fadeAlpha) {
    if (!R3D.blackUploaded && R3D.blackSc) {
        std::vector<uint8_t> blk(16 * 16 * 4, 0);
        for (size_t i = 3; i < blk.size(); i += 4) blk[i] = 255;
        uploadRgbaToSwapchain(R3D.blackSc, R3D.blackGlImgs, R3D.blackVkImgs, 16, 16, blk.data());
        R3D.blackUploaded = true;
    }
    if (!R3D.loadSc) return;
    const int W = 320, H = 128;
    std::vector<uint8_t> img((size_t) W * H * 4, 0);
    // Smooth wave passing across the 3 dots (exact match to Metulas Shell.java 1.35x slow smooth cross-fade!)
    float phase = fmodf(elapsedSec * 1.35f, 3.0f);
    const float cx[3] = {104.f, 160.f, 216.f}, cy = 64.f;
    for (int d = 0; d < 3; d++) {
        float dist = fabsf(phase - (float) d);
        if (dist > 1.5f) dist = 3.0f - dist;
        float t = std::min(1.f, dist / 1.15f);
        float w = powf(0.5f * (1.f + cosf(t * 3.14159265f)), 1.35f);
        float bright = (0.30f + 0.70f * w) * fadeAlpha;
        float rad = 13.5f + 4.5f * w;
        int x0 = std::max(0, (int) (cx[d] - rad - 2)), x1 = std::min(W - 1, (int) (cx[d] + rad + 2));
        int y0 = std::max(0, (int) (cy - rad - 2)), y1 = std::min(H - 1, (int) (cy + rad + 2));
        for (int y = y0; y <= y1; y++) {
            for (int x = x0; x <= x1; x++) {
                float r = sqrtf((x - cx[d]) * (x - cx[d]) + (y - cy) * (y - cy));
                if (r < rad + 1.5f) {
                    float aa = std::max(0.f, std::min(1.f, (rad + 0.7f - r) / 1.4f));
                    uint8_t v = (uint8_t) std::min(255.f, 255.f * bright * aa);
                    uint8_t *px = &img[((size_t) y * W + x) * 4];
                    px[0] = v; px[1] = v; px[2] = v; px[3] = (uint8_t) std::min(255.f, 255.f * aa * fadeAlpha);
                }
            }
        }
    }
    uploadRgbaToSwapchain(R3D.loadSc, R3D.loadGlImgs, R3D.loadVkImgs, W, H, img.data());
}

// ---- Poll real Quest OpenXR bare hands every frame -> drives BOTH the game AND Metulas in-game menu! ----
static inline float clamp01(float v) { return v < 0.f ? 0.f : (v > 1.f ? 1.f : v); }

static void pollBareHands(XrTime t, float dtFallback) {
    if (!R3D.fnLocateHands || !S.localSpace || t == 0) return;
    std::lock_guard<std::mutex> blk(S.bareMtx);
    if (t == S.lastBareTime) return;
    S.lastBareTime = t;
    int64_t nowMs = monotonicMs();
    float dt = (S.lastBareMs > 0) ? std::max(0.004f, std::min(0.05f, (nowMs - S.lastBareMs) * 0.001f)) : dtFallback;
    S.lastBareMs = nowMs;
    auto fnLoc = realSym<PFN_xrLocateSpace>("xrLocateSpace");
    V3 headP{0, 1.5f, 0}; Q4 headQ{0, 0, 0, 1};
    bool headOk = false;
    if (fnLoc && S.viewSpace) {
        XrSpaceLocation hl{XR_TYPE_SPACE_LOCATION};
        if (XR_SUCCEEDED(fnLoc(S.viewSpace, S.localSpace, t, &hl)) && (hl.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT)) {
            headP = {hl.pose.position.x, hl.pose.position.y, hl.pose.position.z};
            headQ = {hl.pose.orientation.x, hl.pose.orientation.y, hl.pose.orientation.z, hl.pose.orientation.w};
            headOk = true;
        }
    }
    V3 headFwd = vrot(headQ, v3(0, 0, -1));
    V3 headFwdH = vnorm(v3(headFwd.x, 0.f, headFwd.z));
    V3 headRightH = vnorm(vcross(headFwdH, v3(0, 1, 0)));

    bool anyTransition = false;
    for (int h = 0; h < 2; h++) {
        BareHandState &bh = S.bare[h];
        bool wasActive = bh.active;
        if (!R3D.handTracker[h]) {
            R3D.bareHandActive[h] = false;
            bh.active = false;
            continue;
        }
        XrHandJointLocationEXT jl[XR_HAND_JOINT_COUNT_EXT]{};
        XrHandJointLocationsEXT locs{XR_TYPE_HAND_JOINT_LOCATIONS_EXT};
        locs.jointCount = XR_HAND_JOINT_COUNT_EXT;
        locs.jointLocations = jl;
        XrHandJointsLocateInfoEXT li{XR_TYPE_HAND_JOINTS_LOCATE_INFO_EXT};
        li.baseSpace = S.localSpace;
        li.time = t;
        bool located = XR_SUCCEEDED(R3D.fnLocateHands(R3D.handTracker[h], &li, &locs)) && locs.isActive;
        // If a non-predicted timestamp briefly misses, retry once with the latest predictedDisplayTime!
        if (!located && S.lastDisplayTime > 0 && t != S.lastDisplayTime) {
            li.time = S.lastDisplayTime;
            located = XR_SUCCEEDED(R3D.fnLocateHands(R3D.handTracker[h], &li, &locs)) && locs.isActive;
        }
        constexpr XrSpaceLocationFlags kValidPose = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
        bool palmValid  = located && ((jl[XR_HAND_JOINT_PALM_EXT].locationFlags  & kValidPose) == kValidPose);
        bool wristValid = located && ((jl[XR_HAND_JOINT_WRIST_EXT].locationFlags & kValidPose) == kValidPose);
        // Check if real physical Touch controller was picked back up (so handover back to Touch is instant,
        // while brief hand camera dropouts during fast swings NEVER disconnect Touch emulation!)
        bool realTouchPickedUp = false;
        if (fnLoc && S.sGrip[h] && S.localSpace) {
            XrSpaceLocation cl{XR_TYPE_SPACE_LOCATION};
            if (XR_SUCCEEDED(fnLoc(S.sGrip[h], S.localSpace, t, &cl))
                    && (cl.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT)
                    && (cl.locationFlags & XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT)) {
                realTouchPickedUp = true;
            }
        }
        if ((!palmValid && !wristValid) || realTouchPickedUp) {
            // While Touch controllers are NOT picked up, hold bare hand active up to 2.5s across fast arm swings
            // outside Quest 2's camera FOV (with short momentum carry for 110ms then smooth hold) -> zero disconnects!
            int64_t lostMs = nowMs - bh.lastSeenMs;
            if (!realTouchPickedUp && wasActive && lostMs < 2500) {
                if (lostMs < 110) {
                    V3 step = vmul(bh.linVel, dt * 0.65f);
                    bh.gripPos = vadd(bh.gripPos, step);
                    bh.aimPos  = vadd(bh.aimPos,  step);
                }
                bh.linVel = vmul(bh.linVel, 0.78f);
                continue;
            }
            R3D.bareHandActive[h] = false;
            bh.active = false;
            bh.stickOrigValid = false;
            bh.hasPrevPos = false;
            if (wasActive) {
                anyTransition = true;
                SLOGI("Bare hand %d INACTIVE (%s) -> returning control to Touch controllers",
                      h, realTouchPickedUp ? "Touch controller picked up" : "hand out of view >2.5s");
            }
            continue;
        }
        R3D.bareHandActive[h] = true;
        if (R3D.handMesh[h].ok) {
            for (int j = 0; j < XR_HAND_JOINT_COUNT_EXT; j++) {
                const XrPosef &jp = jl[j].pose;
                R3D.bareSkin[h][j] = mmul(trs({jp.position.x, jp.position.y, jp.position.z},
                                              {jp.orientation.x, jp.orientation.y, jp.orientation.z, jp.orientation.w}, v3(1, 1, 1)),
                                          R3D.handMesh[h].invBind[j]);
            }
        }
        auto jPos = [&](int idx) -> V3 {
            const XrVector3f &p = jl[idx].pose.position;
            return {p.x, p.y, p.z};
        };
        auto jRot = [&](int idx) -> Q4 {
            const XrQuaternionf &q = jl[idx].pose.orientation;
            return {q.x, q.y, q.z, q.w};
        };
        V3 palmP; Q4 palmQ;
        if (palmValid) {
            palmP = jPos(XR_HAND_JOINT_PALM_EXT);
            palmQ = jRot(XR_HAND_JOINT_PALM_EXT);
        } else {
            // Wrist fallback when tight fist / fast swing momentarily drops palm joint validity
            palmQ = jRot(XR_HAND_JOINT_WRIST_EXT);
            palmP = vadd(jPos(XR_HAND_JOINT_WRIST_EXT), vrot(palmQ, v3(0.f, 0.f, -0.060f)));
        }
        V3 idxProx = jPos(XR_HAND_JOINT_INDEX_PROXIMAL_EXT);
        V3 thumbTip = jPos(XR_HAND_JOINT_THUMB_TIP_EXT);
        V3 idxTip   = jPos(XR_HAND_JOINT_INDEX_TIP_EXT);
        V3 midTip   = jPos(XR_HAND_JOINT_MIDDLE_TIP_EXT);
        V3 ringTip  = jPos(XR_HAND_JOINT_RING_TIP_EXT);
        V3 litTip   = jPos(XR_HAND_JOINT_LITTLE_TIP_EXT);

        BareHandState nxt = bh;
        nxt.active = true;
        nxt.lastSeenMs = nowMs;
        if (nxt.hasPrevPos && dt > 0.002f) {
            V3 rawV = vmul(vsub(palmP, nxt.prevGripPos), 1.f / dt);
            nxt.linVel = vadd(vmul(nxt.linVel, 0.45f), vmul(rawV, 0.55f));
        } else {
            nxt.linVel = {0, 0, 0};
        }
        nxt.prevGripPos = palmP;
        nxt.hasPrevPos = true;
        nxt.palmRot = palmQ;
        nxt.gripPos = palmP;
        // Exact OpenXR XR_HAND_JOINT_PALM_EXT -> Oculus Touch /input/grip/pose frame alignment:
        // OpenXR PALM has +Y out of back of hand, -Z along fingers, +X medial(L)/lateral(R).
        // Touch GRIP has +Y up toward thumb, -Z forward along fingers, +X right:
        //   Left hand:  rotate -90 deg around Z  (grip +Y = palm +X [thumb], grip +X = palm -Y [palm out -> right])
        //   Right hand: rotate +90 deg around Z  (grip +Y = palm -X [thumb], grip +X = palm +Y [back out -> right])
        nxt.gripRot = qmul(palmQ, qaxis(v3(0, 0, 1), (h == 0) ? -1.5707963f : 1.5707963f));

        V3 palmFwd = vrot(palmQ, v3(0, 0, -1));
        V3 palmUp  = vrot(palmQ, v3(0, 1, 0));
        V3 aimDir = palmFwd;
        if (headOk) {
            V3 shoulder = vadd(headP, vadd(vmul(headRightH, (h == 0) ? -0.17f : 0.17f), v3(0.f, -0.18f, 0.f)));
            V3 shRay = vnorm(vsub(palmP, shoulder));
            aimDir = vnorm(vadd(vmul(palmFwd, 0.45f), vmul(shRay, 0.55f)));
        }
        nxt.aimPos = vadd(idxProx, vmul(aimDir, 0.015f));
        nxt.aimRot = qLookAt(aimDir, palmUp);

        // Trigger: BOTH thumb-index pinch AND index finger curl into palm (for fist clench in Gorilla Tag / Kord!)
        float dIdxPinch = vlen(vsub(thumbTip, idxTip));
        float dIdxCurl  = vlen(vsub(idxTip, palmP));
        nxt.pinchStrict = clamp01((0.044f - dIdxPinch) / 0.022f);
        float trigCurl  = clamp01((0.084f - dIdxCurl)  / 0.030f);
        nxt.trigger     = std::max(nxt.pinchStrict, trigCurl);

        // Grip/Squeeze: middle + ring + pinky finger curl into palm (smoothly hits 1.0 when clenching fist!)
        float avgCurl = (vlen(vsub(midTip, palmP)) + vlen(vsub(ringTip, palmP)) + vlen(vsub(litTip, palmP))) / 3.f;
        nxt.squeeze = clamp01((0.095f - avgCurl) / 0.036f);

        // Thumb capacitive touch: thumb tucked near index knuckle OR fist clenched
        nxt.thumbTouch = (vlen(vsub(thumbTip, idxProx)) < 0.046f) || (nxt.squeeze > 0.55f);

        nxt.btn1 = (vlen(vsub(thumbTip, midTip)) < 0.024f) && (nxt.pinchStrict < 0.65f);
        nxt.btn2 = (vlen(vsub(thumbTip, ringTip)) < 0.024f) && (nxt.pinchStrict < 0.65f);

        nxt.pinkyPinch = (vlen(vsub(thumbTip, litTip)) < 0.026f) && (nxt.pinchStrict < 0.65f);
        if (nxt.pinkyPinch) {
            if (!nxt.stickOrigValid) { nxt.stickOrigin = palmP; nxt.stickOrigValid = true; }
            V3 delta = vsub(palmP, nxt.stickOrigin);
            nxt.stickX = std::max(-1.f, std::min(1.f, vdot(delta, headRightH) / 0.095f));
            nxt.stickY = std::max(-1.f, std::min(1.f, vdot(delta, headFwdH)   / 0.095f));
        } else {
            nxt.stickOrigValid = false;
            nxt.stickX = 0.f; nxt.stickY = 0.f;
        }
        bh = nxt;
        if (!wasActive) {
            anyTransition = true;
            SLOGI("Bare hand %d ACTIVE -> driving game hands directly! (gameActs=%zu gameSpaces=%zu pos=%.2f,%.2f,%.2f)",
                  h, S.gameActs.size(), S.gameSpaces.size(), bh.gripPos.x, bh.gripPos.y, bh.gripPos.z);
        }
    }
    if (anyTransition) S.profChangedPending.store(true);

    // Authentic Quest Hand-Tracking System Menu Gesture: Left OPEN palm facing eyes + strict thumb-index pinch toggles Metulas Menu!
    if (S.bare[0].active && headOk && S.authVerified.load() && S.ipcConnected.load()) {
        V3 palmDown = vrot(S.bare[0].palmRot, v3(0, -1, 0));
        V3 toHead = vnorm(vsub(headP, S.bare[0].gripPos));
        bool palmFacingFace = vdot(palmDown, toHead) > 0.62f;
        bool pinching = (S.bare[0].pinchStrict > 0.78f) && (S.bare[0].squeeze < 0.35f);
        if (palmFacingFace && pinching) {
            S.menuGestureHold += dt;
            if (S.menuGestureHold >= 0.35f && !S.menuGestureLatched) {
                S.menuGestureLatched = true;
                bool nowOpen = !S.menuOpen.load();
                S.menuOpen.store(nowOpen);
                S.dragPanel = -1;
                if (nowOpen) { S.uiValid = false; S.smoothDotInit = false; S.dotAlpha = 0.f; }
                uint8_t op = nowOpen ? 1 : 0;
                ipcSend(2, &op, 1);
                SLOGI("Left palm-pinch gesture -> %s Metulas 3D Menu", nowOpen ? "Opened" : "Closed");
            }
        } else {
            S.menuGestureHold = 0.f;
            if (!pinching) S.menuGestureLatched = false;
        }
    } else {
        S.menuGestureHold = 0.f;
        S.menuGestureLatched = false;
    }
}

static BareHandState snapshotBareHand(int h) {
    std::lock_guard<std::mutex> blk(S.bareMtx);
    return (h >= 0 && h < 2) ? S.bare[h] : BareHandState{};
}

static XrResult XRAPI_PTR shim_xrLocateHandJointsEXT(XrHandTrackerEXT handTracker, const XrHandJointsLocateInfoEXT *locateInfo, XrHandJointLocationsEXT *locations) {
    // Keep libOVRPlugin.so locked in Touch Controller mode! Suppress its private hand tracker so it never
    // switches ActiveController from LTouch/RTouch to Hands while our shim drives Touch controllers from real bare hands.
    if (handTracker != R3D.handTracker[0] && handTracker != R3D.handTracker[1]) {
        if (locations) {
            locations->isActive = XR_FALSE;
            if (locations->jointLocations) {
                for (uint32_t i = 0; i < locations->jointCount; i++) locations->jointLocations[i].locationFlags = 0;
            }
            // Also clear chained XR_FB_hand_tracking_aim state so OVRPlugin sees zero aim pinch / hand active flags
            for (auto *cur = reinterpret_cast<XrBaseOutStructure *>(locations->next); cur; cur = cur->next) {
                if ((int) cur->type == 1000111001) { // XR_TYPE_HAND_TRACKING_AIM_STATE_FB
                    struct AimStateMin { XrStructureType type; void *next; uint64_t status; };
                    reinterpret_cast<AimStateMin *>(cur)->status = 0;
                }
            }
        }
        if (!S.loggedSuppressHt) {
            S.loggedSuppressHt = true;
            SLOGI("Suppressed game's native xrLocateHandJointsEXT so OVRPlugin stays in Touch Controller mode!");
        }
        return XR_SUCCESS;
    }
    return R3D.fnLocateHands ? R3D.fnLocateHands(handTracker, locateInfo, locations) : XR_ERROR_FUNCTION_UNSUPPORTED;
}

#ifdef METULAS_TEST
static bool steamFlip() { char v[92] = ""; return __system_property_get("debug.metulas.flip", v) > 0 && v[0] == '1'; }
#define STEAM_FLIP steamFlip()
#else
#define STEAM_FLIP false
#endif
#include "steam_game.h"
#ifdef METULAS_TEST
#include "test_hand.h"
#endif

// ---- Actions, Dragging, Haptics, & Panel Animation Tick ----
static std::atomic<bool> gAskMenu{false};
/** Tells Metulas that the menu is open. Valve's page puts its windows in front of the head, so it hears first where that is. */
static void sayMenuOpen(XrTime t) {
    if (S.menuVer == 6 && !gPhone && t > 0) steamSend(t);
    uint8_t op = 1; ipcSend(2, &op, 1);
}
static void toggleMenuInGame(XrTime t) {
    bool next = !S.menuOpen.load();
    S.lastLocalMs = monotonicMs();
    S.menuOpen.store(next);
    if (next) {
        placeUiInFrontOfHead(t);
        S.smoothDotInit = false;
        S.dotAlpha = 0.f;
    }
    S.dragPanel = -1;
    if (next) sayMenuOpen(t);
    else { uint8_t op = 0; ipcSend(2, &op, 1); }
    S.openedAtMs = next ? (int64_t) monotonicMs() : 0;
    SLOGI("In-game Metulas 3D Menu toggled -> %s", next ? "OPEN" : "CLOSED");
}
#ifdef METULAS_RUNTIME
static int linkAsk(int toggle) {
    if (!S.authVerified.load() || !S.ipcConnected.load() || !S.sess || !S.actionsAttached || monotonicMs() - S.lastEndFrameMs > 1500) return 0;     // no Metulas, or a game that shows nothing right now
    if (S.menuVer == 6) return 3;           // Valve's own pages: Metulas lays them over the game itself
    bool open = S.menuOpen.load();
    if (toggle) { gAskMenu.store(true); open = !open; }
    return open ? 2 : 1;
}
static bool linkHit(const float from[3], const float dir[3]) {
    if (!S.menuOpen.load() || !S.uiValid) return false;
    const V3 o = {from[0], from[1], from[2]}, d = vnorm({dir[0], dir[1], dir[2]});
    for (int p : {P_KEY, P_DOCK, P_MAIN, P_LEFT, P_RIGHT}) {
        float dd, px, py; V3 hp;
        if (S.panels[p].alpha > 0.25f && rayPanel(p, o, d, dd, px, py, hp) && hitInSolid(p, px, py)) return true;
    }
    return false;
}
static void linkUp() {
    gLink.ask = linkAsk; gLink.hit = linkHit;
#ifdef FAKE_HEADSET
    return;
#endif
    if (auto f = realSym<void (*)(MenuLink *)>(METULAS_MENU_LINK)) { f(&gLink); gPhone = gLink.shown && gLink.hands; }
}
#endif

static void tickShimFrame(XrTime t, float dt) {
    if (gAskMenu.exchange(false) && S.authVerified.load()) toggleMenuInGame(t);
#ifdef METULAS_RUNTIME
    if (gPhone) { static bool was = false; const bool now = S.menuOpen.load(); if (now != was) gLink.shown(was = now); }
#endif
    pollBareHands(t, dt);
    auto fnBool = realSym<PFN_xrGetActionStateBoolean>("xrGetActionStateBoolean");
    auto fnFloat = realSym<PFN_xrGetActionStateFloat>("xrGetActionStateFloat");
    auto fnLoc = realSym<PFN_xrLocateSpace>("xrLocateSpace");

    // 1. Poll Left Menu toggle whenever actions are attached (ONLY if Metulas host auth verified!)
    if (S.actionsAttached && S.sess && fnBool && S.aMenu) {
        XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
        XrActionStateBoolean sb{XR_TYPE_ACTION_STATE_BOOLEAN};
        gi.action = S.aMenu;
        if (XR_SUCCEEDED(fnBool(S.sess, &gi, &sb)) && sb.isActive) {
            bool down = sb.currentState == XR_TRUE;
            S.hands[0].press[3] = down ? 1.f : 0.f;
            if (down && !S.prevMenuDown && !gPhone && S.authVerified.load()) {        // on a phone this button stays the game's; Metulas has its own
                if (V1_GOES_HOME && (S.menuVer == 3 || S.menuVer == 4)) {
                    // Launch 2019 Quest v1: never open in-game overlay — silently capture game frame & open Paused card in Home!
                    S.menuOpen.store(false);
                    S.v1ReturnSent.store(false);
                    S.v1PauseShotPending.store(true);
                    pthread_t wt = 0;
                    auto fnWatch = [](void *) -> void * {
                        usleep(140000);
                        if (!S.v1ReturnSent.exchange(true)) {
                            S.v1PauseShotPending.store(false);
                            {
                                std::lock_guard<std::mutex> lk(gCap.v1CacheMtx);
                                if (gCap.v1CachePkt.size() > 5) ipcSend(20, gCap.v1CachePkt.data(), (uint32_t) gCap.v1CachePkt.size());
                            }
                            uint8_t op = 2; ipcSend(2, &op, 1);
                            triggerV1ReturnToHomeAsync();
                        }
                        return nullptr;
                    };
                    if (pthread_create(&wt, nullptr, fnWatch, nullptr) == 0) pthread_detach(wt);
                    SLOGI("v1 Left Menu -> Silent game snapshot + return to Home");
                } else {
                    toggleMenuInGame(t);
                }
            }
            S.prevMenuDown = down;
        }
    }

    // 2. Always advance menu open/close & per-panel animations smoothly (even during loading!)
    bool open = S.menuOpen.load() && S.authVerified.load();
    float tgtMenu = open ? 1.f : 0.f;
    S.menuAnim += (tgtMenu - S.menuAnim) * (1.f - expf(-dt * (open ? 18.f : 22.f)));
    if (fabsf(tgtMenu - S.menuAnim) < 0.004f) S.menuAnim = tgtMenu;

    for (int i = 1; i < NP; i++) {
        ShimPanel &p = S.panels[i];
        float ta = open ? p.targetAlpha : 0.f;
        if (fabsf(ta - p.alpha) < 0.003f) p.alpha = ta;
        else p.alpha += (ta - p.alpha) * (1.f - expf(-dt * 20.f));
        float mk = 1.f - expf(-dt * 16.f);
        p.pos = vadd(p.pos, vmul(vsub(p.tpos, p.pos), mk));
        p.rot = qnlerp(p.rot, p.trot, mk);
        p.scale += (p.tscale - p.scale) * mk;
    }

    if (S.dragPanel < 0 && gRelayout.exchange(false)) updateWindowHomes(false);

    // Float P_TOAST above active window or Dock (exact main.cpp!)
    {
        int anchor = S.panels[P_MAIN].alpha > 0.05f ? P_MAIN
                   : S.panels[P_LEFT].alpha > 0.05f ? P_LEFT
                   : S.panels[P_RIGHT].alpha > 0.05f ? P_RIGHT : P_DOCK;
        const ShimPanel &A = S.panels[anchor];
        float fh = A.uh > 0 ? A.uh / (float) A.hpx : 1.f;
        float yUp = (anchor == P_DOCK) ? 0.17f : (A.hm * fh * 0.5f + 0.085f);
        Home th = {vadd(A.pos, vrot(A.rot, v3(0, yUp * A.scale, 0.02f))), A.rot, A.scale};
        setPose(S.panels[P_TOAST], th);
        setTarget(S.panels[P_TOAST], th);
    }

    if (!open && S.menuAnim <= 0.01f) {
        S.laserShow = false;
        S.dotAlpha = 0.f;
        S.uiValid = false;
        S.dragPanel = -1;
        gSteam.on = false; gSteam.n = 0; steamShow();
        return;
    }
    if (!S.uiValid) placeUiInFrontOfHead(t);

    // 3. Poll full 2-hand controller poses, buttons, and capacitive touches (when attached) + bare hand fallback!
    HandState now[2] = {S.hands[0], S.hands[1]};           // the thread that draws may look at S.hands at any moment: it gets the finished ones only
    if (S.actionsAttached && S.sess && fnBool && fnFloat && fnLoc) {
        XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
        for (int h = 0; h < 2; h++) {
            HandState &hd = now[h];
            hd.isBareHand = false;
            XrSpaceLocation al{XR_TYPE_SPACE_LOCATION}, gl{XR_TYPE_SPACE_LOCATION};
            hd.aimValid = S.sAim[h] && S.localSpace && XR_SUCCEEDED(fnLoc(S.sAim[h], S.localSpace, t, &al))
                    && (al.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT)
                    && (al.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT);
            if (hd.aimValid) {
                hd.aimPos = {al.pose.position.x, al.pose.position.y, al.pose.position.z};
                hd.aimRot = {al.pose.orientation.x, al.pose.orientation.y, al.pose.orientation.z, al.pose.orientation.w};
            }
            hd.gripValid = S.sGrip[h] && S.localSpace && XR_SUCCEEDED(fnLoc(S.sGrip[h], S.localSpace, t, &gl))
                    && (gl.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT)
                    && (gl.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT);
            if (hd.gripValid) {
                hd.gripPos = {gl.pose.position.x, gl.pose.position.y, gl.pose.position.z};
                hd.gripRot = {gl.pose.orientation.x, gl.pose.orientation.y, gl.pose.orientation.z, gl.pose.orientation.w};
            }
            auto rdF = [&](XrAction a) {
                if (!a) return 0.f;
                XrActionStateFloat sf{XR_TYPE_ACTION_STATE_FLOAT}; gi.action = a;
                return (XR_SUCCEEDED(fnFloat(S.sess, &gi, &sf)) && sf.isActive) ? sf.currentState : 0.f;
            };
            auto rdB = [&](XrAction a) {
                if (!a) return false;
                XrActionStateBoolean b{XR_TYPE_ACTION_STATE_BOOLEAN}; gi.action = a;
                return XR_SUCCEEDED(fnBool(S.sess, &gi, &b)) && b.isActive && b.currentState == XR_TRUE;
            };
            hd.trigger = rdF(S.aTrig[h]);
            hd.squeeze = rdF(S.aSqueeze[h]);
            hd.thumbX = rdF(S.aStickX[h]);
            hd.thumbY = rdF(S.aStickY[h]);
            hd.press[1] = rdB(S.aBtn1[h]) ? 1.f : 0.f;
            hd.press[2] = rdB(S.aBtn2[h]) ? 1.f : 0.f;
            hd.press[4] = rdB(S.aStickClk[h]) ? 1.f : 0.f;
            hd.press[5] = hd.trigger;
            hd.press[6] = hd.squeeze;
            for (int k = 0; k < 5; k++) hd.touch[k] = rdB(S.aTouch[h][k]) ? 1.f : 0.f;
        }
    }
    // Seamless bare-hand tracking fallback for Metulas in-game menu whenever controllers are on the floor!
    for (int h = 0; h < 2; h++) {
        HandState &hd = now[h];
        if (!hd.aimValid && S.bare[h].active) {
            hd.isBareHand = true;
            hd.aimValid = true;  hd.aimPos = S.bare[h].aimPos;   hd.aimRot = S.bare[h].aimRot;
            hd.gripValid = true; hd.gripPos = S.bare[h].gripPos; hd.gripRot = S.bare[h].gripRot;
            hd.trigger = S.bare[h].trigger;
            hd.squeeze = S.bare[h].squeeze;
            hd.thumbX = S.bare[h].stickX;
            hd.thumbY = S.bare[h].stickY;
            hd.press[1] = S.bare[h].btn1 ? 1.f : 0.f;
            hd.press[2] = S.bare[h].btn2 ? 1.f : 0.f;
            hd.press[5] = hd.trigger;
            hd.press[6] = hd.squeeze;
        }
        S.hands[h] = hd;
    }

#ifdef METULAS_RUNTIME
    if (gPhone && gLink.hands() == 0) S.hands[0].aimValid = S.hands[1].aimValid = false;        // no finger on the menu: nothing points at it
    else if (gPhone && gLink.hands() == 1) S.hands[0].aimValid = false;
#endif
#ifdef METULAS_TEST
    testHand();
#endif
    updateControllerHandPoses(dt);

    // Back button (Right B)
    bool bDown = S.hands[1].press[2] > 0.5f;
    if (open && bDown && !S.prevBackDown) ipcSend(4, nullptr, 0);
    S.prevBackDown = bDown;

    if (S.hands[0].trigger > 0.55f && S.hands[1].trigger <= 0.55f) S.activeHand = 0;
    else if (S.hands[1].trigger > 0.55f) S.activeHand = 1;
    else if (!S.hands[S.activeHand].aimValid && S.hands[1 - S.activeHand].aimValid) S.activeHand = 1 - S.activeHand;

    steamTick(t);
    const HandState &ah = S.hands[S.activeHand];
    bool trig = ah.trigger > 0.60f;
    float scroll = (fabsf(ah.thumbY) > 0.12f) ? ah.thumbY : 0.f;          // the other hand's stick walks through the menu

    // 4. Handle instant haptic feedback & grab-start from Shell.renderPointer!
    int pr = S.pendingFeedbackPr.exchange(0);
    if (pr != 0) {
        float hk = S.hapticsScale;
        if (hk > 0.01f) {
            if (pr & 4) applyHaptic(S.activeHand, 0.38f * hk, 20000000LL);
            else if (pr & 2) applyHaptic(S.activeHand, 0.32f * hk, 16000000LL);
            else if (pr & 1) applyHaptic(S.activeHand, 0.14f * hk, 10000000LL);
        }
        int gp = (pr >> 8) & 0xFF;
        if ((pr & 4) && gp >= 1 && gp < NP && S.dragPanel < 0 && ah.aimValid && ah.trigger > 0.4f) {
            V3 o = ah.aimPos, d = vrot(ah.aimRot, v3(0, 0, -1));
            float dd, px, py; V3 hp;
            if (rayPanel(gp, o, d, dd, px, py, hp)) {
                ShimPanel &P = S.panels[gp];
                S.dragPanel = gp;
                S.swapTarget = -1;
                S.smPanel = gp;
                S.smTarget = hp;
                S.dragDist = dd;
                S.dragOrig = {P.pos, P.rot, P.scale};
                S.dragLocalU = vmul(vrot(qconj(P.rot), vsub(hp, P.pos)), 1.f / std::max(0.05f, P.scale));
                V3 headP = S.uiHead;
                if (fnLoc && S.viewSpace && S.localSpace) {
                    XrSpaceLocation hl{XR_TYPE_SPACE_LOCATION};
                    if (XR_SUCCEEDED(fnLoc(S.viewSpace, S.localSpace, t, &hl)))
                        headP = {hl.pose.position.x, hl.pose.position.y, hl.pose.position.z};
                }
                S.dragScaleRatio = P.scale / std::max(0.25f, vlen(vsub(P.pos, headP)));
            }
        }
    }

    // 5. Active window / whole-menu dragging (EXACT main.cpp logic!)
    S.laserShow = ah.aimValid && !S.navOn.load();
    S.laserActive = trig;
    S.laserTrigger = ah.trigger;
    S.laserHit = false;
    int hitPanel = -1;
    float hx = 0.f, hy = 0.f;

    if (S.dragPanel >= 0) {
        ShimPanel &P = S.panels[S.dragPanel];
        if (ah.trigger < 0.4f || !ah.aimValid) {
            if (S.swapTarget >= 0) {
                int sw[2] = {S.dragPanel, S.swapTarget};
                ipcSend(7, sw, sizeof(sw));
                ShimPanel &Q = S.panels[S.swapTarget];
                bool qOpen = Q.alpha > 0.5f;
                Home drop = {P.pos, P.rot, P.scale}, qNow = {Q.pos, Q.rot, Q.scale};
                setPose(Q, drop); setTarget(Q, S.swapPose);
                if (qOpen) {
                    setPose(P, qNow); setTarget(P, S.dragOrig);
                    std::swap(S.custom[S.dragPanel], S.custom[S.swapTarget]);
                } else {
                    setPose(P, S.homes[S.dragPanel]); setTarget(P, S.homes[S.dragPanel]);
                    S.custom[S.dragPanel].active = false;
                    S.custom[S.swapTarget].active = false;
                }
            } else if (S.dragPanel != P_KEY && S.dragPanel != P_DOCK
                    && vlen(vsub(P.pos, S.homes[S.dragPanel].pos)) < 0.16f * S.homes[S.dragPanel].scale) {
                setTarget(P, S.homes[S.dragPanel]);
                S.custom[S.dragPanel].active = false;
            } else if (S.dragPanel != P_DOCK) {
                Home placed = {P.pos, P.rot, P.scale};
                setTarget(P, placed);
                saveCustomPose(S.dragPanel, placed);
            }
            S.dragPanel = -1;
            S.swapTarget = -1;
            S.smPanel = -1;
        } else {
            V3 o = ah.aimPos, d = vrot(ah.aimRot, v3(0, 0, -1));
            float minD = (S.dragPanel == P_KEY) ? 0.30f : ((S.dragPanel == P_DOCK) ? 0.32f : 0.38f);
            float maxD = (S.dragPanel == P_KEY) ? 1.85f : ((S.dragPanel == P_DOCK) ? 2.15f : 2.65f);
            S.dragDist = std::max(minD, std::min(maxD, S.dragDist + ah.thumbY * 0.022f));
            V3 target = vadd(o, vmul(d, S.dragDist));
            if (S.smPanel != S.dragPanel) { S.smPanel = S.dragPanel; S.smTarget = target; }
            S.smTarget = vadd(S.smTarget, vmul(vsub(target, S.smTarget), 1.f - expf(-dt * 12.f)));
            target = S.smTarget;

            V3 hp = S.uiHead;
            bool headOk = false;
            if (fnLoc && S.viewSpace && S.localSpace) {
                XrSpaceLocation hl{XR_TYPE_SPACE_LOCATION};
                if (XR_SUCCEEDED(fnLoc(S.viewSpace, S.localSpace, t, &hl)) && (hl.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT)) {
                    hp = {hl.pose.position.x, hl.pose.position.y, hl.pose.position.z};
                    headOk = true;
                }
            }
            if (headOk) {
                if (S.dragPanel == P_DOCK) {
                    const float MIN_DOCK_SC = 0.40f, MAX_DOCK_SC = 1.65f;
                    V3 cen = vsub(target, vrot(P.rot, vmul(S.dragLocalU, P.scale)));
                    Q4 R = S.uiRot; float sc = S.uiSc; V3 anchor = S.uiHead;
                    V3 dOfs = dockOfsShim();
                    float dPitch = dockPitchShim(), dRelSc = dockRelScShim();
                    for (int it = 0; it < 3; it++) {
                        float dx = cen.x - hp.x, dz = cen.z - hp.z;
                        float distXZ = sqrtf(dx * dx + dz * dz);
                        float yaw = distXZ > 1e-4f ? atan2f(-dx, -dz) : 0.f;
                        R = qaxis(v3(0, 1, 0), yaw);
                        sc = std::max(MIN_DOCK_SC, std::min(MAX_DOCK_SC, distXZ / std::max(0.1f, -dOfs.z)));
                        float liftY = std::max(-0.9f, std::min(0.9f, (cen.y - hp.y) - dOfs.y * sc));
                        anchor = v3(hp.x, hp.y + liftY, hp.z);
                        cen = vsub(target, vrot(qmul(R, qaxis(v3(1, 0, 0), dPitch)), vmul(S.dragLocalU, sc * dRelSc)));
                    }
                    layoutUi(anchor, R, sc, true);
                } else {
                    Q4 rot = P.rot; float sc = P.scale;
                    float minSc = (S.dragPanel == P_KEY) ? 0.28f : 0.32f;
                    float maxSc = (S.dragPanel == P_KEY) ? 0.90f : 1.85f;
                    const float minH = (S.dragPanel == P_KEY) ? 0.36f : 0.48f;
                    const float maxH = std::min((S.dragPanel == P_KEY) ? 1.80f : 2.60f, maxSc / std::max(0.05f, S.dragScaleRatio));
                    V3 centre = vsub(target, vrot(rot, vmul(S.dragLocalU, sc)));
                    for (int it = 0; it < 3; it++) {
                        V3 toC = vsub(centre, hp);
                        float distH = vlen(toC);
                        if (distH < minH && distH > 1e-4f) { centre = vadd(hp, vmul(toC, minH / distH)); distH = minH; }
                        else if (distH > maxH && distH > 1e-4f) { centre = vadd(hp, vmul(toC, maxH / distH)); distH = maxH; }
                        V3 n = vnorm(vsub(hp, centre));
                        rot = qmul(qaxis(v3(0, 1, 0), atan2f(n.x, n.z)), qaxis(v3(1, 0, 0), -asinf(std::max(-1.f, std::min(1.f, n.y)))));
                        sc = std::max(minSc, std::min(maxSc, distH * S.dragScaleRatio));
                        centre = vsub(target, vrot(rot, vmul(S.dragLocalU, sc)));
                    }
                    setPose(P, {centre, rot, sc});
                    setTarget(P, {centre, rot, sc});

                    if (S.dragPanel == P_MAIN || S.dragPanel == P_LEFT || S.dragPanel == P_RIGHT) {
                        int cand = -1; float best = 1e9f; Home candPose{};
                        int slots[3] = {P_MAIN, P_LEFT, P_RIGHT};
                        for (int q : slots) {
                            if (q == S.dragPanel) continue;
                            bool qOpen = S.panels[q].alpha > 0.5f;
                            Home rest = (q == S.swapTarget) ? S.swapPose
                                      : qOpen ? Home{S.panels[q].tpos, S.panels[q].trot, S.panels[q].tscale} : S.homes[q];
                            float vis = S.panels[q].uw > 0 ? S.panels[q].uw / (float) S.panels[q].wpx : 1.f;
                            float reach = ((q == S.swapTarget) ? 0.85f : 0.65f) * S.panels[q].wm * vis * rest.scale;
                            float dd = vlen(vsub(centre, rest.pos));
                            if (dd < reach && dd < best) { best = dd; cand = q; candPose = rest; }
                        }
                        if (cand != S.swapTarget) {
                            if (S.swapTarget >= 0 && S.panels[S.swapTarget].alpha > 0.5f) setTarget(S.panels[S.swapTarget], S.swapPose);
                            S.swapTarget = cand;
                            if (cand >= 0) {
                                S.swapPose = candPose;
                                if (S.panels[cand].alpha > 0.5f) setTarget(S.panels[cand], S.dragOrig);
                            }
                        }
                    }
                }
            }
            V3 grabWorld = vadd(P.pos, vrot(P.rot, vmul(S.dragLocalU, P.scale)));
            S.laserA = o; S.laserB = grabWorld; S.laserHit = true;
            S.smoothDotPos = grabWorld; S.dotAlpha = 1.f; S.smoothDotInit = true;
        }
    } else if (ah.aimValid) {
        V3 o = ah.aimPos, d = vrot(ah.aimRot, v3(0, 0, -1));
        S.laserA = o;
        S.laserB = vadd(o, vmul(d, 0.30f));
        float best = 1e9f;
        int order[5] = {P_KEY, P_DOCK, P_MAIN, P_LEFT, P_RIGHT};
        for (int p : order) {
            if (S.panels[p].alpha <= 0.25f || steamHides(p)) continue;
            float dd, px, py; V3 hp;
            if (rayPanel(p, o, d, dd, px, py, hp) && hitInSolid(p, px, py) && dd < best) {
                best = dd; hitPanel = p; hx = px; hy = py;
                S.laserHit = true; S.laserB = hp;
            }
        }
        const SteamHit sh = steamPointAt(gSg.now, o, d, trig);
        if (sh.i >= 0 && sh.t < best) { hitPanel = steamPointer(sh, hx, hy); S.laserHit = true; S.laserB = sh.p; }
        if (S.laserHit) {
            if (hitPanel != S.lastCurPanel || S.dotAlpha < 0.05f || !S.smoothDotInit) {
                S.smoothDotPos = S.laserB; S.smoothDotInit = true;
            } else {
                float sk = 1.f - expf(-dt * 48.f);
                S.smoothDotPos = vadd(S.smoothDotPos, vmul(vsub(S.laserB, S.smoothDotPos), sk));
            }
            S.lastCurPanel = hitPanel;
            S.dotAlpha = S.navOn.load() ? 0.f : std::min(1.f, S.dotAlpha + dt * 15.f);
        } else {
            S.dotAlpha = std::max(0.f, S.dotAlpha - dt * 16.f);
            if (S.dotAlpha <= 0.01f) { S.smoothDotInit = false; S.lastCurPanel = -2; }
        }
    }

    // Send pointer & tick to Metulas Shell (while dragging, send -1 so buttons don't accidentally click!)
    int sendPanel = (S.dragPanel >= 0) ? -1 : hitPanel;
    float sendScroll = (S.dragPanel >= 0) ? 0.f : scroll;
    uint8_t pkt[21];
    memcpy(pkt + 0, &sendPanel, 4);
    memcpy(pkt + 4, &hx, 4);
    memcpy(pkt + 8, &hy, 4);
    pkt[12] = trig ? 1 : 0;
    memcpy(pkt + 13, &sendScroll, 4);
    memcpy(pkt + 17, &dt, 4);
    steamShow();
    {   // the sticks and A walk through the menu (StickNav)
        static bool said = false;
        const HandState &l = S.hands[0], &r = S.hands[1];
        const float s[4] = {l.thumbX, l.thumbY, r.thumbX, r.thumbY};
        uint8_t k[18] = {0};
        k[16] = (uint8_t) ((r.press[1] > .5f ? 1 : 0) | (l.press[1] > .5f ? 2 : 0)); k[17] = (uint8_t) S.activeHand;
        const bool some = S.dragPanel < 0 && (k[16] || fabsf(s[0]) > .1f || fabsf(s[1]) > .1f || fabsf(s[2]) > .1f || fabsf(s[3]) > .1f);
        if (some) memcpy(k, s, 16); else k[16] = 0;
        if (some || said) ipcSend(18, k, sizeof(k));
        said = some;
    }
    ipcSend(3, pkt, sizeof(pkt));
}

// ---- Action setup (priority=10000 on toggleSet + uiSet so NO OpenXR game can steal Left Menu!) ----
static void initShimActions(XrInstance inst) {
    if (!inst) return;
    auto fnCreateSet = realSym<PFN_xrCreateActionSet>("xrCreateActionSet");
    auto fnCreateAct = realSym<PFN_xrCreateAction>("xrCreateAction");
    if (!fnCreateSet || !fnCreateAct) return;

    XrActionSetCreateInfo ci{XR_TYPE_ACTION_SET_CREATE_INFO};
    strcpy(ci.actionSetName, "metulas_toggle_set");
    strcpy(ci.localizedActionSetName, "Metulas Toggle");
    ci.priority = 10000;
    if (XR_FAILED(fnCreateSet(inst, &ci, &S.toggleSet))) return;

    XrActionSetCreateInfo uci{XR_TYPE_ACTION_SET_CREATE_INFO};
    strcpy(uci.actionSetName, "metulas_ui_set");
    strcpy(uci.localizedActionSetName, "Metulas UI");
    uci.priority = 10000;
    if (XR_FAILED(fnCreateSet(inst, &uci, &S.uiSet))) return;

    auto mk = [&](XrActionSet set, const char *nm, XrActionType ty, XrAction *out) {
        XrActionCreateInfo ai{XR_TYPE_ACTION_CREATE_INFO};
        strcpy(ai.actionName, nm);
        strcpy(ai.localizedActionName, nm);
        ai.actionType = ty;
        fnCreateAct(set, &ai, out);
    };
    mk(S.toggleSet, "met_menu", XR_ACTION_TYPE_BOOLEAN_INPUT, &S.aMenu);
    const char *hs[2] = {"l", "r"};
    for (int h = 0; h < 2; h++) {
        char nm[32];
        snprintf(nm, sizeof(nm), "met_aim_%s", hs[h]);     mk(S.uiSet, nm, XR_ACTION_TYPE_POSE_INPUT, &S.aAim[h]);
        snprintf(nm, sizeof(nm), "met_grip_%s", hs[h]);    mk(S.uiSet, nm, XR_ACTION_TYPE_POSE_INPUT, &S.aGrip[h]);
        snprintf(nm, sizeof(nm), "met_trig_%s", hs[h]);    mk(S.uiSet, nm, XR_ACTION_TYPE_FLOAT_INPUT, &S.aTrig[h]);
        snprintf(nm, sizeof(nm), "met_sqz_%s", hs[h]);     mk(S.uiSet, nm, XR_ACTION_TYPE_FLOAT_INPUT, &S.aSqueeze[h]);
        snprintf(nm, sizeof(nm), "met_stx_%s", hs[h]);     mk(S.uiSet, nm, XR_ACTION_TYPE_FLOAT_INPUT, &S.aStickX[h]);
        snprintf(nm, sizeof(nm), "met_sty_%s", hs[h]);     mk(S.uiSet, nm, XR_ACTION_TYPE_FLOAT_INPUT, &S.aStickY[h]);
        snprintf(nm, sizeof(nm), "met_stclk_%s", hs[h]);   mk(S.uiSet, nm, XR_ACTION_TYPE_BOOLEAN_INPUT, &S.aStickClk[h]);
        snprintf(nm, sizeof(nm), "met_b1_%s", hs[h]);      mk(S.uiSet, nm, XR_ACTION_TYPE_BOOLEAN_INPUT, &S.aBtn1[h]);
        snprintf(nm, sizeof(nm), "met_b2_%s", hs[h]);      mk(S.uiSet, nm, XR_ACTION_TYPE_BOOLEAN_INPUT, &S.aBtn2[h]);
        snprintf(nm, sizeof(nm), "met_hap_%s", hs[h]);     mk(S.uiSet, nm, XR_ACTION_TYPE_VIBRATION_OUTPUT, &S.aHaptic[h]);
        for (int k = 0; k < 5; k++) {
            snprintf(nm, sizeof(nm), "met_t%d_%s", k, hs[h]);
            mk(S.uiSet, nm, XR_ACTION_TYPE_BOOLEAN_INPUT, &S.aTouch[h][k]);
        }
    }
}

static void appendShimBindings(XrInstance inst, std::vector<XrActionSuggestedBinding> &out) {
    auto fnPath = realSym<PFN_xrStringToPath>("xrStringToPath");
    if (!fnPath || !S.toggleSet) return;
    auto add = [&](XrAction act, const char *pathStr) {
        if (!act) return;
        XrPath p = XR_NULL_PATH;
        if (XR_SUCCEEDED(fnPath(inst, pathStr, &p))) out.push_back({act, p});
    };
    add(S.aMenu, "/user/hand/left/input/menu/click");
    const char *hp[2] = {"/user/hand/left", "/user/hand/right"};
    for (int h = 0; h < 2; h++) {
        char buf[96];
        snprintf(buf, sizeof(buf), "%s/input/aim/pose", hp[h]);         add(S.aAim[h], buf);
        snprintf(buf, sizeof(buf), "%s/input/grip/pose", hp[h]);        add(S.aGrip[h], buf);
        snprintf(buf, sizeof(buf), "%s/input/trigger/value", hp[h]);    add(S.aTrig[h], buf);
        snprintf(buf, sizeof(buf), "%s/input/squeeze/value", hp[h]);    add(S.aSqueeze[h], buf);
        snprintf(buf, sizeof(buf), "%s/input/thumbstick/x", hp[h]);     add(S.aStickX[h], buf);
        snprintf(buf, sizeof(buf), "%s/input/thumbstick/y", hp[h]);     add(S.aStickY[h], buf);
        snprintf(buf, sizeof(buf), "%s/input/thumbstick/click", hp[h]); add(S.aStickClk[h], buf);
        snprintf(buf, sizeof(buf), "%s/input/thumbstick/touch", hp[h]); add(S.aTouch[h][2], buf);
        snprintf(buf, sizeof(buf), "%s/input/trigger/touch", hp[h]);    add(S.aTouch[h][3], buf);
        snprintf(buf, sizeof(buf), "%s/input/thumbrest/touch", hp[h]);  add(S.aTouch[h][4], buf);
        snprintf(buf, sizeof(buf), "%s/output/haptic", hp[h]);          add(S.aHaptic[h], buf);
    }
    add(S.aBtn1[0], "/user/hand/left/input/x/click");
    add(S.aBtn2[0], "/user/hand/left/input/y/click");
    add(S.aTouch[0][0], "/user/hand/left/input/x/touch");
    add(S.aTouch[0][1], "/user/hand/left/input/y/touch");
    add(S.aBtn1[1], "/user/hand/right/input/a/click");
    add(S.aBtn2[1], "/user/hand/right/input/b/click");
    add(S.aTouch[1][0], "/user/hand/right/input/a/touch");
    add(S.aTouch[1][1], "/user/hand/right/input/b/touch");
}

static bool isShimAction(XrAction a) {
    if (!a) return false;
    if (a == S.aMenu) return true;
    for (int h = 0; h < 2; h++) {
        if (a == S.aAim[h] || a == S.aGrip[h] || a == S.aTrig[h] || a == S.aSqueeze[h]
                || a == S.aStickX[h] || a == S.aStickY[h] || a == S.aStickClk[h]
                || a == S.aBtn1[h] || a == S.aBtn2[h] || a == S.aHaptic[h]) return true;
        for (int k = 0; k < 5; k++) if (a == S.aTouch[h][k]) return true;
    }
    return false;
}

// ---- Render stereo 3D controllers + hands + laser overlay ----
/** Keeps what was just drawn for this eye: a photo or a frame of a video is about to be made. */
static void capKeepEye(V3 p, Q4 q, const XrFovf &f) {
    gCap.eyeView = {p, q, tanf(f.angleLeft), tanf(f.angleRight), tanf(f.angleDown), tanf(f.angleUp)};
    const size_t n = (size_t) OV_EYE_SZ * OV_EYE_SZ * 4;
    if (R3D.usePbuffer) { gCap.eyeBuf.assign(R3D.readBuf.begin(), R3D.readBuf.begin() + (long) n); gCap.eyeNow = true; return; }
    GLint pack = 4, pbo = 0; glGetIntegerv(GL_PACK_ALIGNMENT, &pack); glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    if (gCap.wantNow) {
        gCap.eyeBuf.resize(n); glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        glReadPixels(0, 0, OV_EYE_SZ, OV_EYE_SZ, GL_RGBA, GL_UNSIGNED_BYTE, gCap.eyeBuf.data()); gCap.eyeNow = true;
    } else {                                        // a video takes it one frame later, together with the game's own picture
        const int k = gCap.pboIdx; const bool fresh = !gCap.eyePbo[k];
        if (fresh) glGenBuffers(1, &gCap.eyePbo[k]);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, gCap.eyePbo[k]);
        if (fresh) glBufferData(GL_PIXEL_PACK_BUFFER, (GLsizeiptr) n, nullptr, GL_STREAM_READ);
        glReadPixels(0, 0, OV_EYE_SZ, OV_EYE_SZ, GL_RGBA, GL_UNSIGNED_BYTE, nullptr); gCap.eyeIn[k] = true;
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, (GLuint) pbo); glPixelStorei(GL_PACK_ALIGNMENT, pack);
}

static bool renderStereo3DOverlay(const XrFrameEndInfo *frameEndInfo, float alpha,
                                  XrCompositionLayerProjection &outLayer,
                                  XrCompositionLayerProjectionView outViews[2]) {
    if (!R3D.ovScReady || !frameEndInfo || alpha <= 0.01f) return false;
    const XrCompositionLayerProjection *gameProj = nullptr;
    for (uint32_t i = 0; i < frameEndInfo->layerCount; i++) {
        if (frameEndInfo->layers[i] && frameEndInfo->layers[i]->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
            const auto *pl = (const XrCompositionLayerProjection *) frameEndInfo->layers[i];
            if (pl->viewCount >= 2) { gameProj = pl; break; }
        }
    }
    if (!init3DRenderer()) return false;

    auto fnAcq = realSym<PFN_xrAcquireSwapchainImage>("xrAcquireSwapchainImage");
    auto fnWait = realSym<PFN_xrWaitSwapchainImage>("xrWaitSwapchainImage");
    auto fnRel = realSym<PFN_xrReleaseSwapchainImage>("xrReleaseSwapchainImage");
    auto fnLoc = realSym<PFN_xrLocateSpace>("xrLocateSpace");
    if (!fnAcq || !fnWait || !fnRel) return false;

    // ALWAYS query unscaled 1:1 physical eye poses directly from real xrLocateViews in S.localSpace first!
    // Otherwise when World Scale != 100%, gameProj->views has scaled eye positions that offset the 3D controllers out of view!
    V3 eyePosArr[2]{}; Q4 eyeRotArr[2]{{0, 0, 0, 1}, {0, 0, 0, 1}}; XrFovf eyeFovArr[2]{};
    bool gotRealViews = false;
    auto fnLocViews = realSym<PFN_xrLocateViews>("xrLocateViews");
    if (fnLocViews && S.sess && S.localSpace) {
        XrViewLocateInfo vli{XR_TYPE_VIEW_LOCATE_INFO};
        vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        vli.displayTime = frameEndInfo->displayTime;
        vli.space = S.localSpace;
        XrViewState vs{XR_TYPE_VIEW_STATE};
        XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
        uint32_t vc = 0;
        if (XR_SUCCEEDED(fnLocViews(S.sess, &vli, &vs, 2, &vc, views)) && vc >= 2) {
            for (int e = 0; e < 2; e++) {
                eyePosArr[e] = {views[e].pose.position.x, views[e].pose.position.y, views[e].pose.position.z};
                eyeRotArr[e] = {views[e].pose.orientation.x, views[e].pose.orientation.y, views[e].pose.orientation.z, views[e].pose.orientation.w};
                eyeFovArr[e] = views[e].fov;
            }
            gotRealViews = true;
        }
    }
    if (!gotRealViews) {
        if (!gameProj) return false;
        V3 spOff{0, 0, 0}; Q4 spRot{0, 0, 0, 1};
        if (gameProj->space != S.localSpace && fnLoc && S.localSpace) {
            XrSpaceLocation sl{XR_TYPE_SPACE_LOCATION};
            if (XR_SUCCEEDED(fnLoc(gameProj->space, S.localSpace, frameEndInfo->displayTime, &sl))
                    && (sl.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT)) {
                spOff = {sl.pose.position.x, sl.pose.position.y, sl.pose.position.z};
                spRot = {sl.pose.orientation.x, sl.pose.orientation.y, sl.pose.orientation.z, sl.pose.orientation.w};
            }
        }
        for (int e = 0; e < 2; e++) {
            const XrCompositionLayerProjectionView &gv = gameProj->views[e];
            V3 gEyeP = {gv.pose.position.x, gv.pose.position.y, gv.pose.position.z};   // frame is already unscaled
            Q4 gEyeQ = {gv.pose.orientation.x, gv.pose.orientation.y, gv.pose.orientation.z, gv.pose.orientation.w};
            eyePosArr[e] = vadd(spOff, vrot(spRot, gEyeP));
            eyeRotArr[e] = qmul(spRot, gEyeQ);
            eyeFovArr[e] = gv.fov;
        }
    }

    EGLDisplay prevDpy = eglGetCurrentDisplay();
    EGLSurface prevDraw = eglGetCurrentSurface(EGL_DRAW);
    EGLSurface prevRead = eglGetCurrentSurface(EGL_READ);
    EGLContext prevCtx = eglGetCurrentContext();
    GLint prevFbo = 0, prevVp[4] = {0}, prevProg = 0, prevVao = 0, prevTex = 0;

    if (R3D.usePbuffer) {
        if (!eglMakeCurrent(R3D.eglDpy, R3D.eglSurf, R3D.eglSurf, R3D.eglCtx)) return false;
    } else {
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
        glGetIntegerv(GL_VIEWPORT, prevVp);
        glGetIntegerv(GL_CURRENT_PROGRAM, &prevProg);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
    }

    uploadPendingControllerGpu();

    bool ok = true;
    for (int e = 0; e < 2; e++) {
        uint32_t imgIdx = 0;
        XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        if (XR_FAILED(fnAcq(R3D.ovSc[e], &ai, &imgIdx))) { ok = false; break; }
        XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wi.timeout = 100000000LL;
        if (XR_SUCCEEDED(fnWait(R3D.ovSc[e], &wi))) {
            V3 eyeP = eyePosArr[e];
            Q4 eyeQ = eyeRotArr[e];
            M4 vp = mmul(projFov(eyeFovArr[e], 0.02f, 20.f), viewFromPose(eyeP, eyeQ));

            glBindFramebuffer(GL_FRAMEBUFFER, R3D.fbo);
            if (!R3D.usePbuffer && imgIdx < R3D.ovGlImgs[e].size()) {
                glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, R3D.ovGlImgs[e][imgIdx], 0);
                glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, R3D.depthRb);
            }
            draw3DOverlayEye(vp, eyeP, alpha);

            if (R3D.usePbuffer && imgIdx < R3D.ovVkImgs[e].size()) {
                glPixelStorei(GL_PACK_ALIGNMENT, 4);
                glReadPixels(0, 0, OV_EYE_SZ, OV_EYE_SZ, GL_RGBA, GL_UNSIGNED_BYTE, R3D.readBuf.data());
                vkUploadImage(R3D.ovVkImgs[e][imgIdx], OV_EYE_SZ, OV_EYE_SZ, R3D.readBuf.data(), true);
            }
            if (e == gCap.wantEye) capKeepEye(eyeP, eyeQ, eyeFovArr[e]);

            outViews[e] = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
            outViews[e].pose.position = {eyeP.x, eyeP.y, eyeP.z};
            outViews[e].pose.orientation = {eyeQ.x, eyeQ.y, eyeQ.z, eyeQ.w};
            outViews[e].fov = eyeFovArr[e];
            outViews[e].subImage.swapchain = R3D.ovSc[e];
            outViews[e].subImage.imageRect = {{0, 0}, {OV_EYE_SZ, OV_EYE_SZ}};
            outViews[e].subImage.imageArrayIndex = 0;
        }
        XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        fnRel(R3D.ovSc[e], &ri);
    }

    if (R3D.usePbuffer) {
        if (prevCtx != EGL_NO_CONTEXT && prevDpy != EGL_NO_DISPLAY) eglMakeCurrent(prevDpy, prevDraw, prevRead, prevCtx);
        else eglMakeCurrent(R3D.eglDpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    } else {
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint) prevFbo);
        glViewport(prevVp[0], prevVp[1], prevVp[2], prevVp[3]);
        glUseProgram((GLuint) prevProg);
        glBindVertexArray((GLuint) prevVao);
        glBindTexture(GL_TEXTURE_2D, (GLuint) prevTex);
    }

    if (!ok) return false;
    outLayer = {XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    outLayer.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
    outLayer.space = S.localSpace;
    outLayer.viewCount = 2;
    outLayer.views = outViews;
    return true;
}

// ---- Async GLES Eye Capture (Photo, 30FPS Screen Share & Video Recording straight from game's left eye!) ----
static bool initEyeCaptureGl() {
    if (gCap.inited) return gCap.fbo != 0;
    gCap.inited = true;
    const char *vs = R"(#version 300 es
out vec2 vUV;
uniform vec4 uRect;
void main() {
    vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0, (gl_VertexID == 2) ? 3.0 : -1.0);
    gl_Position = vec4(p, 0.0, 1.0);
    vec2 uv = p * 0.5 + 0.5;
    vUV = uRect.xy + uv * uRect.zw;
})";
    const char *fs2 = R"(#version 300 es
precision mediump float;
in vec2 vUV;
uniform sampler2D uTex;
out vec4 o;
uniform float uEnc;
void main() { vec3 c = texture(uTex, vUV).rgb; o = vec4(uEnc > 0.5 ? pow(c, vec3(1.0 / 2.2)) : c, 1.0); })";
    const char *fsA = R"(#version 300 es
precision mediump float;
precision mediump sampler2DArray;
in vec2 vUV;
uniform sampler2DArray uTex;
uniform float uLay;
out vec4 o;
uniform float uEnc;
void main() { vec3 c = texture(uTex, vec3(vUV, uLay)).rgb; o = vec4(uEnc > 0.5 ? pow(c, vec3(1.0 / 2.2)) : c, 1.0); })";
    gCap.prog2D  = compileProg(vs, fs2);
    gCap.progArr = compileProg(vs, fsA);
    if (!gCap.prog2D || !gCap.progArr) return false;
    gCap.uRect2D  = glGetUniformLocation(gCap.prog2D, "uRect");
    gCap.uTex2D   = glGetUniformLocation(gCap.prog2D, "uTex");
    gCap.uRectArr = glGetUniformLocation(gCap.progArr, "uRect");
    gCap.uTexArr  = glGetUniformLocation(gCap.progArr, "uTex");
    gCap.uLayArr  = glGetUniformLocation(gCap.progArr, "uLay");
    glGenSamplers(1, &gCap.smp);
    glSamplerParameteri(gCap.smp, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glSamplerParameteri(gCap.smp, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glSamplerParameteri(gCap.smp, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glSamplerParameteri(gCap.smp, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    const char *ex = (const char *) glGetString(GL_EXTENSIONS);
    gCap.raw = ex && strstr(ex, "GL_EXT_texture_sRGB_decode");
    if (gCap.raw) glSamplerParameteri(gCap.smp, 0x8A48, 0x8A4A);          // sRGB pictures as they are stored; else photos come out too dark
    gCap.uEnc2D = glGetUniformLocation(gCap.prog2D, "uEnc"); gCap.uEncArr = glGetUniformLocation(gCap.progArr, "uEnc");      // without that the shader turns them back
    glGenFramebuffers(1, &gCap.fbo);
    glGenVertexArrays(1, &gCap.vao);
    glGenBuffers(2, gCap.pbo);
    return gCap.fbo != 0;
}

static bool ensureVkCaptureImage(uint32_t w, uint32_t h, VkFormat fmt) {
    if (!initVulkanUploader() || !S.vk.dev) return false;
    if (!gCap.vkCapFnsLoaded) {
        void *vkLib = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
        if (!vkLib) return false;
        auto gdpa = (PFN_vkGetDeviceProcAddr) dlsym(vkLib, "vkGetDeviceProcAddr");
        if (!gdpa) return false;
        gCap.CreateImage = (PFN_vkCreateImage) gdpa(S.vk.dev, "vkCreateImage");
        gCap.DestroyImage = (PFN_vkDestroyImage) gdpa(S.vk.dev, "vkDestroyImage");
        gCap.GetImageMemoryRequirements = (PFN_vkGetImageMemoryRequirements) gdpa(S.vk.dev, "vkGetImageMemoryRequirements");
        gCap.BindImageMemory = (PFN_vkBindImageMemory) gdpa(S.vk.dev, "vkBindImageMemory");
        gCap.FreeMemory = (PFN_vkFreeMemory) gdpa(S.vk.dev, "vkFreeMemory");
        gCap.CmdBlitImage = (PFN_vkCmdBlitImage) gdpa(S.vk.dev, "vkCmdBlitImage");
        gCap.CmdCopyImageToBuffer = (PFN_vkCmdCopyImageToBuffer) gdpa(S.vk.dev, "vkCmdCopyImageToBuffer");
        if (!gCap.CreateImage || !gCap.CmdBlitImage || !gCap.CmdCopyImageToBuffer) return false;
        gCap.vkCapFnsLoaded = true;
    }
    VkFormat useFmt = (fmt == VK_FORMAT_R8G8B8A8_SRGB) ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    if (gCap.vkBlitImg && gCap.vkBlitW == w && gCap.vkBlitH == h && gCap.vkBlitFmt == useFmt) return true;
    if (gCap.vkBlitImg && gCap.DestroyImage) { gCap.DestroyImage(S.vk.dev, gCap.vkBlitImg, nullptr); gCap.vkBlitImg = VK_NULL_HANDLE; }
    if (gCap.vkBlitMem && gCap.FreeMemory) { gCap.FreeMemory(S.vk.dev, gCap.vkBlitMem, nullptr); gCap.vkBlitMem = VK_NULL_HANDLE; }
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = useFmt;
    ici.extent = {w, h, 1};
    ici.mipLevels = 1; ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (gCap.CreateImage(S.vk.dev, &ici, nullptr, &gCap.vkBlitImg) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    gCap.GetImageMemoryRequirements(S.vk.dev, gCap.vkBlitImg, &req);
    VkPhysicalDeviceMemoryProperties mp{};
    S.vk.GetPhysicalDeviceMemoryProperties(S.vk.phys, &mp);
    uint32_t memIdx = UINT32_MAX;
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
        if ((req.memoryTypeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) { memIdx = i; break; }
    }
    if (memIdx == UINT32_MAX) {
        for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if (req.memoryTypeBits & (1u << i)) { memIdx = i; break; }
    }
    if (memIdx == UINT32_MAX) return false;
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, memIdx};
    if (S.vk.AllocateMemory(S.vk.dev, &mai, nullptr, &gCap.vkBlitMem) != VK_SUCCESS) return false;
    if (gCap.BindImageMemory(S.vk.dev, gCap.vkBlitImg, gCap.vkBlitMem, 0) != VK_SUCCESS) return false;
    gCap.vkBlitW = w; gCap.vkBlitH = h; gCap.vkBlitFmt = useFmt;
    return true;
}

static bool vkCaptureEyeToPkt(VkImage srcImg, VkFormat srcFmt, uint32_t layerIdx,
                              int32_t sx0, int32_t sy0, int32_t sx1, int32_t sy1,
                              uint32_t dstW, uint32_t dstH, uint8_t mask) {
    size_t nb = (size_t) dstW * dstH * 4;
    if (!srcImg || dstW == 0 || dstH == 0 || nb > S.vk.stageCap) return false;
    if (!ensureVkCaptureImage(dstW, dstH, srcFmt)) return false;

    S.vk.ResetCommandBuffer(S.vk.cmd, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
    S.vk.BeginCommandBuffer(S.vk.cmd, &bi);

    VkImageMemoryBarrier bars1[2] = {
        {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
         VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
         VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, srcImg, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layerIdx, 1}},
        {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
         VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
         VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, gCap.vkBlitImg, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}}
    };
    S.vk.CmdPipelineBarrier(S.vk.cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            0, 0, nullptr, 0, nullptr, 2, bars1);

    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, layerIdx, 1};
    blit.srcOffsets[0] = {sx0, sy0, 0};
    blit.srcOffsets[1] = {sx1, sy1, 1};
    blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.dstOffsets[0] = {0, 0, 0};
    blit.dstOffsets[1] = {(int32_t) dstW, (int32_t) dstH, 1};
    gCap.CmdBlitImage(S.vk.cmd, srcImg, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                      gCap.vkBlitImg, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);

    VkImageMemoryBarrier bars2[2] = {
        {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
         VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
         VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, srcImg, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layerIdx, 1}},
        {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
         VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, gCap.vkBlitImg, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}}
    };
    S.vk.CmdPipelineBarrier(S.vk.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                            0, 0, nullptr, 0, nullptr, 2, bars2);

    VkBufferImageCopy cp{};
    cp.bufferRowLength = dstW; cp.bufferImageHeight = dstH;
    cp.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    cp.imageExtent = {dstW, dstH, 1};
    gCap.CmdCopyImageToBuffer(S.vk.cmd, gCap.vkBlitImg, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, S.vk.stageBuf, 1, &cp);
    S.vk.EndCommandBuffer(S.vk.cmd);

    S.vk.ResetFences(S.vk.dev, 1, &S.vk.fence);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 0, nullptr, nullptr, 1, &S.vk.cmd, 0, nullptr};
    if (S.vk.QueueSubmit(S.vk.queue, 1, &si, S.vk.fence) != VK_SUCCESS) return false;
    if (S.vk.WaitForFences(S.vk.dev, 1, &S.vk.fence, VK_TRUE, 500000000ULL) != VK_SUCCESS) return false;

    if (gCap.pktBuf.size() < 5 + nb) gCap.pktBuf.resize(5 + nb);
    gCap.pktBuf[0] = mask;
    uint16_t uw = (uint16_t) dstW, uh = (uint16_t) dstH;
    memcpy(gCap.pktBuf.data() + 1, &uw, 2);
    memcpy(gCap.pktBuf.data() + 3, &uh, 2);
    // Flip rows top-down -> bottom-up to match GLES glReadPixels convention expected by Capture.savePhoto & feedShimVideoFrame!
    size_t rowBytes = (size_t) dstW * 4;
    const uint8_t *srcPtr = (const uint8_t *) S.vk.stagePtr;
    uint8_t *dstPtr = gCap.pktBuf.data() + 5;
    for (uint32_t y = 0; y < dstH; y++) {
        memcpy(dstPtr + (size_t) (dstH - 1 - y) * rowBytes, srcPtr + (size_t) y * rowBytes, rowBytes);
    }
    return true;
}

// ---- the menu in those pictures
/** What Metulas sends for them: Valve's page, or the PC's screen, as they look now. The headset's compositor has these two, nobody else can read them. */
static struct CapPic { std::mutex mx; std::vector<uint8_t> px; int w = 0, h = 0; uint32_t seq = 0; } gCapPic[2];
static void capPicture(const uint8_t *b, uint32_t len) {
    int k = 0, w = 0, h = 0;
    if (len < 12) return;
    memcpy(&k, b, 4); memcpy(&w, b + 4, 4); memcpy(&h, b + 8, 4);
    if (k < 0 || k > 1 || w < 2 || h < 2 || w > 4096 || h > 4096 || len < 12 + (uint64_t) w * h * 4) return;
    std::lock_guard<std::mutex> lk(gCapPic[k].mx);
    gCapPic[k].px.assign(b + 12, b + 12 + (size_t) w * h * 4); gCapPic[k].w = w; gCapPic[k].h = h; gCapPic[k].seq++;
}

/** The layers this frame adds to the game's own, as the photo needs them. */
static void capList(const std::vector<const XrCompositionLayerBaseHeader *> &all, size_t from, XrColor4f tint, std::vector<CapLayer> &out) {
    out.clear();
    for (size_t i = from; i < all.size(); i++) {
        CapLayer l; const XrSwapchainSubImage *im; const XrPosef *pose; const void *next;
        if (all[i]->type == XR_TYPE_COMPOSITION_LAYER_QUAD) {
            const auto *q = (const XrCompositionLayerQuad *) all[i]; if (q->space != S.localSpace) continue;
            im = &q->subImage; pose = &q->pose; next = q->next; l.w = q->size.width; l.h = q->size.height;
        } else if (all[i]->type == XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR) {
            const auto *c = (const XrCompositionLayerCylinderKHR *) all[i]; if (c->space != S.localSpace || c->aspectRatio <= 0) continue;
            im = &c->subImage; pose = &c->pose; next = c->next; l.R = c->radius; l.ang = c->centralAngle; l.h = c->radius * c->centralAngle / c->aspectRatio;
        } else continue;
        float w = 0, h = 0; bool up = false;
        if (im->swapchain == gSg.sc && gSg.sc) { l.src = CAP_PAGE; w = (float) gSg.pxW; h = (float) gSg.pxH; up = STEAM_FLIP; }
        else if (im->swapchain == gLive.sc && gLive.sc) { l.src = CAP_FILM; w = (float) gLive.scW; h = (float) gLive.scH; }
        else for (int k = 1; k < NP; k++) if (S.panels[k].sc && S.panels[k].sc == im->swapchain) { l.src = k; w = (float) S.panels[k].wpx; h = (float) S.panels[k].hpx; up = S.gfx == GFX_GLES; }
        if (w < 1 || h < 1) continue;
        const XrRect2Di &r = im->imageRect;
        l.uv[0] = r.offset.x / w; l.uv[2] = (r.offset.x + r.extent.width) / w;
        l.uv[1] = up ? 1.f - (r.offset.y + r.extent.height) / h : r.offset.y / h; l.uv[3] = up ? 1.f - r.offset.y / h : (r.offset.y + r.extent.height) / h;
        l.p = {pose->position.x, pose->position.y, pose->position.z}; l.q = {pose->orientation.x, pose->orientation.y, pose->orientation.z, pose->orientation.w};
        for (auto *n = (const XrBaseInStructure *) next; n; n = n->next) if (n->type == XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR) {
            const XrColor4f &c = ((const XrCompositionLayerColorScaleBiasKHR *) n)->colorScale;
            l.s[0] = c.r / std::max(.05f, tint.r); l.s[1] = c.g / std::max(.05f, tint.g); l.s[2] = c.b / std::max(.05f, tint.b); l.s[3] = c.a;       // night colours are for the eyes only, like in the game's picture
        }
        out.push_back(l);
    }
}

struct CapJob { std::vector<uint8_t> pkt, eye; size_t n = 0; CapSnap snap; bool hasEye = false, photo = false; };
static struct { std::mutex mx; std::condition_variable cv; std::vector<CapJob *> todo, idle; bool run = false; } gCapWork;

/** A picture small enough for its place in the photo. */
static CapImg capSource(int src, float shrink) {
    static struct { std::vector<uint8_t> px[4]; int w[4], h[4]; uint32_t seq = ~0u; int have = 0; } keep[NP + 2];
    if (src >= NP && src != CAP_PAGE && src != CAP_FILM) return {};
    auto &c = keep[src < NP ? src : NP + src - CAP_PAGE];
    const int k = shrink >= 5.6f ? 3 : shrink >= 2.8f ? 2 : shrink >= 1.4f ? 1 : 0;
    auto first = [&](const std::vector<uint8_t> &px, int w, int h, uint32_t seq) {
        if (px.size() < (size_t) w * h * 4 || w < 32 || h < 32) return false;
        if (c.seq != seq) { c.seq = seq; c.have = 0; }
        c.w[0] = w; c.h[0] = h; for (int i = 1; i < 4; i++) { c.w[i] = c.w[i - 1] / 2; c.h[i] = c.h[i - 1] / 2; }
        if (!k && !(c.have & 1)) { c.px[0].assign(px.begin(), px.begin() + (long) ((size_t) w * h * 4)); c.have |= 1; }
        if (k && !(c.have & 2)) { capHalf(px.data(), w, h, c.px[1]); c.have |= 2; }
        return true;
    };
    if (src < NP) { ShimPanel &p = S.panels[src]; std::lock_guard<std::mutex> lk(p.mtx); if (!first(p.cpuBuf, p.wpx, p.hpx, p.seq)) return {}; }
    else { CapPic &p = gCapPic[src - CAP_PAGE]; std::lock_guard<std::mutex> lk(p.mx); if (!first(p.px, p.w, p.h, p.seq)) return {}; }
    for (int i = 2; i <= k; i++) if (!(c.have & 1 << i)) { capHalf(c.px[i - 1].data(), c.w[i - 1], c.h[i - 1], c.px[i]); c.have |= 1 << i; }
    return {c.px[k].data(), c.w[k], c.h[k], false};
}
static void capPaint(CapJob &j) {
    uint16_t w, h; memcpy(&w, j.pkt.data() + 1, 2); memcpy(&h, j.pkt.data() + 3, 2);
    uint8_t *px = j.pkt.data() + 5;
    const CapView &v = j.snap.view;
    for (const CapLayer &l : j.snap.layers) {
        int full = l.src < NP ? S.panels[l.src].wpx : 0;
        if (!full) { CapPic &p = gCapPic[l.src - CAP_PAGE]; std::lock_guard<std::mutex> lk(p.mx); full = p.w; }
        const CapImg im = capSource(l.src, capShrink(v, w, l, full));
        if (im.px) capLayer(px, w, h, v, l, im);
    }
    if (j.hasEye) capEye(px, w, h, v, j.snap.eye, {j.eye.data(), OV_EYE_SZ, OV_EYE_SZ, true});
}
static void capLoop() {
    for (;;) {
        CapJob *j;
        { std::unique_lock<std::mutex> lk(gCapWork.mx); gCapWork.cv.wait(lk, [] { return !gCapWork.todo.empty(); }); j = gCapWork.todo.front(); }
        const int64_t t = monotonicMs();
        if (j->snap.on) capPaint(*j);
        const int64_t u = monotonicMs();
        ipcSend(20, j->pkt.data(), (uint32_t) j->n);
        static int seen = 0; if (j->photo || seen++ % 150 == 0) SLOGI("capture: %s, %zu windows, controllers %d, painted in %d ms", j->photo ? "photo" : "video", j->snap.on ? j->snap.layers.size() : 0, (int) j->hasEye, (int) (u - t));
        std::lock_guard<std::mutex> lk(gCapWork.mx);
        gCapWork.todo.erase(gCapWork.todo.begin()); gCapWork.idle.push_back(j);
    }
}
/** gCap.pktBuf goes to Metulas, with the menu on it. eye: the controllers, or nullptr. */
static void capSubmit(size_t n, const CapSnap &snap, const uint8_t *eye, bool photo) {
    CapJob *j = nullptr;
    {
        std::lock_guard<std::mutex> lk(gCapWork.mx);
        if (!photo && gCapWork.todo.size() >= 2) return;            // the last ones are still being painted
        if (!gCapWork.idle.empty()) { j = gCapWork.idle.back(); gCapWork.idle.pop_back(); }
        if (!gCapWork.run) { gCapWork.run = true; std::thread([] { setpriority(PRIO_PROCESS, (id_t) gettid(), 4); capLoop(); }).detach(); }
    }
    if (!j) j = new CapJob;
    j->pkt.swap(gCap.pktBuf); j->n = n; j->snap = snap; j->photo = photo; j->hasEye = snap.on && eye;
    if (j->hasEye) j->eye.assign(eye, eye + (size_t) OV_EYE_SZ * OV_EYE_SZ * 4);
    std::lock_guard<std::mutex> lk(gCapWork.mx);
    gCapWork.todo.push_back(j); gCapWork.cv.notify_one();
}
static bool capDue(int64_t nowMs) { return S.ipcConnected.load() && (S.photoPending.load() || ((S.capFlags.load() & 3) && nowMs - gCap.lastStreamMs >= 32)); }

/** menu: where its windows are in this frame, with view as the whole eye; nullptr while it is closed. */
static void maybeCaptureGameEye(const XrFrameEndInfo *fe, int64_t nowMs, const CapSnap *menu = nullptr) {
    // the same, for the part of the eye's picture that ends up in the photo: left, bottom, right, top
    auto part = [&](const float c[4]) {
        CapSnap s; if (!menu) return s;
        s = *menu; const CapView e = menu->view; s.eye = gCap.eyeView;
        s.view.l = e.l + (e.r - e.l) * c[0]; s.view.r = e.l + (e.r - e.l) * c[2]; s.view.d = e.d + (e.u - e.d) * c[1]; s.view.u = e.d + (e.u - e.d) * c[3];
        return s;
    };
    if ((S.gfx != GFX_GLES && S.gfx != GFX_VULKAN) || !S.ipcConnected.load() || !S.authVerified.load()) return;
    int flags = S.capFlags.load();
    bool doPhoto = S.photoPending.exchange(false);
    bool doV1Pause = S.v1PauseShotPending.exchange(false);
    bool doV1Cache = (S.menuVer == 3 || S.menuVer == 4) && !doV1Pause && !doPhoto && (nowMs - gCap.lastV1CacheMs >= 1500);
    bool doStream = (flags & 3) != 0 && (nowMs - gCap.lastStreamMs >= 32);
    if (!doPhoto && !doV1Pause && !doV1Cache && !doStream) return;

    const XrCompositionLayerProjection *proj = nullptr;
    for (uint32_t i = 0; i < fe->layerCount; i++) {
        if (fe->layers[i] && fe->layers[i]->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
            proj = (const XrCompositionLayerProjection *) fe->layers[i];
            break;
        }
    }
    if (!proj || proj->viewCount == 0) {
        if (doPhoto) S.photoPending.store(true);
        if (doV1Pause) S.v1PauseShotPending.store(true);
        return;
    }

    uint32_t eyeIdx = (S.capEye.load() == 1 && proj->viewCount >= 2) ? 1u : 0u;
    const XrSwapchainSubImage &sub = proj->views[eyeIdx].subImage;

    // ---- Full GPU Vulkan Eye Capture (Photo 1280x720 + 30FPS Video/Share 640x360 + v1 Pause Shot!) ----
    if (S.gfx == GFX_VULKAN) {
        VkImage srcVk = VK_NULL_HANDLE;
        VkFormat srcFmt = VK_FORMAT_R8G8B8A8_SRGB;
        uint32_t scW = 0, scH = 0;
        {
            std::lock_guard<std::mutex> lk(gScMtx);
            auto it = gGameScs.find((uint64_t) sub.swapchain);
            if (it != gGameScs.end() && !it->second.vkImgs.empty()) {
                uint32_t idx = it->second.hasRel ? it->second.lastRelIdx : it->second.lastAcqIdx;
                if (idx < it->second.vkImgs.size()) {
                    srcVk = it->second.vkImgs[idx];
                    srcFmt = (VkFormat) it->second.format;
                    scW = it->second.w; scH = it->second.h;
                }
            }
        }
        if (!srcVk || scW == 0 || scH == 0) {
            if (doPhoto) S.photoPending.store(true);
            if (doV1Pause) S.v1PauseShotPending.store(true);
            return;
        }
        int32_t rx = sub.imageRect.offset.x, ry = sub.imageRect.offset.y;
        int32_t rw = sub.imageRect.extent.width > 0 ? sub.imageRect.extent.width : (int32_t) scW;
        int32_t rh = sub.imageRect.extent.height > 0 ? sub.imageRect.extent.height : (int32_t) scH;
        auto cropFor = [&](uint32_t tw, uint32_t th, int32_t &x0, int32_t &y0, int32_t &x1, int32_t &y1) {
            float srcAr = (float) rw / std::max(1.f, (float) rh);
            float dstAr = (float) tw / (float) th;
            int32_t cw = rw, ch = rh;
            if (srcAr > dstAr) cw = std::max(1, (int32_t) lroundf(rh * dstAr));
            else ch = std::max(1, (int32_t) lroundf(rw / dstAr));
            x0 = std::max(0, rx + (rw - cw) / 2);
            y0 = std::max(0, ry + (rh - ch) / 2);
            x1 = std::min((int32_t) scW, x0 + cw);
            y1 = std::min((int32_t) scH, y0 + ch);
        };
        if (doPhoto) {
            int32_t x0, y0, x1, y1; cropFor(1280, 720, x0, y0, x1, y1);
            if (vkCaptureEyeToPkt(srcVk, srcFmt, sub.imageArrayIndex, x0, y0, x1, y1, 1280, 720, 4)) {
                const float c[4] = {(float) (x0 - rx) / rw, 1.f - (float) (y1 - ry) / rh, (float) (x1 - rx) / rw, 1.f - (float) (y0 - ry) / rh};
                capSubmit(5 + 1280 * 720 * 4, part(c), gCap.eyeNow ? gCap.eyeBuf.data() : nullptr, true);
            }
        }
        if (doV1Pause) {
            int32_t x0, y0, x1, y1; cropFor(640, 360, x0, y0, x1, y1);
            if (vkCaptureEyeToPkt(srcVk, srcFmt, sub.imageArrayIndex, x0, y0, x1, y1, 640, 360, 8)) {
                ipcSend(20, gCap.pktBuf.data(), (uint32_t) (5 + 640 * 360 * 4));
                if (!S.v1ReturnSent.exchange(true)) {
                    uint8_t op = 2; ipcSend(2, &op, 1);
                    triggerV1ReturnToHomeAsync();
                }
            }
        } else if (doV1Cache) {
            gCap.lastV1CacheMs = nowMs;
            int32_t x0, y0, x1, y1; cropFor(640, 360, x0, y0, x1, y1);
            if (vkCaptureEyeToPkt(srcVk, srcFmt, sub.imageArrayIndex, x0, y0, x1, y1, 640, 360, 8)) {
                std::lock_guard<std::mutex> lk(gCap.v1CacheMtx);
                gCap.v1CachePkt.assign(gCap.pktBuf.begin(), gCap.pktBuf.begin() + 5 + 640 * 360 * 4);
            }
        }
        if (doStream) {
            gCap.lastStreamMs = nowMs;
            int32_t x0, y0, x1, y1; cropFor(640, 360, x0, y0, x1, y1);
            if (vkCaptureEyeToPkt(srcVk, srcFmt, sub.imageArrayIndex, x0, y0, x1, y1, 640, 360, (uint8_t) (flags & 3))) {
                const float c[4] = {(float) (x0 - rx) / rw, 1.f - (float) (y1 - ry) / rh, (float) (x1 - rx) / rw, 1.f - (float) (y0 - ry) / rh};
                capSubmit(5 + 640 * 360 * 4, part(c), gCap.eyeNow ? gCap.eyeBuf.data() : nullptr, false);
            }
        }
        return;
    }

    if (eglGetCurrentContext() == EGL_NO_CONTEXT) {
        if (doPhoto) S.photoPending.store(true);
        if (doV1Pause) S.v1PauseShotPending.store(true);
        return;
    }

    GLuint srcTex = 0;
    uint32_t scW = 0, scH = 0, arrSz = 1;
    bool enc = false;
    {
        std::lock_guard<std::mutex> lk(gScMtx);
        auto it = gGameScs.find((uint64_t) sub.swapchain);
        if (it != gGameScs.end() && !it->second.glImgs.empty()) {
            enc = it->second.format == 0x8C43 || it->second.format == 0x8C41;       // sRGB with and without alpha
            uint32_t idx = it->second.hasRel ? it->second.lastRelIdx : it->second.lastAcqIdx;
            if (idx < it->second.glImgs.size()) {
                srcTex = it->second.glImgs[idx];
                scW = it->second.w; scH = it->second.h; arrSz = it->second.arraySize;
            }
        }
    }
    if (!srcTex || scW == 0 || scH == 0) {
        if (doPhoto) S.photoPending.store(true);
        if (doV1Pause) S.v1PauseShotPending.store(true);
        return;
    }
    if (!initEyeCaptureGl()) return;

    GLint prevFbo = 0, prevVp[4] = {0}, prevProg = 0, prevVao = 0, prevActTex = 0, prevTex2D = 0, prevTexArr = 0, prevPbo = 0, prevPack = 4;
    GLboolean prevBlend = glIsEnabled(GL_BLEND), prevDepth = glIsEnabled(GL_DEPTH_TEST), prevCull = glIsEnabled(GL_CULL_FACE), prevScis = glIsEnabled(GL_SCISSOR_TEST);
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    glGetIntegerv(GL_VIEWPORT, prevVp);
    glGetIntegerv(GL_CURRENT_PROGRAM, &prevProg);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &prevActTex);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex2D);
    glGetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY, &prevTexArr);
    GLint prevSmp = 0; glGetIntegerv(GL_SAMPLER_BINDING, &prevSmp);
    float cut[4] = {0, 0, 1, 1};        // the part of the eye's picture that was taken: left, bottom, right, top
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &prevPbo);
    glGetIntegerv(GL_PACK_ALIGNMENT, &prevPack);

    glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_SCISSOR_TEST);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);

    float rx = (float) sub.imageRect.offset.x / (float) scW;
    float ry = (float) sub.imageRect.offset.y / (float) scH;
    float rw = (sub.imageRect.extent.width > 0 ? (float) sub.imageRect.extent.width : (float) scW) / (float) scW;
    float rh = (sub.imageRect.extent.height > 0 ? (float) sub.imageRect.extent.height : (float) scH) / (float) scH;
    bool isArr = (arrSz > 1);

    auto drawToTex = [&](GLuint dstTex, int tw, int th) {
        float srcAr = (rw * (float) scW) / std::max(1.f, rh * (float) scH);
        float dstAr = (float) tw / (float) th;
        float u0 = rx, v0 = ry, du = rw, dv = rh;
        if (srcAr > dstAr) { float n = du * (dstAr / srcAr); u0 += (du - n) * 0.5f; du = n; }
        else { float n = dv * (srcAr / dstAr); v0 += (dv - n) * 0.5f; dv = n; }

        glBindFramebuffer(GL_FRAMEBUFFER, gCap.fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, dstTex, 0);
        glViewport(0, 0, tw, th);
        glActiveTexture(GL_TEXTURE0);
        if (isArr) {
            glUseProgram(gCap.progArr);
            glBindTexture(GL_TEXTURE_2D_ARRAY, srcTex);
            glUniform1i(gCap.uTexArr, 0);
            glUniform4f(gCap.uRectArr, u0, v0, du, dv);
            glUniform1f(gCap.uLayArr, (float) sub.imageArrayIndex);
            glUniform1f(gCap.uEncArr, enc && !gCap.raw ? 1.f : 0.f);
        } else {
            glUseProgram(gCap.prog2D);
            glBindTexture(GL_TEXTURE_2D, srcTex);
            glUniform1i(gCap.uTex2D, 0);
            glUniform4f(gCap.uRect2D, u0, v0, du, dv);
            glUniform1f(gCap.uEnc2D, enc && !gCap.raw ? 1.f : 0.f);
        }
        glBindVertexArray(gCap.vao);
        glBindSampler(0, gCap.smp);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindSampler(0, (GLuint) prevSmp);
        cut[0] = (u0 - rx) / rw; cut[1] = (v0 - ry) / rh; cut[2] = cut[0] + du / rw; cut[3] = cut[1] + dv / rh;
    };

    if (doPhoto) {
        const int pw = 1280, ph = 720;
        if (!gCap.photoTex) {
            glGenTextures(1, &gCap.photoTex);
            glBindTexture(GL_TEXTURE_2D, gCap.photoTex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, pw, ph, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        }
        drawToTex(gCap.photoTex, pw, ph);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        size_t nb = (size_t) pw * ph * 4;
        if (gCap.pktBuf.size() < 5 + nb) gCap.pktBuf.resize(5 + nb);
        gCap.pktBuf[0] = 4;
        uint16_t uw = (uint16_t) pw, uh = (uint16_t) ph;
        memcpy(gCap.pktBuf.data() + 1, &uw, 2);
        memcpy(gCap.pktBuf.data() + 3, &uh, 2);
        glReadPixels(0, 0, pw, ph, GL_RGBA, GL_UNSIGNED_BYTE, gCap.pktBuf.data() + 5);
        capSubmit(5 + nb, part(cut), gCap.eyeNow ? gCap.eyeBuf.data() : nullptr, true);
    }

    if (doV1Pause || doV1Cache) {
        // Silent in-game snapshot for 2019 Quest v1 Home Paused screen (mask=8, NO sound/toast/gallery!)
        const int pw = doV1Pause ? 960 : 640;
        const int ph = doV1Pause ? 540 : 360;
        if (!gCap.photoTex) {
            glGenTextures(1, &gCap.photoTex);
            glBindTexture(GL_TEXTURE_2D, gCap.photoTex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1280, 720, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        }
        drawToTex(gCap.photoTex, pw, ph);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        size_t nb = (size_t) pw * ph * 4;
        if (doV1Pause) {
            if (gCap.pktBuf.size() < 5 + nb) gCap.pktBuf.resize(5 + nb);
            gCap.pktBuf[0] = 8;
            uint16_t uw = (uint16_t) pw, uh = (uint16_t) ph;
            memcpy(gCap.pktBuf.data() + 1, &uw, 2);
            memcpy(gCap.pktBuf.data() + 3, &uh, 2);
            glReadPixels(0, 0, pw, ph, GL_RGBA, GL_UNSIGNED_BYTE, gCap.pktBuf.data() + 5);
            ipcSend(20, gCap.pktBuf.data(), (uint32_t) (5 + nb));
            if (!S.v1ReturnSent.exchange(true)) {
                uint8_t op = 2; ipcSend(2, &op, 1);
                triggerV1ReturnToHomeAsync();
            }
        } else {
            gCap.lastV1CacheMs = nowMs;
            std::lock_guard<std::mutex> lk(gCap.v1CacheMtx);
            if (gCap.v1CachePkt.size() < 5 + nb) gCap.v1CachePkt.resize(5 + nb);
            gCap.v1CachePkt[0] = 8;
            uint16_t uw = (uint16_t) pw, uh = (uint16_t) ph;
            memcpy(gCap.v1CachePkt.data() + 1, &uw, 2);
            memcpy(gCap.v1CachePkt.data() + 3, &uh, 2);
            glReadPixels(0, 0, pw, ph, GL_RGBA, GL_UNSIGNED_BYTE, gCap.v1CachePkt.data() + 5);
        }
    }

    if (doStream) {
        gCap.lastStreamMs = nowMs;
        int sw = (flags & 2) ? 864 : 640;
        int sh = (flags & 2) ? 480 : 360;
        size_t nb = (size_t) sw * sh * 4;
        if (!gCap.streamTex || gCap.streamW != sw || gCap.streamH != sh) {
            if (!gCap.streamTex) glGenTextures(1, &gCap.streamTex);
            glBindTexture(GL_TEXTURE_2D, gCap.streamTex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, sw, sh, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            for (int i = 0; i < 2; i++) {
                glBindBuffer(GL_PIXEL_PACK_BUFFER, gCap.pbo[i]);
                glBufferData(GL_PIXEL_PACK_BUFFER, nb, nullptr, GL_STREAM_READ);
            }
            glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
            gCap.streamW = sw; gCap.streamH = sh;
            gCap.pboPrimed = false; gCap.pboIdx = 0;
        }
        drawToTex(gCap.streamTex, sw, sh);
        int cur = gCap.pboIdx, prv = 1 - cur;
        glBindBuffer(GL_PIXEL_PACK_BUFFER, gCap.pbo[cur]);
        glReadPixels(0, 0, sw, sh, GL_RGBA, GL_UNSIGNED_BYTE, 0);
        gCap.snap[cur] = part(cut);
        if (gCap.pboPrimed) {
            glBindBuffer(GL_PIXEL_PACK_BUFFER, gCap.pbo[prv]);
            void *ptr = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, nb, GL_MAP_READ_BIT);
            if (ptr) {
                if (gCap.pktBuf.size() < 5 + nb) gCap.pktBuf.resize(5 + nb);
                gCap.pktBuf[0] = (uint8_t) (gCap.pboMask & 3);
                uint16_t uw = (uint16_t) sw, uh = (uint16_t) sh;
                memcpy(gCap.pktBuf.data() + 1, &uw, 2);
                memcpy(gCap.pktBuf.data() + 3, &uh, 2);
                memcpy(gCap.pktBuf.data() + 5, ptr, nb);
                glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
                const void *eye = nullptr;
                if (gCap.eyeIn[prv] && gCap.snap[prv].on) {
                    glBindBuffer(GL_PIXEL_PACK_BUFFER, gCap.eyePbo[prv]);
                    eye = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, (GLsizeiptr) OV_EYE_SZ * OV_EYE_SZ * 4, GL_MAP_READ_BIT);
                }
                capSubmit(5 + nb, gCap.snap[prv], (const uint8_t *) eye, false);
                if (eye) glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
            }
        }
        gCap.eyeIn[prv] = false;
        gCap.pboMask = flags & 3;
        gCap.pboPrimed = true;
        gCap.pboIdx = prv;
    }

    glBindBuffer(GL_PIXEL_PACK_BUFFER, (GLuint) prevPbo);
    glPixelStorei(GL_PACK_ALIGNMENT, prevPack);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, (GLuint) prevTex2D);
    glBindTexture(GL_TEXTURE_2D_ARRAY, (GLuint) prevTexArr);
    glActiveTexture((GLenum) prevActTex);
    glBindVertexArray((GLuint) prevVao);
    glUseProgram((GLuint) prevProg);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint) prevFbo);
    glViewport(prevVp[0], prevVp[1], prevVp[2], prevVp[3]);
    if (prevBlend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
    if (prevDepth) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
    if (prevCull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
    if (prevScis) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
}

// ---- Zero-Swim Center-1:1 Peripheral-Stretch FOV Warp (BOTH GLES & Vulkan!) ----
struct FovWarpPC {
    float realTan[4];
    float gameTan[4];
    float subRect[4];
    float warpX[4];
    float warpY[4];
};
struct VkFovSrcCache {
    VkImage img = VK_NULL_HANDLE;
    VkFormat fmt = VK_FORMAT_UNDEFINED;
    bool isArr = false;
    uint32_t layers = 1;
    VkImageView view = VK_NULL_HANDLE;
    VkDescriptorSet ds = VK_NULL_HANDLE;
};
static struct {
    XrSwapchain sc[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
    std::vector<uint32_t> glImgs[2];
    std::vector<VkImage> vkImgs[2];
    uint32_t outW = 0, outH = 0;
    int64_t fmt = 0;
    bool loggedActive = false;

    // GLES warp resources
    GLuint glFbo = 0, glVao = 0, glVbo = 0, glProg2D = 0, glProgArr = 0;
    GLint u2Tex = -1, u2Real = -1, u2Game = -1, u2Sub = -1, u2WX = -1, u2WY = -1;
    GLint uATex = -1, uAReal = -1, uAGame = -1, uASub = -1, uAWX = -1, uAWY = -1;

    // Vulkan warp resources
    bool vkFnsLoaded = false;
    bool vkPipeReady = false;
    VkCommandBuffer vkCmd = VK_NULL_HANDLE;
    VkFence vkFence = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
    VkDescriptorPool dpool = VK_NULL_HANDLE;
    VkPipelineLayout pipeLayout = VK_NULL_HANDLE;
    VkRenderPass rp = VK_NULL_HANDLE;
    VkPipeline pipe2D = VK_NULL_HANDLE, pipeArr = VK_NULL_HANDLE;
    std::vector<VkImageView> dstViews[2];
    std::vector<VkFramebuffer> dstFbs[2];
    std::vector<VkFovSrcCache> srcCache;

    PFN_vkCreateShaderModule CreateShaderModule = nullptr;
    PFN_vkDestroyShaderModule DestroyShaderModule = nullptr;
    PFN_vkCreateSampler CreateSampler = nullptr;
    PFN_vkDestroySampler DestroySampler = nullptr;
    PFN_vkCreateDescriptorSetLayout CreateDescriptorSetLayout = nullptr;
    PFN_vkDestroyDescriptorSetLayout DestroyDescriptorSetLayout = nullptr;
    PFN_vkCreateDescriptorPool CreateDescriptorPool = nullptr;
    PFN_vkDestroyDescriptorPool DestroyDescriptorPool = nullptr;
    PFN_vkResetDescriptorPool ResetDescriptorPool = nullptr;
    PFN_vkAllocateDescriptorSets AllocateDescriptorSets = nullptr;
    PFN_vkUpdateDescriptorSets UpdateDescriptorSets = nullptr;
    PFN_vkCreatePipelineLayout CreatePipelineLayout = nullptr;
    PFN_vkDestroyPipelineLayout DestroyPipelineLayout = nullptr;
    PFN_vkCreateRenderPass CreateRenderPass = nullptr;
    PFN_vkDestroyRenderPass DestroyRenderPass = nullptr;
    PFN_vkCreateGraphicsPipelines CreateGraphicsPipelines = nullptr;
    PFN_vkDestroyPipeline DestroyPipeline = nullptr;
    PFN_vkCreateImageView CreateImageView = nullptr;
    PFN_vkDestroyImageView DestroyImageView = nullptr;
    PFN_vkCreateFramebuffer CreateFramebuffer = nullptr;
    PFN_vkDestroyFramebuffer DestroyFramebuffer = nullptr;
    PFN_vkCmdBeginRenderPass CmdBeginRenderPass = nullptr;
    PFN_vkCmdEndRenderPass CmdEndRenderPass = nullptr;
    PFN_vkCmdBindPipeline CmdBindPipeline = nullptr;
    PFN_vkCmdBindDescriptorSets CmdBindDescriptorSets = nullptr;
    PFN_vkCmdPushConstants CmdPushConstants = nullptr;
    PFN_vkCmdSetViewport CmdSetViewport = nullptr;
    PFN_vkCmdSetScissor CmdSetScissor = nullptr;
    PFN_vkCmdDraw CmdDraw = nullptr;
    PFN_vkDeviceWaitIdle DeviceWaitIdle = nullptr;
} gFov;

/** How much the middle of the picture takes part in a field of view of s (1 = as it is). In a game on a screen all of it shrinks; in VR the middle
 *  then turns at another speed than your head, which makes people sick. Half of the change is as much as new glasses do. The edges take the rest. */
static inline float shimFovMiddle(float a0, float s) { return 0.5f * (std::min(1.28f, std::max(0.25f, atanf(tanf(a0) * s))) / a0 - 1.f); }
static inline float evalShimFovAngle(float a, float a0, float k, float p, float c) {
    float u = fabsf(a) / a0;
    return a * (1.0f + c + k * powf(std::max(u, 1e-6f), p - 1.0f));
}

static void computeShimFovAxis(float a0, float s, float maxP, float c, float &outK, float &outP) {
    float b0 = std::min(1.28f, std::max(0.25f, atanf(tanf(a0) * s)));
    float k = b0 / a0 - 1.f - c;
    float p = (k < -1e-4f) ? std::min(maxP, (0.85f + c) / (-k)) : maxP;
    outK = k; outP = std::max(1.05f, p);
}

static inline float scaleShimRectilinearFov(float a, float s) {
    return std::max(-1.32f, std::min(1.32f, atanf(tanf(a) * s)));
}

static void resetFovWarpState(bool destroyVk) {
    if (destroyVk && S.vk.dev && gFov.vkFnsLoaded) {
        if (gFov.DeviceWaitIdle) gFov.DeviceWaitIdle(S.vk.dev);
        for (int e = 0; e < 2; e++) {
            for (auto fb : gFov.dstFbs[e]) if (fb && gFov.DestroyFramebuffer) gFov.DestroyFramebuffer(S.vk.dev, fb, nullptr);
            for (auto iv : gFov.dstViews[e]) if (iv && gFov.DestroyImageView) gFov.DestroyImageView(S.vk.dev, iv, nullptr);
            gFov.dstFbs[e].clear(); gFov.dstViews[e].clear();
        }
        for (auto &c : gFov.srcCache) if (c.view && gFov.DestroyImageView) gFov.DestroyImageView(S.vk.dev, c.view, nullptr);
        gFov.srcCache.clear();
        if (gFov.pipe2D && gFov.DestroyPipeline) { gFov.DestroyPipeline(S.vk.dev, gFov.pipe2D, nullptr); gFov.pipe2D = VK_NULL_HANDLE; }
        if (gFov.pipeArr && gFov.DestroyPipeline) { gFov.DestroyPipeline(S.vk.dev, gFov.pipeArr, nullptr); gFov.pipeArr = VK_NULL_HANDLE; }
        if (gFov.rp && gFov.DestroyRenderPass) { gFov.DestroyRenderPass(S.vk.dev, gFov.rp, nullptr); gFov.rp = VK_NULL_HANDLE; }
        if (gFov.pipeLayout && gFov.DestroyPipelineLayout) { gFov.DestroyPipelineLayout(S.vk.dev, gFov.pipeLayout, nullptr); gFov.pipeLayout = VK_NULL_HANDLE; }
        if (gFov.dpool && gFov.DestroyDescriptorPool) { gFov.DestroyDescriptorPool(S.vk.dev, gFov.dpool, nullptr); gFov.dpool = VK_NULL_HANDLE; }
        if (gFov.dsl && gFov.DestroyDescriptorSetLayout) { gFov.DestroyDescriptorSetLayout(S.vk.dev, gFov.dsl, nullptr); gFov.dsl = VK_NULL_HANDLE; }
        if (gFov.sampler && gFov.DestroySampler) { gFov.DestroySampler(S.vk.dev, gFov.sampler, nullptr); gFov.sampler = VK_NULL_HANDLE; }
        if (gCap.vkBlitImg && gCap.DestroyImage) { gCap.DestroyImage(S.vk.dev, gCap.vkBlitImg, nullptr); gCap.vkBlitImg = VK_NULL_HANDLE; }
        if (gCap.vkBlitMem && gCap.FreeMemory) { gCap.FreeMemory(S.vk.dev, gCap.vkBlitMem, nullptr); gCap.vkBlitMem = VK_NULL_HANDLE; }
        gCap.vkBlitW = 0; gCap.vkBlitH = 0;
    } else {
        for (int e = 0; e < 2; e++) { gFov.dstFbs[e].clear(); gFov.dstViews[e].clear(); }
        gFov.srcCache.clear();
        gFov.pipe2D = VK_NULL_HANDLE; gFov.pipeArr = VK_NULL_HANDLE;
        gFov.rp = VK_NULL_HANDLE; gFov.pipeLayout = VK_NULL_HANDLE;
        gFov.dpool = VK_NULL_HANDLE; gFov.dsl = VK_NULL_HANDLE; gFov.sampler = VK_NULL_HANDLE;
        gFov.vkCmd = VK_NULL_HANDLE; gFov.vkFence = VK_NULL_HANDLE;
        gFov.vkFnsLoaded = false;
        gCap.vkBlitImg = VK_NULL_HANDLE; gCap.vkBlitMem = VK_NULL_HANDLE;
        gCap.vkBlitW = 0; gCap.vkBlitH = 0; gCap.vkCapFnsLoaded = false;
    }
    gFov.vkPipeReady = false;
    auto fnDestroySc = realSym<PFN_xrDestroySwapchain>("xrDestroySwapchain");
    for (int e = 0; e < 2; e++) {
        if (destroyVk && gFov.sc[e] && fnDestroySc) fnDestroySc(gFov.sc[e]);
        gFov.sc[e] = XR_NULL_HANDLE;
        gFov.glImgs[e].clear();
        gFov.vkImgs[e].clear();
    }
    gFov.outW = 0; gFov.outH = 0; gFov.fmt = 0;
    gFov.loggedActive = false;
}

static bool initGlesFovWarp() {
    if (gFov.glProg2D && gFov.glProgArr) return true;
    const char *vs = R"(#version 300 es
layout(location=0) in vec2 aPos;
out vec2 vUV;
void main() {
    gl_Position = vec4(aPos, 0.0, 1.0);
    vUV = aPos * 0.5 + 0.5;
})";
    const char *fs2 = R"(#version 300 es
precision highp float;
in vec2 vUV;
uniform sampler2D uTex;
uniform vec4 uRealTan;
uniform vec4 uGameTan;
uniform vec4 uSubRect;
uniform vec4 uWarpX;
uniform vec4 uWarpY;
out vec4 o;
void main() {
    float tx = mix(uRealTan.x, uRealTan.y, vUV.x);
    float ty = mix(uRealTan.z, uRealTan.w, vUV.y);
    float ax = atan(tx);
    float ay = atan(ty);
    float ux = max(abs(ax) / uWarpX.x, 1e-6);
    float uy = max(abs(ay) / uWarpX.w, 1e-6);
    float bx = ax * (1.0 + uWarpY.w + uWarpX.y * pow(ux, uWarpX.z - 1.0));
    float by = ay * (1.0 + uWarpY.w + uWarpY.x * pow(uy, uWarpY.y - 1.0));
    float su = (tan(bx) - uGameTan.x) / (uGameTan.y - uGameTan.x);
    float sv = (tan(by) - uGameTan.z) / (uGameTan.w - uGameTan.z);
    vec2 suv = uSubRect.xy + clamp(vec2(su, sv), 0.0, 1.0) * uSubRect.zw;
    o = texture(uTex, suv);
})";
    const char *fsA = R"(#version 300 es
precision highp float;
precision highp sampler2DArray;
in vec2 vUV;
uniform sampler2DArray uTex;
uniform vec4 uRealTan;
uniform vec4 uGameTan;
uniform vec4 uSubRect;
uniform vec4 uWarpX;
uniform vec4 uWarpY;
out vec4 o;
void main() {
    float tx = mix(uRealTan.x, uRealTan.y, vUV.x);
    float ty = mix(uRealTan.z, uRealTan.w, vUV.y);
    float ax = atan(tx);
    float ay = atan(ty);
    float ux = max(abs(ax) / uWarpX.x, 1e-6);
    float uy = max(abs(ay) / uWarpX.w, 1e-6);
    float bx = ax * (1.0 + uWarpY.w + uWarpX.y * pow(ux, uWarpX.z - 1.0));
    float by = ay * (1.0 + uWarpY.w + uWarpY.x * pow(uy, uWarpY.y - 1.0));
    float su = (tan(bx) - uGameTan.x) / (uGameTan.y - uGameTan.x);
    float sv = (tan(by) - uGameTan.z) / (uGameTan.w - uGameTan.z);
    vec2 suv = uSubRect.xy + clamp(vec2(su, sv), 0.0, 1.0) * uSubRect.zw;
    o = texture(uTex, vec3(suv, uWarpY.z));
})";
    gFov.glProg2D  = compileProg(vs, fs2);
    gFov.glProgArr = compileProg(vs, fsA);
    if (!gFov.glProg2D || !gFov.glProgArr) return false;
    gFov.u2Tex  = glGetUniformLocation(gFov.glProg2D, "uTex");
    gFov.u2Real = glGetUniformLocation(gFov.glProg2D, "uRealTan");
    gFov.u2Game = glGetUniformLocation(gFov.glProg2D, "uGameTan");
    gFov.u2Sub  = glGetUniformLocation(gFov.glProg2D, "uSubRect");
    gFov.u2WX   = glGetUniformLocation(gFov.glProg2D, "uWarpX");
    gFov.u2WY   = glGetUniformLocation(gFov.glProg2D, "uWarpY");
    gFov.uATex  = glGetUniformLocation(gFov.glProgArr, "uTex");
    gFov.uAReal = glGetUniformLocation(gFov.glProgArr, "uRealTan");
    gFov.uAGame = glGetUniformLocation(gFov.glProgArr, "uGameTan");
    gFov.uASub  = glGetUniformLocation(gFov.glProgArr, "uSubRect");
    gFov.uAWX   = glGetUniformLocation(gFov.glProgArr, "uWarpX");
    gFov.uAWY   = glGetUniformLocation(gFov.glProgArr, "uWarpY");
    if (!gFov.glFbo) glGenFramebuffers(1, &gFov.glFbo);
    if (!gFov.glVao) {
        static const float tri[6] = { -1.f, -1.f,  3.f, -1.f,  -1.f, 3.f };
        GLint prevVao = 0, prevAb = 0;
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prevAb);
        glGenVertexArrays(1, &gFov.glVao);
        glGenBuffers(1, &gFov.glVbo);
        glBindVertexArray(gFov.glVao);
        glBindBuffer(GL_ARRAY_BUFFER, gFov.glVbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(tri), tri, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
        glBindVertexArray((GLuint) prevVao);
        glBindBuffer(GL_ARRAY_BUFFER, (GLuint) prevAb);
    }
    return gFov.glFbo != 0;
}

static bool ensureFovSwapchains(uint32_t w, uint32_t h, int64_t fmt) {
    if (gFov.sc[0] && gFov.sc[1] && gFov.outW == w && gFov.outH == h && gFov.fmt == fmt) return true;
    resetFovWarpState(true);
    auto fnCreateSc = realSym<PFN_xrCreateSwapchain>("xrCreateSwapchain");
    auto fnEnumImg  = realSym<PFN_xrEnumerateSwapchainImages>("xrEnumerateSwapchainImages");
    if (!fnCreateSc || !fnEnumImg || !S.sess || w == 0 || h == 0) return false;
    int64_t useFmt = fmt ? fmt : S.swapFmt;
    for (int e = 0; e < 2; e++) {
        XrSwapchainCreateInfo sci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        sci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        sci.format = useFmt; sci.sampleCount = 1;
        sci.width = w; sci.height = h;
        sci.faceCount = 1; sci.arraySize = 1; sci.mipCount = 1;
        if (XR_FAILED(fnCreateSc(S.sess, &sci, &gFov.sc[e]))) {
            resetFovWarpState(true);
            return false;
        }
        uint32_t ni = 0; fnEnumImg(gFov.sc[e], 0, &ni, nullptr);
        if (S.gfx == GFX_GLES) {
            std::vector<XrSwapchainImageOpenGLESKHR> imgs(ni, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
            fnEnumImg(gFov.sc[e], ni, &ni, (XrSwapchainImageBaseHeader *) imgs.data());
            gFov.glImgs[e].resize(ni);
            for (uint32_t k = 0; k < ni; k++) gFov.glImgs[e][k] = imgs[k].image;
        } else if (S.gfx == GFX_VULKAN) {
            std::vector<XrSwapchainImageVulkanKHR> imgs(ni, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR});
            fnEnumImg(gFov.sc[e], ni, &ni, (XrSwapchainImageBaseHeader *) imgs.data());
            gFov.vkImgs[e].resize(ni);
            for (uint32_t k = 0; k < ni; k++) gFov.vkImgs[e][k] = imgs[k].image;
        }
    }
    gFov.outW = w; gFov.outH = h; gFov.fmt = useFmt;
    return true;
}

static bool initVkFovWarpPipeline() {
    if (gFov.vkPipeReady) return true;
    if (!initVulkanUploader() || !S.vk.dev) return false;
    if (!gFov.vkFnsLoaded) {
        void *vkLib = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
        if (!vkLib) return false;
        auto gdpa = (PFN_vkGetDeviceProcAddr) dlsym(vkLib, "vkGetDeviceProcAddr");
        if (!gdpa) return false;
        #define LOAD_VKF(n) gFov.n = (decltype(gFov.n)) gdpa(S.vk.dev, "vk" #n)
        LOAD_VKF(CreateShaderModule); LOAD_VKF(DestroyShaderModule);
        LOAD_VKF(CreateSampler); LOAD_VKF(DestroySampler);
        LOAD_VKF(CreateDescriptorSetLayout); LOAD_VKF(DestroyDescriptorSetLayout);
        LOAD_VKF(CreateDescriptorPool); LOAD_VKF(DestroyDescriptorPool); LOAD_VKF(ResetDescriptorPool);
        LOAD_VKF(AllocateDescriptorSets); LOAD_VKF(UpdateDescriptorSets);
        LOAD_VKF(CreatePipelineLayout); LOAD_VKF(DestroyPipelineLayout);
        LOAD_VKF(CreateRenderPass); LOAD_VKF(DestroyRenderPass);
        LOAD_VKF(CreateGraphicsPipelines); LOAD_VKF(DestroyPipeline);
        LOAD_VKF(CreateImageView); LOAD_VKF(DestroyImageView);
        LOAD_VKF(CreateFramebuffer); LOAD_VKF(DestroyFramebuffer);
        LOAD_VKF(CmdBeginRenderPass); LOAD_VKF(CmdEndRenderPass);
        LOAD_VKF(CmdBindPipeline); LOAD_VKF(CmdBindDescriptorSets); LOAD_VKF(CmdPushConstants);
        LOAD_VKF(CmdSetViewport); LOAD_VKF(CmdSetScissor); LOAD_VKF(CmdDraw);
        LOAD_VKF(DeviceWaitIdle);
        #undef LOAD_VKF
        if (!gFov.CreateShaderModule || !gFov.CreateGraphicsPipelines || !gFov.CmdDraw) return false;
        gFov.vkFnsLoaded = true;
    }
    if (!gFov.vkCmd) {
        VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, S.vk.pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        if (S.vk.AllocateCommandBuffers(S.vk.dev, &cai, &gFov.vkCmd) != VK_SUCCESS) return false;
    }
    if (!gFov.vkFence) {
        VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, 0};
        if (S.vk.CreateFence(S.vk.dev, &fci, nullptr, &gFov.vkFence) != VK_SUCCESS) return false;
    }
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = VK_FILTER_LINEAR; sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (gFov.CreateSampler(S.vk.dev, &sci, nullptr, &gFov.sampler) != VK_SUCCESS) return false;

    VkDescriptorSetLayoutBinding bind{};
    bind.binding = 0; bind.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bind.descriptorCount = 1; bind.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo dslci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dslci.bindingCount = 1; dslci.pBindings = &bind;
    if (gFov.CreateDescriptorSetLayout(S.vk.dev, &dslci, nullptr, &gFov.dsl) != VK_SUCCESS) return false;

    VkDescriptorPoolSize dps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 64};
    VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpci.maxSets = 64; dpci.poolSizeCount = 1; dpci.pPoolSizes = &dps;
    if (gFov.CreateDescriptorPool(S.vk.dev, &dpci, nullptr, &gFov.dpool) != VK_SUCCESS) return false;

    VkPushConstantRange pcr{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(FovWarpPC)};
    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plci.setLayoutCount = 1; plci.pSetLayouts = &gFov.dsl;
    plci.pushConstantRangeCount = 1; plci.pPushConstantRanges = &pcr;
    if (gFov.CreatePipelineLayout(S.vk.dev, &plci, nullptr, &gFov.pipeLayout) != VK_SUCCESS) return false;

    VkAttachmentDescription att{};
    att.format = (VkFormat) gFov.fmt;
    att.samples = VK_SAMPLE_COUNT_1_BIT;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    att.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sp{};
    sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sp.colorAttachmentCount = 1; sp.pColorAttachments = &ref;
    VkRenderPassCreateInfo rpci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpci.attachmentCount = 1; rpci.pAttachments = &att;
    rpci.subpassCount = 1; rpci.pSubpasses = &sp;
    if (gFov.CreateRenderPass(S.vk.dev, &rpci, nullptr, &gFov.rp) != VK_SUCCESS) return false;

    auto mkMod = [&](const uint32_t *code, size_t bytes) -> VkShaderModule {
        VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, bytes, code};
        VkShaderModule m = VK_NULL_HANDLE;
        return (gFov.CreateShaderModule(S.vk.dev, &smci, nullptr, &m) == VK_SUCCESS) ? m : VK_NULL_HANDLE;
    };
    VkShaderModule vm = mkMod(SPV_FOV_VERT, sizeof(SPV_FOV_VERT));
    VkShaderModule f2 = mkMod(SPV_FOV_FRAG_2D, sizeof(SPV_FOV_FRAG_2D));
    VkShaderModule fa = mkMod(SPV_FOV_FRAG_ARR, sizeof(SPV_FOV_FRAG_ARR));
    if (!vm || !f2 || !fa) {
        if (vm) gFov.DestroyShaderModule(S.vk.dev, vm, nullptr);
        if (f2) gFov.DestroyShaderModule(S.vk.dev, f2, nullptr);
        if (fa) gFov.DestroyShaderModule(S.vk.dev, fa, nullptr);
        return false;
    }

    auto mkPipe = [&](VkShaderModule fm) -> VkPipeline {
        VkPipelineShaderStageCreateInfo stg[2] = {
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vm, "main", nullptr},
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fm, "main", nullptr}
        };
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        vp.viewportCount = 1; vp.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE; rs.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState cba{};
        cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        cb.attachmentCount = 1; cb.pAttachments = &cba;
        VkDynamicState ds[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dyn{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dyn.dynamicStateCount = 2; dyn.pDynamicStates = ds;
        VkGraphicsPipelineCreateInfo gpci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        gpci.stageCount = 2; gpci.pStages = stg;
        gpci.pVertexInputState = &vi; gpci.pInputAssemblyState = &ia;
        gpci.pViewportState = &vp; gpci.pRasterizationState = &rs;
        gpci.pMultisampleState = &ms; gpci.pColorBlendState = &cb;
        gpci.pDynamicState = &dyn; gpci.layout = gFov.pipeLayout; gpci.renderPass = gFov.rp;
        VkPipeline p = VK_NULL_HANDLE;
        return (gFov.CreateGraphicsPipelines(S.vk.dev, VK_NULL_HANDLE, 1, &gpci, nullptr, &p) == VK_SUCCESS) ? p : VK_NULL_HANDLE;
    };
    gFov.pipe2D  = mkPipe(f2);
    gFov.pipeArr = mkPipe(fa);
    gFov.DestroyShaderModule(S.vk.dev, vm, nullptr);
    gFov.DestroyShaderModule(S.vk.dev, f2, nullptr);
    gFov.DestroyShaderModule(S.vk.dev, fa, nullptr);
    if (!gFov.pipe2D || !gFov.pipeArr) return false;

    for (int e = 0; e < 2; e++) {
        size_t ni = gFov.vkImgs[e].size();
        gFov.dstViews[e].resize(ni, VK_NULL_HANDLE);
        gFov.dstFbs[e].resize(ni, VK_NULL_HANDLE);
        for (size_t k = 0; k < ni; k++) {
            VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            ivci.image = gFov.vkImgs[e][k];
            ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            ivci.format = (VkFormat) gFov.fmt;
            ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            if (gFov.CreateImageView(S.vk.dev, &ivci, nullptr, &gFov.dstViews[e][k]) != VK_SUCCESS) return false;
            VkFramebufferCreateInfo fbci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            fbci.renderPass = gFov.rp; fbci.attachmentCount = 1; fbci.pAttachments = &gFov.dstViews[e][k];
            fbci.width = gFov.outW; fbci.height = gFov.outH; fbci.layers = 1;
            if (gFov.CreateFramebuffer(S.vk.dev, &fbci, nullptr, &gFov.dstFbs[e][k]) != VK_SUCCESS) return false;
        }
    }
    gFov.vkPipeReady = true;
    return true;
}

static VkDescriptorSet getOrCreateVkFovSrcDs(VkImage img, VkFormat fmt, bool isArr, uint32_t layers) {
    for (auto &c : gFov.srcCache) {
        if (c.img == img && c.fmt == fmt && c.isArr == isArr) return c.ds;
    }
    if (gFov.srcCache.size() >= 48) {
        if (gFov.DeviceWaitIdle) gFov.DeviceWaitIdle(S.vk.dev);
        for (auto &c : gFov.srcCache) if (c.view) gFov.DestroyImageView(S.vk.dev, c.view, nullptr);
        gFov.srcCache.clear();
        if (gFov.ResetDescriptorPool) gFov.ResetDescriptorPool(S.vk.dev, gFov.dpool, 0);
    }
    VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    ivci.image = img;
    ivci.viewType = isArr ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = fmt;
    ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, isArr ? layers : 1u};
    VkImageView view = VK_NULL_HANDLE;
    if (gFov.CreateImageView(S.vk.dev, &ivci, nullptr, &view) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    dsai.descriptorPool = gFov.dpool; dsai.descriptorSetCount = 1; dsai.pSetLayouts = &gFov.dsl;
    VkDescriptorSet ds = VK_NULL_HANDLE;
    if (gFov.AllocateDescriptorSets(S.vk.dev, &dsai, &ds) != VK_SUCCESS) {
        gFov.DestroyImageView(S.vk.dev, view, nullptr);
        return VK_NULL_HANDLE;
    }
    VkDescriptorImageInfo dii{gFov.sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet wds{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    wds.dstSet = ds; wds.dstBinding = 0; wds.descriptorCount = 1;
    wds.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; wds.pImageInfo = &dii;
    gFov.UpdateDescriptorSets(S.vk.dev, 1, &wds, 0, nullptr);
    gFov.srcCache.push_back({img, fmt, isArr, layers, view, ds});
    return ds;
}

static bool runFovWarpPass(const XrCompositionLayerProjection *gameProj,
                           XrCompositionLayerProjection &outProj,
                           XrCompositionLayerProjectionView outViews[2]) {
    if (!gameProj || gameProj->viewCount < 2 || !S.hasRealEyeFov) return false;
    float fs = S.fovScale.load();
    if (fabsf(fs - 1.f) <= 0.005f) return false;
    // Skip if game ignored our xrLocateViews FOV override on this frame
    if (fabsf(gameProj->views[0].fov.angleLeft - S.realEyeFov[0].angleLeft) < 1e-3f &&
        fabsf(gameProj->views[0].fov.angleRight - S.realEyeFov[0].angleRight) < 1e-3f) return false;

    uint32_t eyeW = 0, eyeH = 0;
    int64_t fmt = 0;
    GLuint srcGl[2] = {0, 0};
    VkImage srcVk[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    uint32_t scW[2] = {0, 0}, scH[2] = {0, 0}, arrSz[2] = {1, 1};
    {
        std::lock_guard<std::mutex> lk(gScMtx);
        for (int e = 0; e < 2; e++) {
            const XrSwapchainSubImage &sub = gameProj->views[e].subImage;
            auto it = gGameScs.find((uint64_t) sub.swapchain);
            if (it == gGameScs.end() || it->second.sampleCount > 1) return false;
            uint32_t idx = it->second.hasRel ? it->second.lastRelIdx : it->second.lastAcqIdx;
            scW[e] = it->second.w; scH[e] = it->second.h;
            arrSz[e] = it->second.arraySize;
            if (e == 0) {
                fmt = it->second.format;
                eyeW = (sub.imageRect.extent.width  > 0) ? (uint32_t) sub.imageRect.extent.width  : it->second.w;
                eyeH = (sub.imageRect.extent.height > 0) ? (uint32_t) sub.imageRect.extent.height : it->second.h;
            }
            if (S.gfx == GFX_GLES) {
                if (idx >= it->second.glImgs.size()) return false;
                srcGl[e] = it->second.glImgs[idx];
            } else if (S.gfx == GFX_VULKAN) {
                if (idx >= it->second.vkImgs.size()) return false;
                srcVk[e] = it->second.vkImgs[idx];
            } else return false;
        }
    }
    if (eyeW == 0 || eyeH == 0) return false;
    auto fnAcq  = realSym<PFN_xrAcquireSwapchainImage>("xrAcquireSwapchainImage");
    auto fnWait = realSym<PFN_xrWaitSwapchainImage>("xrWaitSwapchainImage");
    auto fnRel  = realSym<PFN_xrReleaseSwapchainImage>("xrReleaseSwapchainImage");
    if (!fnAcq || !fnWait || !fnRel) return false;

    if (!ensureFovSwapchains(eyeW, eyeH, fmt)) return false;

    // Build exact per-eye push-constant / uniform warp params (identical center-1:1 math for both eyes!)
    FovWarpPC pc[2]{};
    bool isVk = (S.gfx == GFX_VULKAN);
    for (int e = 0; e < 2; e++) {
        const XrFovf &rf = S.realEyeFov[e];
        const XrFovf &gf = gameProj->views[e].fov;
        const XrSwapchainSubImage &sub = gameProj->views[e].subImage;
        pc[e].realTan[0] = tanf(rf.angleLeft);
        pc[e].realTan[1] = tanf(rf.angleRight);
        pc[e].realTan[2] = isVk ? tanf(rf.angleUp)   : tanf(rf.angleDown);
        pc[e].realTan[3] = isVk ? tanf(rf.angleDown) : tanf(rf.angleUp);
        pc[e].gameTan[0] = tanf(gf.angleLeft);
        pc[e].gameTan[1] = tanf(gf.angleRight);
        pc[e].gameTan[2] = isVk ? tanf(gf.angleUp)   : tanf(gf.angleDown);
        pc[e].gameTan[3] = isVk ? tanf(gf.angleDown) : tanf(gf.angleUp);
        pc[e].subRect[0] = (float) sub.imageRect.offset.x / (float) scW[e];
        pc[e].subRect[1] = (float) sub.imageRect.offset.y / (float) scH[e];
        pc[e].subRect[2] = ((sub.imageRect.extent.width  > 0) ? (float) sub.imageRect.extent.width  : (float) scW[e]) / (float) scW[e];
        pc[e].subRect[3] = ((sub.imageRect.extent.height > 0) ? (float) sub.imageRect.extent.height : (float) scH[e]) / (float) scH[e];
        pc[e].warpX[0] = S.lastFovAx0; pc[e].warpX[1] = S.lastFovKx; pc[e].warpX[2] = S.lastFovPx; pc[e].warpX[3] = S.lastFovAy0;
        pc[e].warpY[0] = S.lastFovKy;  pc[e].warpY[1] = S.lastFovPy; pc[e].warpY[2] = (float) sub.imageArrayIndex; pc[e].warpY[3] = S.lastFovC;
    }

    if (S.gfx == GFX_GLES) {
        if (eglGetCurrentContext() == EGL_NO_CONTEXT || !initGlesFovWarp()) return false;
        GLint prevFbo = 0, prevVp[4] = {0}, prevProg = 0, prevVao = 0, prevAct = 0, prevT2 = 0, prevTA = 0;
        GLboolean prevBlend = glIsEnabled(GL_BLEND), prevDepth = glIsEnabled(GL_DEPTH_TEST), prevCull = glIsEnabled(GL_CULL_FACE), prevScis = glIsEnabled(GL_SCISSOR_TEST);
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
        glGetIntegerv(GL_VIEWPORT, prevVp);
        glGetIntegerv(GL_CURRENT_PROGRAM, &prevProg);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &prevAct);
        glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevT2);
        glGetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY, &prevTA);
        glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_SCISSOR_TEST);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

        bool ok = true;
        for (int e = 0; e < 2; e++) {
            uint32_t imgIdx = 0;
            XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
            if (XR_FAILED(fnAcq(gFov.sc[e], &ai, &imgIdx))) { ok = false; break; }
            XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO}; wi.timeout = 50000000LL;
            if (XR_SUCCEEDED(fnWait(gFov.sc[e], &wi)) && imgIdx < gFov.glImgs[e].size()) {
                glBindFramebuffer(GL_FRAMEBUFFER, gFov.glFbo);
                glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gFov.glImgs[e][imgIdx], 0);
                glViewport(0, 0, (GLsizei) eyeW, (GLsizei) eyeH);
                glActiveTexture(GL_TEXTURE0);
                bool isArr = (arrSz[e] > 1);
                if (isArr) {
                    glUseProgram(gFov.glProgArr);
                    glBindTexture(GL_TEXTURE_2D_ARRAY, srcGl[e]);
                    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                    glUniform1i(gFov.uATex, 0);
                    glUniform4fv(gFov.uAReal, 1, pc[e].realTan);
                    glUniform4fv(gFov.uAGame, 1, pc[e].gameTan);
                    glUniform4fv(gFov.uASub,  1, pc[e].subRect);
                    glUniform4fv(gFov.uAWX,   1, pc[e].warpX);
                    glUniform4fv(gFov.uAWY,   1, pc[e].warpY);
                } else {
                    glUseProgram(gFov.glProg2D);
                    glBindTexture(GL_TEXTURE_2D, srcGl[e]);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                    glUniform1i(gFov.u2Tex, 0);
                    glUniform4fv(gFov.u2Real, 1, pc[e].realTan);
                    glUniform4fv(gFov.u2Game, 1, pc[e].gameTan);
                    glUniform4fv(gFov.u2Sub,  1, pc[e].subRect);
                    glUniform4fv(gFov.u2WX,   1, pc[e].warpX);
                    glUniform4fv(gFov.u2WY,   1, pc[e].warpY);
                }
                glBindVertexArray(gFov.glVao);
                glDrawArrays(GL_TRIANGLES, 0, 3);
            } else {
                ok = false;
            }
            XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
            fnRel(gFov.sc[e], &ri);
            if (!ok) break;
        }

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, (GLuint) prevT2);
        glBindTexture(GL_TEXTURE_2D_ARRAY, (GLuint) prevTA);
        glActiveTexture((GLenum) prevAct);
        glBindVertexArray((GLuint) prevVao);
        glUseProgram((GLuint) prevProg);
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint) prevFbo);
        glViewport(prevVp[0], prevVp[1], prevVp[2], prevVp[3]);
        if (prevBlend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
        if (prevDepth) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
        if (prevCull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
        if (prevScis) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
        if (!ok) return false;
    } else if (S.gfx == GFX_VULKAN) {
        if (!initVkFovWarpPipeline()) return false;
        uint32_t imgIdx[2] = {0, 0};
        bool acqOk[2] = {false, false};
        for (int e = 0; e < 2; e++) {
            XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
            XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO}; wi.timeout = 50000000LL;
            if (XR_SUCCEEDED(fnAcq(gFov.sc[e], &ai, &imgIdx[e]))) {
                acqOk[e] = true;
                if (XR_FAILED(fnWait(gFov.sc[e], &wi)) || imgIdx[e] >= gFov.dstFbs[e].size()) acqOk[e] = false;
            }
        }
        bool ok = acqOk[0] && acqOk[1];
        VkDescriptorSet ds[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
        if (ok) {
            for (int e = 0; e < 2; e++) {
                ds[e] = getOrCreateVkFovSrcDs(srcVk[e], (VkFormat) gFov.fmt, arrSz[e] > 1, arrSz[e]);
                if (!ds[e]) ok = false;
            }
        }
        if (ok) {
            S.vk.ResetCommandBuffer(gFov.vkCmd, 0);
            VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
            S.vk.BeginCommandBuffer(gFov.vkCmd, &bi);

            bool sameSrc = (srcVk[0] == srcVk[1]);
            VkImageMemoryBarrier toRead[2]{};
            uint32_t nBar = sameSrc ? 1u : 2u;
            for (uint32_t b = 0; b < nBar; b++) {
                toRead[b] = {
                    VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr,
                    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED,
                    srcVk[b], {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, arrSz[b]}
                };
            }
            S.vk.CmdPipelineBarrier(gFov.vkCmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                    0, 0, nullptr, 0, nullptr, nBar, toRead);

            VkViewport vp{0.f, 0.f, (float) eyeW, (float) eyeH, 0.f, 1.f};
            VkRect2D sc{{0, 0}, {eyeW, eyeH}};
            for (int e = 0; e < 2; e++) {
                VkRenderPassBeginInfo rpbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
                rpbi.renderPass = gFov.rp;
                rpbi.framebuffer = gFov.dstFbs[e][imgIdx[e]];
                rpbi.renderArea = sc;
                gFov.CmdBeginRenderPass(gFov.vkCmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
                gFov.CmdBindPipeline(gFov.vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, arrSz[e] > 1 ? gFov.pipeArr : gFov.pipe2D);
                gFov.CmdSetViewport(gFov.vkCmd, 0, 1, &vp);
                gFov.CmdSetScissor(gFov.vkCmd, 0, 1, &sc);
                gFov.CmdBindDescriptorSets(gFov.vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gFov.pipeLayout, 0, 1, &ds[e], 0, nullptr);
                gFov.CmdPushConstants(gFov.vkCmd, gFov.pipeLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(FovWarpPC), &pc[e]);
                gFov.CmdDraw(gFov.vkCmd, 3, 1, 0, 0);
                gFov.CmdEndRenderPass(gFov.vkCmd);
            }

            VkImageMemoryBarrier toColor[2]{};
            for (uint32_t b = 0; b < nBar; b++) {
                toColor[b] = {
                    VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr,
                    VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED,
                    srcVk[b], {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, arrSz[b]}
                };
            }
            S.vk.CmdPipelineBarrier(gFov.vkCmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                    0, 0, nullptr, 0, nullptr, nBar, toColor);
            S.vk.EndCommandBuffer(gFov.vkCmd);

            S.vk.ResetFences(S.vk.dev, 1, &gFov.vkFence);
            VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 0, nullptr, nullptr, 1, &gFov.vkCmd, 0, nullptr};
            if (S.vk.QueueSubmit(S.vk.queue, 1, &si, gFov.vkFence) == VK_SUCCESS)
                S.vk.WaitForFences(S.vk.dev, 1, &gFov.vkFence, VK_TRUE, 500000000ULL);
            else ok = false;
        }
        XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        for (int e = 0; e < 2; e++) if (gFov.sc[e]) fnRel(gFov.sc[e], &ri);
        if (!ok) return false;
    } else {
        return false;
    }

    for (int e = 0; e < 2; e++) {
        outViews[e] = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
        outViews[e].pose = gameProj->views[e].pose;
        outViews[e].fov = S.realEyeFov[e];
        outViews[e].subImage.swapchain = gFov.sc[e];
        outViews[e].subImage.imageRect = {{0, 0}, {(int32_t) eyeW, (int32_t) eyeH}};
        outViews[e].subImage.imageArrayIndex = 0;
    }
    outProj = {XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    outProj.layerFlags = gameProj->layerFlags;
    outProj.space = gameProj->space;
    outProj.viewCount = 2;
    outProj.views = outViews;
    if (!gFov.loggedActive) {
        gFov.loggedActive = true;
        SLOGI("Zero-Swim Center-1:1 FOV Warp ACTIVE (%s %ux%u fmt=%lld scale=%.0f%%)",
              S.gfx == GFX_VULKAN ? "Vulkan" : "GLES", eyeW, eyeH, (long long) gFov.fmt, fs * 100.f);
    }
    return true;
}

// ---- Hooked OpenXR entrypoints ----
extern "C" {

SHIM_EXPORT jint JNI_OnLoad(JavaVM *vm, void *reserved) {
    if (vm) gVm = vm;
    auto fn = realSym<jint (*)(JavaVM *, void *)>("JNI_OnLoad");
    return fn ? fn(vm, reserved) : JNI_VERSION_1_6;
}

SHIM_EXPORT XrResult XRAPI_CALL xrCreateSwapchain(XrSession session, const XrSwapchainCreateInfo *createInfo, XrSwapchain *swapchain) {
    auto fn = realSym<PFN_xrCreateSwapchain>("xrCreateSwapchain");
    if (!fn) return XR_ERROR_FUNCTION_UNSUPPORTED;
    XrResult r = XR_ERROR_RUNTIME_FAILURE;
    if (createInfo && (createInfo->usageFlags & XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT)) {
        int64_t f = createInfo->format;
        bool isDepth = (f == 0x81A5 || f == 0x81A6 || f == 0x81A7 || f == 0x88F0 || f == 0x8CAC || f == 0x8CAD
                        || (f >= 124 && f <= 130));
        if (!isDepth) {
            XrSwapchainCreateInfo mod = *createInfo;
            mod.usageFlags |= XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_SRC_BIT;
            r = fn(session, &mod, swapchain);
            if (XR_FAILED(r)) {
                mod.usageFlags = createInfo->usageFlags | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
                r = fn(session, &mod, swapchain);
            }
        }
    }
    if (XR_FAILED(r)) r = fn(session, createInfo, swapchain);
    if (XR_SUCCEEDED(r) && swapchain && *swapchain && createInfo) {
        std::lock_guard<std::mutex> lk(gScMtx);
        GameScInfo &info = gGameScs[(uint64_t) *swapchain];
        info.w = createInfo->width;
        info.h = createInfo->height;
        info.arraySize = createInfo->arraySize > 0 ? createInfo->arraySize : 1;
        info.sampleCount = createInfo->sampleCount > 0 ? createInfo->sampleCount : 1;
        info.format = createInfo->format;
        info.glImgs.clear();
        info.vkImgs.clear();
        info.hasRel = false;
    }
    return r;
}

SHIM_EXPORT XrResult XRAPI_CALL xrDestroySwapchain(XrSwapchain swapchain) {
    {
        std::lock_guard<std::mutex> lk(gScMtx);
        auto it = gGameScs.find((uint64_t) swapchain);
        if (it != gGameScs.end() && !it->second.vkImgs.empty() && !gFov.srcCache.empty() && S.vk.dev && gFov.vkFnsLoaded) {
            if (gFov.DeviceWaitIdle) gFov.DeviceWaitIdle(S.vk.dev);
            for (auto &c : gFov.srcCache) if (c.view && gFov.DestroyImageView) gFov.DestroyImageView(S.vk.dev, c.view, nullptr);
            gFov.srcCache.clear();
            if (gFov.dpool && gFov.ResetDescriptorPool) gFov.ResetDescriptorPool(S.vk.dev, gFov.dpool, 0);
        }
        gGameScs.erase((uint64_t) swapchain);
    }
    auto fn = realSym<PFN_xrDestroySwapchain>("xrDestroySwapchain");
    return fn ? fn(swapchain) : XR_ERROR_FUNCTION_UNSUPPORTED;
}

SHIM_EXPORT XrResult XRAPI_CALL xrEnumerateSwapchainImages(XrSwapchain swapchain, uint32_t imageCapacityInput, uint32_t *imageCountOutput, XrSwapchainImageBaseHeader *images) {
    auto fn = realSym<PFN_xrEnumerateSwapchainImages>("xrEnumerateSwapchainImages");
    if (!fn) return XR_ERROR_FUNCTION_UNSUPPORTED;
    XrResult r = fn(swapchain, imageCapacityInput, imageCountOutput, images);
    if (XR_SUCCEEDED(r) && images && imageCountOutput && *imageCountOutput > 0) {
        if (S.gfx == GFX_GLES && images[0].type == XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR) {
            const auto *glArr = (const XrSwapchainImageOpenGLESKHR *) images;
            std::lock_guard<std::mutex> lk(gScMtx);
            auto it = gGameScs.find((uint64_t) swapchain);
            if (it != gGameScs.end()) {
                it->second.glImgs.resize(*imageCountOutput);
                for (uint32_t k = 0; k < *imageCountOutput; k++) it->second.glImgs[k] = glArr[k].image;
            }
        } else if (S.gfx == GFX_VULKAN && images[0].type == XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR) {
            const auto *vkArr = (const XrSwapchainImageVulkanKHR *) images;
            std::lock_guard<std::mutex> lk(gScMtx);
            auto it = gGameScs.find((uint64_t) swapchain);
            if (it != gGameScs.end()) {
                it->second.vkImgs.resize(*imageCountOutput);
                for (uint32_t k = 0; k < *imageCountOutput; k++) it->second.vkImgs[k] = vkArr[k].image;
            }
        }
    }
    return r;
}

SHIM_EXPORT XrResult XRAPI_CALL xrAcquireSwapchainImage(XrSwapchain swapchain, const XrSwapchainImageAcquireInfo *acquireInfo, uint32_t *index) {
    auto fn = realSym<PFN_xrAcquireSwapchainImage>("xrAcquireSwapchainImage");
    if (!fn) return XR_ERROR_FUNCTION_UNSUPPORTED;
    XrResult r = fn(swapchain, acquireInfo, index);
    if (XR_SUCCEEDED(r) && index) {
        std::lock_guard<std::mutex> lk(gScMtx);
        auto it = gGameScs.find((uint64_t) swapchain);
        if (it != gGameScs.end()) it->second.lastAcqIdx = *index;
    }
    return r;
}

SHIM_EXPORT XrResult XRAPI_CALL xrReleaseSwapchainImage(XrSwapchain swapchain, const XrSwapchainImageReleaseInfo *releaseInfo) {
    auto fn = realSym<PFN_xrReleaseSwapchainImage>("xrReleaseSwapchainImage");
    if (!fn) return XR_ERROR_FUNCTION_UNSUPPORTED;
    XrResult r = fn(swapchain, releaseInfo);
    if (XR_SUCCEEDED(r)) {
        std::lock_guard<std::mutex> lk(gScMtx);
        auto it = gGameScs.find((uint64_t) swapchain);
        if (it != gGameScs.end()) { it->second.lastRelIdx = it->second.lastAcqIdx; it->second.hasRel = true; }
    }
    return r;
}

SHIM_EXPORT XrResult XRAPI_PTR xrInitializeLoaderKHR(const XrLoaderInitInfoBaseHeaderKHR *loaderInitInfo) {
    inFront();
    if (loaderInitInfo && loaderInitInfo->type == XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR) {
        const auto *ai = (const XrLoaderInitInfoAndroidKHR *) loaderInitInfo;
        if (ai->applicationVM && ai->applicationContext) {
            gVm = (JavaVM *) ai->applicationVM;
            JNIEnv *env = nullptr;
            if (gVm->GetEnv((void **) &env, JNI_VERSION_1_6) == JNI_OK && env) {
                if (gAppCtx) env->DeleteGlobalRef(gAppCtx);
                gAppCtx = env->NewGlobalRef((jobject) ai->applicationContext);
            }
        }
    }
    auto fn = realSym<PFN_xrInitializeLoaderKHR>("xrInitializeLoaderKHR");
    if (!fn) {
        auto gipa = realSym<PFN_xrGetInstanceProcAddr>("xrGetInstanceProcAddr");
        if (gipa) gipa(XR_NULL_HANDLE, "xrInitializeLoaderKHR", (PFN_xrVoidFunction *) &fn);
    }
    const AsMetulas me;
    return fn ? fn(loaderInitInfo) : XR_ERROR_FUNCTION_UNSUPPORTED;
}

SHIM_EXPORT XrResult XRAPI_CALL xrCreateInstance(const XrInstanceCreateInfo *createInfo, XrInstance *instance) {
    inFront();
#ifdef METULAS_RUNTIME
    for (auto *n = createInfo ? (const XrBaseInStructure *) createInfo->next : nullptr; n; n = n->next) if (n->type == XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR) {
        const auto *ai = (const XrInstanceCreateInfoAndroidKHR *) n;            // the activity: better than the app's context for going back to Metulas
        if (!ai->applicationVM || !ai->applicationActivity) break;
        gVm = (JavaVM *) ai->applicationVM;
        JNIEnv *env = nullptr; bool attached = false;
        if (gVm->GetEnv((void **) &env, JNI_VERSION_1_6) != JNI_OK) attached = gVm->AttachCurrentThread(&env, nullptr) == JNI_OK;
        if (env) { if (gAppCtx) env->DeleteGlobalRef(gAppCtx); gAppCtx = env->NewGlobalRef((jobject) ai->applicationActivity); }
        if (attached) gVm->DetachCurrentThread();
    }
#endif
    auto fn = realSym<PFN_xrCreateInstance>("xrCreateInstance");
    if (!fn) return XR_ERROR_RUNTIME_FAILURE;

    std::unique_ptr<AsMetulas> me(new AsMetulas);
    bool wantCyl = false, wantCsb = false, wantHT = false, wantHM = false, wantRR = false, wantPerf = false, wantPt = false, wantSurf = false, wantFine = false;
    std::vector<const char *> exts;
    XrInstanceCreateInfo modCi{};
    const XrInstanceCreateInfo *useCi = createInfo;
    if (createInfo) {
        modCi = *createInfo;
        for (uint32_t i = 0; i < createInfo->enabledExtensionCount; i++) exts.push_back(createInfo->enabledExtensionNames[i]);
        auto hasIn = [&](const char *nm) { for (const char *e : exts) if (e && !strcmp(e, nm)) return true; return false; };
        auto fnEnumExt = realSym<PFN_xrEnumerateInstanceExtensionProperties>("xrEnumerateInstanceExtensionProperties");
        if (fnEnumExt) {
            uint32_t ne = 0;
            if (XR_SUCCEEDED(fnEnumExt(nullptr, 0, &ne, nullptr)) && ne > 0) {
                std::vector<XrExtensionProperties> ep(ne, {XR_TYPE_EXTENSION_PROPERTIES});
                if (XR_SUCCEEDED(fnEnumExt(nullptr, ne, &ne, ep.data()))) {
                    auto rtHas = [&](const char *nm) { for (const auto &p : ep) if (!strcmp(p.extensionName, nm)) return true; return false; };
                    auto tryAdd = [&](const char *nm, bool &flag) {
                        if (rtHas(nm)) { flag = true; if (!hasIn(nm)) exts.push_back(nm); }
                    };
                    tryAdd(XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME, wantCyl);
                    tryAdd(XR_KHR_COMPOSITION_LAYER_COLOR_SCALE_BIAS_EXTENSION_NAME, wantCsb);
                    tryAdd(XR_EXT_HAND_TRACKING_EXTENSION_NAME, wantHT);
                    if (wantHT) tryAdd(XR_FB_HAND_TRACKING_MESH_EXTENSION_NAME, wantHM);
                    tryAdd(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME, wantRR);
                    tryAdd(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME, wantPerf);
                    if (gGameWalls) tryAdd(XR_FB_PASSTHROUGH_EXTENSION_NAME, wantPt);
                    tryAdd(XR_KHR_ANDROID_SURFACE_SWAPCHAIN_EXTENSION_NAME, wantSurf);
                    tryAdd(XR_FB_COMPOSITION_LAYER_SETTINGS_EXTENSION_NAME, wantFine);
#ifdef METULAS_TEST
                    { bool any = false; for (const char *e : {"XR_FB_render_model", "XR_EXT_uuid", "XR_EXT_render_model", "XR_EXT_interaction_render_model"}) tryAdd(e, any); std::string l; for (const auto &p : ep) { l += p.extensionName + 3; l += ' '; if (l.size() > 700) { SLOGI("ext: %s", l.c_str()); l.clear(); } } SLOGI("ext: %s", l.c_str()); }
#endif
                }
            }
        }
        modCi.enabledExtensionCount = (uint32_t) exts.size();
        modCi.enabledExtensionNames = exts.data();
        useCi = &modCi;
    }

    XrResult r = fn(useCi, instance);
    if (XR_FAILED(r) && useCi != createInfo) {
        // Retry with XR_EXT_hand_tracking alone before dropping all extra extensions!
        if (wantHT && createInfo) {
            std::vector<const char *> exts2(createInfo->enabledExtensionNames,
                                            createInfo->enabledExtensionNames + createInfo->enabledExtensionCount);
            bool alreadyHt = false;
            for (const char *e : exts2) if (e && !strcmp(e, XR_EXT_HAND_TRACKING_EXTENSION_NAME)) alreadyHt = true;
            if (!alreadyHt) exts2.push_back(XR_EXT_HAND_TRACKING_EXTENSION_NAME);
            XrInstanceCreateInfo ciHt = *createInfo;
            ciHt.enabledExtensionCount = (uint32_t) exts2.size();
            ciHt.enabledExtensionNames = exts2.data();
            r = fn(&ciHt, instance);
            if (XR_SUCCEEDED(r)) { wantCyl = wantCsb = wantHM = wantPt = wantSurf = wantFine = false; wantHT = true; }
        }
        if (XR_FAILED(r)) {
            wantCyl = wantCsb = wantHM = wantPt = wantSurf = wantFine = false;
            wantHT = false;
            if (createInfo) {
                for (uint32_t i = 0; i < createInfo->enabledExtensionCount; i++) {
                    if (createInfo->enabledExtensionNames[i] && !strcmp(createInfo->enabledExtensionNames[i], XR_EXT_HAND_TRACKING_EXTENSION_NAME)) wantHT = true;
                }
            }
            r = fn(createInfo, instance);
            if (XR_FAILED(r) && me->f) { me.reset(); r = fn(createInfo, instance); }        // it wants something that only its own manifest has
        }
    }
    if (XR_SUCCEEDED(r) && instance && *instance) {
        resetFovWarpState(false);
        resetInstanceState();
        S.inst = *instance;
#ifdef METULAS_RUNTIME
        gRealInst.store(*instance);
#endif
        S.extCylinder = wantCyl; S.extColorScale = wantCsb;
        S.extHandTrack = wantHT; S.extHandMesh = wantHM;
        S.extRefreshRate = wantRR; S.extPerfSettings = wantPerf; S.extPassthrough = wantPt;
        S.extSurface = wantSurf; S.extLayerFine = wantFine;
        auto fnPath = realSym<PFN_xrStringToPath>("xrStringToPath");
        if (fnPath) {
            fnPath(S.inst, "/user/hand/left", &S.pathLeftHand);
            fnPath(S.inst, "/user/hand/right", &S.pathRightHand);
            fnPath(S.inst, "/user/detached_controller_meta/left", &S.pathDetachedLeft);
            fnPath(S.inst, "/user/detached_controller_meta/right", &S.pathDetachedRight);
            fnPath(S.inst, "/interaction_profiles/oculus/touch_controller", &S.pathTouchProf);
        }
        initShimActions(S.inst);
#ifdef METULAS_RUNTIME
        linkUp();
#endif
        SLOGI("Hooked xrCreateInstance -> %p (cyl=%d csb=%d hm=%d)", (void *) S.inst, (int) wantCyl, (int) wantCsb, (int) wantHM);
    }
    return r;
}

SHIM_EXPORT XrResult XRAPI_CALL xrDestroyInstance(XrInstance instance) {
    if (instance == S.inst) {
        {
            std::lock_guard<std::mutex> lk(S.sendMtx);
            S.ipcRunning.store(false); gLine++;
            if (S.sockFd >= 0) { shutdown(S.sockFd, SHUT_RDWR); S.sockFd = -1; }
        }
        resetFovWarpState(false);
        resetInstanceState();
    }
    auto fn = realSym<PFN_xrDestroyInstance>("xrDestroyInstance");
#ifdef METULAS_RUNTIME
    if (gRealInst.load() == instance) gRealInst.store(XR_NULL_HANDLE);
#endif
    return fn ? fn(instance) : XR_ERROR_RUNTIME_FAILURE;
}

SHIM_EXPORT XrResult XRAPI_CALL xrCreateSession(XrInstance instance, const XrSessionCreateInfo *createInfo, XrSession *session) {
    auto fn = realSym<PFN_xrCreateSession>("xrCreateSession");
    if (!fn) return XR_ERROR_RUNTIME_FAILURE;
    XrResult r;
    { const AsMetulas me; r = fn(instance, createInfo, session); }           // here the headset notes the name by which it looks for the hand permission when the session begins
    if (XR_SUCCEEDED(r) && session && *session) {
        setAway(false);
        if (instance != S.inst) { resetInstanceState(); S.inst = instance; initShimActions(S.inst); }
        S.sess = *session;
        S.gfx = GFX_NONE; S.vk = VkFns{};
        S.swapchainsReady = false; S.actionsAttached = false;
        S.firstFrameMs = 0;
        initPanelSpecs();

        for (const XrBaseInStructure *n = (const XrBaseInStructure *) createInfo->next; n; n = n->next) {
            if (n->type == XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR) S.gfx = GFX_GLES;
            else if (n->type == XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR) {
                const auto *vb = (const XrGraphicsBindingVulkanKHR *) n;
                S.gfx = GFX_VULKAN;
                S.vk.inst = vb->instance; S.vk.phys = vb->physicalDevice; S.vk.dev = vb->device;
                S.vk.qFam = vb->queueFamilyIndex; S.vk.qIdx = vb->queueIndex;
            }
        }
        auto fnRef = realSym<PFN_xrCreateReferenceSpace>("xrCreateReferenceSpace");
        if (fnRef) {
            XrReferenceSpaceCreateInfo rci{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
            rci.poseInReferenceSpace.orientation.w = 1.f;
            rci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL; fnRef(S.sess, &rci, &S.localSpace);
            rci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;  fnRef(S.sess, &rci, &S.viewSpace);
        }
        auto fnActSp = realSym<PFN_xrCreateActionSpace>("xrCreateActionSpace");
        if (fnActSp) {
            for (int h = 0; h < 2; h++) {
                XrActionSpaceCreateInfo aci{XR_TYPE_ACTION_SPACE_CREATE_INFO};
                aci.poseInActionSpace.orientation.w = 1.f;
                if (S.aAim[h])  { aci.action = S.aAim[h];  fnActSp(S.sess, &aci, &S.sAim[h]); }
                if (S.aGrip[h]) { aci.action = S.aGrip[h]; fnActSp(S.sess, &aci, &S.sGrip[h]); }
            }
        }
        // Start Quest bare-hand tracking immediately so putting controllers on the floor works from frame 1!
        initHandTrackersEarly();
        if (!S.ipcRunning.exchange(true)) {
            pthread_create(&S.ipcThread, nullptr, ipcLoop, (void *) (uintptr_t) ++gLine);
            pthread_detach(S.ipcThread);
        }
        SLOGI("Hooked xrCreateSession -> %p (gfx=%d)", (void *) S.sess, (int) S.gfx);
    }
    return r;
}

SHIM_EXPORT XrResult XRAPI_CALL xrDestroySession(XrSession session) {
    if (session == S.sess) {
        resetFovWarpState(true);
        S.sess = XR_NULL_HANDLE; S.swapchainsReady = false; S.actionsAttached = false;
        S.menuOpen.store(false); S.menuAnim = 0.f;
    }
    auto fn = realSym<PFN_xrDestroySession>("xrDestroySession");
    return fn ? fn(session) : XR_ERROR_RUNTIME_FAILURE;
}

SHIM_EXPORT XrResult XRAPI_CALL xrPollEvent(XrInstance instance, XrEventDataBuffer *eventData) {
    auto fn = realSym<PFN_xrPollEvent>("xrPollEvent");
    if (!fn) return XR_ERROR_RUNTIME_FAILURE;
    XrResult r = fn(instance, eventData);
    if (r == XR_EVENT_UNAVAILABLE && eventData && S.sess != XR_NULL_HANDLE && S.profChangedPending.exchange(false)) {
        auto *ev = reinterpret_cast<XrEventDataInteractionProfileChanged *>(eventData);
        ev->type = XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED;
        ev->next = nullptr;
        ev->session = S.sess;
        SLOGI("Emitted synthetic XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED for bare-hand controller emulation");
        return XR_SUCCESS;
    }
    if (r == XR_SUCCESS && eventData && eventData->type == XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED) {
        if (S.lastDisplayTime > 0) pollBareHands(S.lastDisplayTime, 1.f / 72.f);
    }
    if (r == XR_SUCCESS && eventData && eventData->type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
        const auto *ev = (const XrEventDataSessionStateChanged *) eventData;
        if (ev->session == S.sess) {
            XrSessionState prev = S.sessionState, cur = ev->state;
            S.sessionState = cur;
            if (cur == XR_SESSION_STATE_STOPPING) setAway(true);
            else if (cur == XR_SESSION_STATE_READY || cur == XR_SESSION_STATE_SYNCHRONIZED || cur == XR_SESSION_STATE_VISIBLE || cur == XR_SESSION_STATE_FOCUSED) setAway(false);
            int64_t now = monotonicMs();
            if (cur == XR_SESSION_STATE_FOCUSED) {
                S.focusedSinceMs = now;
            } else if (prev == XR_SESSION_STATE_FOCUSED && cur == XR_SESSION_STATE_VISIBLE) {
                bool wasFocused = (S.focusedSinceMs > 0) && (now - S.focusedSinceMs >= 350) && !S.leaving.load();
                // the game itself has just opened something in front of it, such as Android's question for the microphone (GameHost.java): nobody pressed Meta
                if (const char *own = getenv("METULAS_GAME_OPENS")) if (now - atoll(own) < 3000) wasFocused = false;
                if (wasFocused && !gPhone && !S.ipcConnected.load()) jniStartPackage("com.stormwiwormpi.metulas", false);        // the game runs on without Metulas; the button brings it back
                // Strictly require Metulas host verification before allowing the menu to open!
                if (wasFocused && !gPhone && S.ipcConnected.load() && S.authVerified.load()) {
                    if (V1_GOES_HOME && (S.menuVer == 3 || S.menuVer == 4)) {
                        if (now - S.lastMetaToggleMs >= 900) {
                            S.lastMetaToggleMs = now;
                            S.menuOpen.store(false);
                            S.v1ReturnSent.store(false);
                            S.v1PauseShotPending.store(true);
                            pthread_t wt = 0;
                            auto fnWatch = [](void *) -> void * {
                                usleep(140000);
                                if (!S.v1ReturnSent.exchange(true)) {
                                    S.v1PauseShotPending.store(false);
                                    {
                                        std::lock_guard<std::mutex> lk(gCap.v1CacheMtx);
                                        if (gCap.v1CachePkt.size() > 5) ipcSend(20, gCap.v1CachePkt.data(), (uint32_t) gCap.v1CachePkt.size());
                                    }
                                    uint8_t op = 2; ipcSend(2, &op, 1);
                                    triggerV1ReturnToHomeAsync();
                                }
                                return nullptr;
                            };
                            if (pthread_create(&wt, nullptr, fnWatch, nullptr) == 0) pthread_detach(wt);
                            SLOGI("v1 Oculus button -> Silent game screenshot + straight to Metulas Home!");
                        }
                    } else {
                        bool currentlyOpen = S.menuOpen.load();
                        if (!currentlyOpen && (now - S.lastMetaToggleMs >= 1000)) {
                            S.lastMetaToggleMs = now; S.lastLocalMs = now;
                            S.uiValid = false; S.smoothDotInit = false; S.dotAlpha = 0.f; S.dragPanel = -1;
                            S.menuOpen.store(true);
                            sayMenuOpen(S.lastDisplayTime);
                            triggerDismissQuestBarAsync();
                            SLOGI("Meta button -> Opening Metulas 3D Menu in-game!");
                        } else if (currentlyOpen && (now - S.lastMetaToggleMs >= 2000)) {
                            S.lastMetaToggleMs = now; S.lastLocalMs = now;
                            S.dragPanel = -1;
                            S.menuOpen.store(false);
                            uint8_t op = 0; ipcSend(2, &op, 1);
                            triggerDismissQuestBarAsync();
                            SLOGI("Meta button -> Closing Metulas 3D Menu");
                        }
                    }
                }
            }
        }
    }
    return r;
}

static void recordGameActionBindings(XrInstance inst, const XrInteractionProfileSuggestedBinding *sb) {
    auto fnP2S = realSym<PFN_xrPathToString>("xrPathToString");
    if (!fnP2S || !sb || !sb->suggestedBindings) return;
    char profStr[192] = {0}; uint32_t pl = 0;
    bool isTouchProf = false, isSimpleProf = false;
    if (XR_SUCCEEDED(fnP2S(inst, sb->interactionProfile, sizeof(profStr), &pl, profStr))) {
        isTouchProf = strstr(profStr, "oculus/touch_controller") || strstr(profStr, "meta/touch_") || strstr(profStr, "facebook/touch_");
        isSimpleProf = strstr(profStr, "khr/simple_controller") != nullptr;
        if (isTouchProf && (S.suggestedCtrlProf == XR_NULL_PATH || strstr(profStr, "oculus/touch_controller"))) {
            S.suggestedCtrlProf = sb->interactionProfile;
        } else if (isSimpleProf && S.suggestedCtrlProf == XR_NULL_PATH) {
            S.suggestedCtrlProf = sb->interactionProfile;
        }
    }
    std::lock_guard<std::mutex> lk(S.gameBindMtx);
    uint32_t recCount = 0;
    for (uint32_t i = 0; i < sb->countSuggestedBindings; i++) {
        const auto &b = sb->suggestedBindings[i];
        if (!b.action || isShimAction(b.action)) continue;
        char bp[256] = {0}; uint32_t bl = 0;
        if (XR_FAILED(fnP2S(inst, b.binding, sizeof(bp), &bl, bp))) continue;
        int hand = -1;
        // Skip detached_controller_meta paths so bare-hand emulation ONLY drives active held Touch controllers!
        if (strstr(bp, "/detached_controller_meta/")) continue;
        if (strstr(bp, "/user/hand/left")) hand = 0;
        else if (strstr(bp, "/user/hand/right")) hand = 1;
        else continue;
        GameActRole role = GAR_NONE;
        if (strstr(bp, "/input/aim/pose") || strstr(bp, "/input/pointer/pose")) role = GAR_AIM;
        else if (strstr(bp, "/input/grip/pose") || strstr(bp, "/input/palm_ext/pose") || strstr(bp, "/pose")) role = GAR_GRIP;
        else if (strstr(bp, "/input/trigger/value") || strstr(bp, "/input/trigger/curl_") || strstr(bp, "/input/pinch_ext/value")) role = GAR_TRIG_F;
        else if (strstr(bp, "/input/trigger/click") || strstr(bp, "/input/select/click") || strstr(bp, "/input/pinch_ext/ready")) role = GAR_TRIG_B;
        else if (strstr(bp, "/input/squeeze/value") || strstr(bp, "/input/grasp_ext/value")) role = GAR_SQZ_F;
        else if (strstr(bp, "/input/squeeze/click") || strstr(bp, "/input/squeeze/force")) role = GAR_SQZ_B;
        else if (strstr(bp, "/input/a/click") || strstr(bp, "/input/x/click")) role = GAR_BTN1;
        else if (strstr(bp, "/input/b/click") || strstr(bp, "/input/y/click")) role = GAR_BTN2;
        else if (strstr(bp, "/input/thumbstick/x")) role = GAR_STICK_X;
        else if (strstr(bp, "/input/thumbstick/y")) role = GAR_STICK_Y;
        else if (strstr(bp, "/input/thumbstick/click")) role = GAR_STICK_CLK;
        else if (strstr(bp, "/input/thumbstick") && !strstr(bp, "/touch")) role = GAR_STICK_V2;
        else if (strstr(bp, "/input/menu/click")) role = GAR_MENU;
        else if (strstr(bp, "/input/trigger/touch") || strstr(bp, "/input/trigger/proximity_")) role = GAR_TRIG_TOUCH;
        else if (strstr(bp, "/touch") || strstr(bp, "/proximity_")) role = GAR_THUMB_TOUCH;
        if (role == GAR_NONE) continue;
        recCount++;
        auto it = S.gameActs.find(b.action);
        if (it == S.gameActs.end()) {
            GameActBind gb{role, hand};
            gb.boundPath[hand] = b.binding;
            S.gameActs[b.action] = gb;
        } else {
            if (it->second.hand != hand) it->second.hand = 2;
            if (isTouchProf || it->second.boundPath[hand] == XR_NULL_PATH) it->second.boundPath[hand] = b.binding;
        }
    }
    if (recCount > 0) SLOGI("Recorded %u game action bindings for %s (total acts=%zu)", recCount, profStr, S.gameActs.size());
}

static int resolveBindHand(const GameActBind &gb, XrPath subactionPath) {
    if (subactionPath != XR_NULL_PATH) {
        if (subactionPath == S.pathDetachedLeft || subactionPath == S.pathDetachedRight) return -1;
        if (subactionPath == S.pathLeftHand) return 0;
        if (subactionPath == S.pathRightHand) return 1;
    }
    if (gb.hand == 0 || gb.hand == 1) return gb.hand;
    if (S.bare[1].active) return 1;
    if (S.bare[0].active) return 0;
    return -1;
}

SHIM_EXPORT XrResult XRAPI_CALL xrSuggestInteractionProfileBindings(XrInstance instance, const XrInteractionProfileSuggestedBinding *suggestedBindings) {
    auto fn = realSym<PFN_xrSuggestInteractionProfileBindings>("xrSuggestInteractionProfileBindings");
    if (!fn) return XR_ERROR_RUNTIME_FAILURE;
    auto fnP2S = realSym<PFN_xrPathToString>("xrPathToString");
    if (instance == S.inst && suggestedBindings && fnP2S && S.toggleSet) {
        recordGameActionBindings(instance, suggestedBindings);
        char pbuf[192] = {0}; uint32_t outLen = 0;
        if (XR_SUCCEEDED(fnP2S(instance, suggestedBindings->interactionProfile, sizeof(pbuf), &outLen, pbuf))) {
            if (strstr(pbuf, "oculus/touch_controller") || strstr(pbuf, "meta/touch_")
                    || strstr(pbuf, "facebook/touch_") || strstr(pbuf, "khr/simple_controller")) {
                std::vector<XrActionSuggestedBinding> merged(
                    suggestedBindings->suggestedBindings,
                    suggestedBindings->suggestedBindings + suggestedBindings->countSuggestedBindings);
                if (strstr(pbuf, "khr/simple_controller")) {
                    auto fnPath = realSym<PFN_xrStringToPath>("xrStringToPath");
                    if (fnPath) {
                        auto addS = [&](XrAction a, const char *ps) {
                            XrPath p = XR_NULL_PATH;
                            if (a && XR_SUCCEEDED(fnPath(instance, ps, &p))) merged.push_back({a, p});
                        };
                        addS(S.aMenu, "/user/hand/left/input/menu/click");
                        addS(S.aAim[0], "/user/hand/left/input/aim/pose");
                        addS(S.aAim[1], "/user/hand/right/input/aim/pose");
                        addS(S.aGrip[0], "/user/hand/left/input/grip/pose");
                        addS(S.aGrip[1], "/user/hand/right/input/grip/pose");
                        addS(S.aTrig[0], "/user/hand/left/input/select/click");
                        addS(S.aTrig[1], "/user/hand/right/input/select/click");
                    }
                } else {
                    appendShimBindings(instance, merged);
                }
                XrInteractionProfileSuggestedBinding mod = *suggestedBindings;
                mod.countSuggestedBindings = (uint32_t) merged.size();
                mod.suggestedBindings = merged.data();
                XrResult r = fn(instance, &mod);
                if (XR_SUCCEEDED(r)) { S.touchSuggested = true; return r; }
                SLOGW("Merged bindings for %s failed (%d); using original", pbuf, (int) r);
            }
        }
    }
    return fn(instance, suggestedBindings);
}

SHIM_EXPORT XrResult XRAPI_CALL xrAttachSessionActionSets(XrSession session, const XrSessionActionSetsAttachInfo *attachInfo) {
    auto fn = realSym<PFN_xrAttachSessionActionSets>("xrAttachSessionActionSets");
    if (!fn) return XR_ERROR_RUNTIME_FAILURE;
    if (session == S.sess && S.toggleSet && S.uiSet && attachInfo) {
        if (!S.touchSuggested && S.inst) {
            auto fnPath = realSym<PFN_xrStringToPath>("xrStringToPath");
            auto fnSug = realSym<PFN_xrSuggestInteractionProfileBindings>("xrSuggestInteractionProfileBindings");
            XrPath prof = XR_NULL_PATH;
            if (fnPath && fnSug && XR_SUCCEEDED(fnPath(S.inst, "/interaction_profiles/oculus/touch_controller", &prof))) {
                std::vector<XrActionSuggestedBinding> b;
                appendShimBindings(S.inst, b);
                XrInteractionProfileSuggestedBinding sb{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
                sb.interactionProfile = prof;
                sb.countSuggestedBindings = (uint32_t) b.size();
                sb.suggestedBindings = b.data();
                if (XR_SUCCEEDED(fnSug(S.inst, &sb))) S.touchSuggested = true;
            }
        }
        std::vector<XrActionSet> sets(attachInfo->actionSets, attachInfo->actionSets + attachInfo->countActionSets);
        sets.push_back(S.toggleSet);
        sets.push_back(S.uiSet);
        XrSessionActionSetsAttachInfo mod = *attachInfo;
        mod.countActionSets = (uint32_t) sets.size();
        mod.actionSets = sets.data();
        XrResult r = fn(session, &mod);
        if (XR_SUCCEEDED(r)) {
            S.actionsAttached = true;
            SLOGI("Attached metulas_toggle_set + metulas_ui_set (priority=10000)!");
            return r;
        }
        SLOGE("xrAttachSessionActionSets with shim failed (%d); falling back", (int) r);
    }
    return fn(session, attachInfo);
}

SHIM_EXPORT XrResult XRAPI_CALL xrSyncActions(XrSession session, const XrActionsSyncInfo *syncInfo) {
    auto fn = realSym<PFN_xrSyncActions>("xrSyncActions");
    if (!fn) return XR_ERROR_RUNTIME_FAILURE;
    if (session == S.sess && S.actionsAttached && S.toggleSet && syncInfo) {
        std::vector<XrActiveActionSet> active(syncInfo->activeActionSets, syncInfo->activeActionSets + syncInfo->countActiveActionSets);
        active.push_back({S.toggleSet, XR_NULL_PATH});
        if ((S.menuOpen.load() || S.menuAnim > 0.01f) && S.uiSet) active.push_back({S.uiSet, XR_NULL_PATH});
        XrActionsSyncInfo mod = *syncInfo;
        mod.countActiveActionSets = (uint32_t) active.size();
        mod.activeActionSets = active.data();
        XrResult r = fn(session, &mod);
        if (XR_SUCCEEDED(r) && S.lastDisplayTime != 0) {
            int64_t now = monotonicMs();
            float dt = (S.lastFrameMs > 0) ? std::max(0.004f, std::min(0.05f, (now - S.lastFrameMs) * 0.001f)) : (1.f / 72.f);
            S.lastFrameMs = now;
            S.lastPolledTime = S.lastDisplayTime;
            S.lastSyncMs = now;
            tickShimFrame(S.lastDisplayTime, dt);
        }
        return r;
    }
    return fn(session, syncInfo);
}

SHIM_EXPORT XrResult XRAPI_CALL xrCreateAction(XrActionSet actionSet, const XrActionCreateInfo *createInfo, XrAction *action) {
    auto fn = realSym<PFN_xrCreateAction>("xrCreateAction");
    if (!fn) return XR_ERROR_FUNCTION_UNSUPPORTED;
    XrResult r = fn(actionSet, createInfo, action);
    if (XR_SUCCEEDED(r) && createInfo && action && *action && actionSet != S.toggleSet && actionSet != S.uiSet) {
        // Fallback name/type inference so even games with non-standard interaction profiles work with bare hands!
        int hand = -1;
        if (createInfo->countSubactionPaths == 1 && createInfo->subactionPaths) {
            if (createInfo->subactionPaths[0] == S.pathLeftHand) hand = 0;
            else if (createInfo->subactionPaths[0] == S.pathRightHand) hand = 1;
        } else if (createInfo->countSubactionPaths >= 2) {
            hand = 2;
        }
        char low[128] = {0};
        for (size_t i = 0; i < 127 && createInfo->actionName[i]; i++)
            low[i] = (char) tolower((unsigned char) createInfo->actionName[i]);
        if (hand < 0) {
            if (strstr(low, "left")) hand = 0;
            else if (strstr(low, "right")) hand = 1;
        }
        GameActRole role = GAR_NONE;
        if (createInfo->actionType == XR_ACTION_TYPE_POSE_INPUT) {
            role = (strstr(low, "aim") || strstr(low, "pointer")) ? GAR_AIM : GAR_GRIP;
        } else if (createInfo->actionType == XR_ACTION_TYPE_VECTOR2F_INPUT) {
            if (strstr(low, "stick") || strstr(low, "thumb") || strstr(low, "joy") || strstr(low, "move") || strstr(low, "turn")) role = GAR_STICK_V2;
        } else if (createInfo->actionType == XR_ACTION_TYPE_FLOAT_INPUT) {
            if (strstr(low, "trig") || strstr(low, "select") || strstr(low, "index")) role = GAR_TRIG_F;
            else if (strstr(low, "grip") || strstr(low, "squeeze") || strstr(low, "grab")) role = GAR_SQZ_F;
        } else if (createInfo->actionType == XR_ACTION_TYPE_BOOLEAN_INPUT) {
            if (strstr(low, "trig") || strstr(low, "select")) role = GAR_TRIG_B;
            else if (strstr(low, "grip") || strstr(low, "squeeze") || strstr(low, "grab")) role = GAR_SQZ_B;
            else if (strstr(low, "primary") || strstr(low, "btn_a") || strstr(low, "btn_x")) role = GAR_BTN1;
            else if (strstr(low, "secondary") || strstr(low, "btn_b") || strstr(low, "btn_y")) role = GAR_BTN2;
        }
        if (role != GAR_NONE && hand >= 0) {
            std::lock_guard<std::mutex> lk(S.gameBindMtx);
            if (S.gameActs.find(*action) == S.gameActs.end()) S.gameActs[*action] = {role, hand};
        }
    }
    return r;
}

SHIM_EXPORT XrResult XRAPI_CALL xrCreateActionSpace(XrSession session, const XrActionSpaceCreateInfo *createInfo, XrSpace *space) {
    auto fn = realSym<PFN_xrCreateActionSpace>("xrCreateActionSpace");
    if (!fn) return XR_ERROR_FUNCTION_UNSUPPORTED;
    XrResult r = fn(session, createInfo, space);
    if (XR_SUCCEEDED(r) && session == S.sess && createInfo && space && *space && !isShimAction(createInfo->action)) {
        int subH = -1;
        bool isDet = (createInfo->subactionPath == S.pathDetachedLeft || createInfo->subactionPath == S.pathDetachedRight);
        if (createInfo->subactionPath == S.pathLeftHand) subH = 0;
        else if (createInfo->subactionPath == S.pathRightHand) subH = 1;
        else if (!isDet && createInfo->subactionPath != XR_NULL_PATH && S.inst) {
            auto fnP2S = realSym<PFN_xrPathToString>("xrPathToString");
            char spBuf[128] = {0}; uint32_t sl = 0;
            if (fnP2S && XR_SUCCEEDED(fnP2S(S.inst, createInfo->subactionPath, sizeof(spBuf), &sl, spBuf))) {
                if (strstr(spBuf, "detached")) isDet = true;
                else if (strstr(spBuf, "left")) subH = 0;
                else if (strstr(spBuf, "right")) subH = 1;
            }
        }
        std::lock_guard<std::mutex> lk(S.gameBindMtx);
        S.gameSpaces[*space] = {createInfo->action, subH, isDet, createInfo->poseInActionSpace};
    }
    return r;
}

// Reference spaces the game made (LOCAL / STAGE stay put; VIEW moves with the head)
static std::mutex gSpaceMtx;
static std::unordered_map<uint64_t, XrReferenceSpaceType> gRefSpaces;
static bool isStaticSpace(XrSpace sp) {
    std::lock_guard<std::mutex> lk(gSpaceMtx);
    auto it = gRefSpaces.find((uint64_t) sp);
    return it != gRefSpaces.end() && it->second != XR_REFERENCE_SPACE_TYPE_VIEW;
}

SHIM_EXPORT XrResult XRAPI_CALL xrDestroySpace(XrSpace space) {
    { std::lock_guard<std::mutex> lk(S.gameBindMtx); S.gameSpaces.erase(space); }
    { std::lock_guard<std::mutex> lk(gSpaceMtx); gRefSpaces.erase((uint64_t) space); }
    auto fn = realSym<PFN_xrDestroySpace>("xrDestroySpace");
    return fn ? fn(space) : XR_ERROR_FUNCTION_UNSUPPORTED;
}

SHIM_EXPORT XrResult XRAPI_CALL xrGetActionStatePose(XrSession session, const XrActionStateGetInfo *getInfo, XrActionStatePose *state) {
    auto fn = realSym<PFN_xrGetActionStatePose>("xrGetActionStatePose");
    if (!fn) return XR_ERROR_FUNCTION_UNSUPPORTED;
    XrResult r = fn(session, getInfo, state);
    if (XR_SUCCEEDED(r) && getInfo && state && !isShimAction(getInfo->action)) {
        if (getInfo->subactionPath == S.pathDetachedLeft || getInfo->subactionPath == S.pathDetachedRight) {
            int dh = (getInfo->subactionPath == S.pathDetachedLeft) ? 0 : 1;
            if (snapshotBareHand(dh).active) state->isActive = XR_FALSE;
            return r;
        }
        GameActBind gb{};
        {
            std::lock_guard<std::mutex> lk(S.gameBindMtx);
            auto it = S.gameActs.find(getInfo->action);
            if (it != S.gameActs.end()) gb = it->second;
        }
        if (gb.role == GAR_GRIP || gb.role == GAR_AIM) {
            int h = resolveBindHand(gb, getInfo->subactionPath);
            if (h >= 0 && h < 2 && snapshotBareHand(h).active) state->isActive = XR_TRUE;
        }
    }
    return r;
}

SHIM_EXPORT XrResult XRAPI_CALL xrGetCurrentInteractionProfile(XrSession session, XrPath topLevelUserPath, XrInteractionProfileState *interactionProfile) {
    auto fn = realSym<PFN_xrGetCurrentInteractionProfile>("xrGetCurrentInteractionProfile");
    if (!fn) return XR_ERROR_FUNCTION_UNSUPPORTED;
    XrResult r = fn(session, topLevelUserPath, interactionProfile);
    bool isDetached = (topLevelUserPath == S.pathDetachedLeft || topLevelUserPath == S.pathDetachedRight);
    int h = (topLevelUserPath == S.pathLeftHand || topLevelUserPath == S.pathDetachedLeft) ? 0
          : (topLevelUserPath == S.pathRightHand || topLevelUserPath == S.pathDetachedRight) ? 1 : -1;
    auto fnP2S = realSym<PFN_xrPathToString>("xrPathToString");
    if (!S.loggedProfAny && S.inst && fnP2S) {
        S.loggedProfAny = true;
        char ubuf[128] = {0}, pbuf[192] = {0}; uint32_t ul = 0, pl = 0;
        fnP2S(S.inst, topLevelUserPath, sizeof(ubuf), &ul, ubuf);
        if (interactionProfile && interactionProfile->interactionProfile != XR_NULL_PATH)
            fnP2S(S.inst, interactionProfile->interactionProfile, sizeof(pbuf), &pl, pbuf);
        SLOGI("xrGetCurrentInteractionProfile called: user='%s' h=%d real='%s' r=%d", ubuf, h, pbuf, (int) r);
    }
    if (XR_SUCCEEDED(r) && interactionProfile && interactionProfile->interactionProfile != XR_NULL_PATH && h >= 0 && !isDetached && S.inst && fnP2S) {
        char pbuf[192] = {0}; uint32_t pl = 0;
        if (XR_SUCCEEDED(fnP2S(S.inst, interactionProfile->interactionProfile, sizeof(pbuf), &pl, pbuf))) {
            if (strstr(pbuf, "touch_controller") || strstr(pbuf, "simple_controller")) {
                S.lastCtrlProf[h] = interactionProfile->interactionProfile;
            }
        }
    }
    BareHandState bh0 = snapshotBareHand(0), bh1 = snapshotBareHand(1);
    bool bareForPath = (h == 0 && bh0.active) || (h == 1 && bh1.active) || (h < 0 && (bh0.active || bh1.active));
    if (interactionProfile && bareForPath) {
        if (isDetached) {
            // Controllers must look HELD IN HANDS, NOT detached on the floor!
            interactionProfile->interactionProfile = XR_NULL_PATH;
            r = XR_SUCCESS;
        } else {
            XrPath touchProf = (h >= 0 && S.lastCtrlProf[h] != XR_NULL_PATH) ? S.lastCtrlProf[h]
                             : (S.suggestedCtrlProf != XR_NULL_PATH ? S.suggestedCtrlProf : S.pathTouchProf);
            if (touchProf != XR_NULL_PATH) {
                interactionProfile->interactionProfile = touchProf;
                r = XR_SUCCESS;
                if (h >= 0 && !S.loggedProfOverride[h]) {
                    S.loggedProfOverride[h] = true;
                    SLOGI("Overrode xrGetCurrentInteractionProfile(hand=%d) -> Touch controller for bare hands!", h);
                }
            }
        }
    }
    return r;
}

SHIM_EXPORT XrResult XRAPI_CALL xrEnumerateBoundSourcesForAction(XrSession session, const XrBoundSourcesForActionEnumerateInfo *enumerateInfo,
                                                                 uint32_t sourceCapacityInput, uint32_t *sourceCountOutput, XrPath *sources) {
    auto fn = realSym<PFN_xrEnumerateBoundSourcesForAction>("xrEnumerateBoundSourcesForAction");
    if (!fn) return XR_ERROR_FUNCTION_UNSUPPORTED;
    XrResult r = fn(session, enumerateInfo, sourceCapacityInput, sourceCountOutput, sources);
    BareHandState bh[2] = {snapshotBareHand(0), snapshotBareHand(1)};
    if (XR_SUCCEEDED(r) && sourceCountOutput && *sourceCountOutput == 0 && enumerateInfo
            && (bh[0].active || bh[1].active) && !isShimAction(enumerateInfo->action)) {
        GameActBind gb{};
        {
            std::lock_guard<std::mutex> lk(S.gameBindMtx);
            auto it = S.gameActs.find(enumerateInfo->action);
            if (it != S.gameActs.end()) gb = it->second;
        }
        XrPath synth[2]; uint32_t n = 0;
        for (int h = 0; h < 2; h++) {
            if (bh[h].active && gb.boundPath[h] != XR_NULL_PATH) synth[n++] = gb.boundPath[h];
        }
        if (n > 0) {
            *sourceCountOutput = n;
            if (sourceCapacityInput > 0 && sources) {
                if (sourceCapacityInput < n) return XR_ERROR_SIZE_INSUFFICIENT;
                for (uint32_t i = 0; i < n; i++) sources[i] = synth[i];
            }
        }
    }
    return r;
}

SHIM_EXPORT XrResult XRAPI_CALL xrGetActionStateBoolean(XrSession session, const XrActionStateGetInfo *getInfo, XrActionStateBoolean *state) {
    auto fn = realSym<PFN_xrGetActionStateBoolean>("xrGetActionStateBoolean");
    if (!fn) return XR_ERROR_RUNTIME_FAILURE;
    XrResult r = fn(session, getInfo, state);
    if (XR_SUCCEEDED(r) && getInfo && state && !isShimAction(getInfo->action)) {
        if (S.menuOpen.load()) {
            state->currentState = XR_FALSE; state->changedSinceLastSync = XR_FALSE;
        } else {
            BareHandState bh0 = snapshotBareHand(0), bh1 = snapshotBareHand(1);
            if (bh0.active || bh1.active) {
                GameActBind gb{};
                {
                    std::lock_guard<std::mutex> lk(S.gameBindMtx);
                    auto it = S.gameActs.find(getInfo->action);
                    if (it != S.gameActs.end()) gb = it->second;
                }
                int h = resolveBindHand(gb, getInfo->subactionPath);
                const BareHandState &bh = (h == 0) ? bh0 : bh1;
                if (h >= 0 && h < 2 && bh.active) {
                    bool val = false;
                    if (gb.role == GAR_TRIG_B || gb.role == GAR_TRIG_F) val = bh.trigger > 0.55f;
                    else if (gb.role == GAR_SQZ_B || gb.role == GAR_SQZ_F) val = bh.squeeze > 0.55f;
                    else if (gb.role == GAR_BTN1) val = bh.btn1;
                    else if (gb.role == GAR_BTN2) val = bh.btn2;
                    else if (gb.role == GAR_STICK_CLK) val = bh.pinkyPinch;
                    else if (gb.role == GAR_TRIG_TOUCH) val = (bh.trigger > 0.15f);
                    else if (gb.role == GAR_THUMB_TOUCH) val = bh.thumbTouch || (bh.squeeze > 0.50f);
                    else return r;
                    uint64_t key = ((uint64_t)(uintptr_t) getInfo->action << 2) | (uint64_t) h;
                    bool chg = false;
                    {
                        std::lock_guard<std::mutex> lk(S.gameBindMtx);
                        uint8_t prev = S.prevActBool[key];
                        uint8_t curV = val ? 2 : 1;
                        chg = (prev != 0 && prev != curV);
                        S.prevActBool[key] = curV;
                    }
                    state->isActive = XR_TRUE;
                    state->currentState = val ? XR_TRUE : XR_FALSE;
                    state->changedSinceLastSync = chg ? XR_TRUE : XR_FALSE;
                    if (chg && S.lastDisplayTime > 0) state->lastChangeTime = S.lastDisplayTime;
                }
            }
        }
    }
    return r;
}

SHIM_EXPORT XrResult XRAPI_CALL xrGetActionStateFloat(XrSession session, const XrActionStateGetInfo *getInfo, XrActionStateFloat *state) {
    auto fn = realSym<PFN_xrGetActionStateFloat>("xrGetActionStateFloat");
    if (!fn) return XR_ERROR_RUNTIME_FAILURE;
    XrResult r = fn(session, getInfo, state);
    if (XR_SUCCEEDED(r) && getInfo && state && !isShimAction(getInfo->action)) {
        if (S.menuOpen.load()) {
            state->currentState = 0.0f; state->changedSinceLastSync = XR_FALSE;
        } else {
            BareHandState bh0 = snapshotBareHand(0), bh1 = snapshotBareHand(1);
            if (bh0.active || bh1.active) {
                GameActBind gb{};
                {
                    std::lock_guard<std::mutex> lk(S.gameBindMtx);
                    auto it = S.gameActs.find(getInfo->action);
                    if (it != S.gameActs.end()) gb = it->second;
                }
                int h = resolveBindHand(gb, getInfo->subactionPath);
                const BareHandState &bh = (h == 0) ? bh0 : bh1;
                if (h >= 0 && h < 2 && bh.active) {
                    float val = 0.f;
                    if (gb.role == GAR_TRIG_F || gb.role == GAR_TRIG_B) val = bh.trigger;
                    else if (gb.role == GAR_SQZ_F || gb.role == GAR_SQZ_B) val = bh.squeeze;
                    else if (gb.role == GAR_STICK_X) val = bh.stickX;
                    else if (gb.role == GAR_STICK_Y) val = bh.stickY;
                    else return r;
                    uint64_t key = ((uint64_t)(uintptr_t) getInfo->action << 2) | (uint64_t) h;
                    bool chg = false;
                    {
                        std::lock_guard<std::mutex> lk(S.gameBindMtx);
                        auto it = S.prevActFloat.find(key);
                        chg = (it == S.prevActFloat.end() || fabsf(it->second - val) > 0.005f);
                        S.prevActFloat[key] = val;
                    }
                    state->isActive = XR_TRUE;
                    state->currentState = val;
                    state->changedSinceLastSync = chg ? XR_TRUE : XR_FALSE;
                    if (chg && S.lastDisplayTime > 0) state->lastChangeTime = S.lastDisplayTime;
                    if (!S.loggedBareAct && val > 0.2f) {
                        S.loggedBareAct = true;
                        SLOGI("Bare-hand action float active! hand=%d role=%d val=%.2f", h, (int) gb.role, val);
                    }
                }
            }
        }
    }
    return r;
}

SHIM_EXPORT XrResult XRAPI_CALL xrGetActionStateVector2f(XrSession session, const XrActionStateGetInfo *getInfo, XrActionStateVector2f *state) {
    auto fn = realSym<PFN_xrGetActionStateVector2f>("xrGetActionStateVector2f");
    if (!fn) return XR_ERROR_RUNTIME_FAILURE;
    XrResult r = fn(session, getInfo, state);
    if (XR_SUCCEEDED(r) && getInfo && state && !isShimAction(getInfo->action)) {
        if (S.menuOpen.load()) {
            state->currentState = {0.f, 0.f}; state->changedSinceLastSync = XR_FALSE;
        } else {
            BareHandState bh0 = snapshotBareHand(0), bh1 = snapshotBareHand(1);
            if (bh0.active || bh1.active) {
                GameActBind gb{};
                {
                    std::lock_guard<std::mutex> lk(S.gameBindMtx);
                    auto it = S.gameActs.find(getInfo->action);
                    if (it != S.gameActs.end()) gb = it->second;
                }
                int h = resolveBindHand(gb, getInfo->subactionPath);
                const BareHandState &bh = (h == 0) ? bh0 : bh1;
                if (h >= 0 && h < 2 && bh.active && gb.role == GAR_STICK_V2) {
                    state->currentState = {bh.stickX, bh.stickY};
                    state->isActive = XR_TRUE;
                    state->changedSinceLastSync = (fabsf(bh.stickX) > 0.01f || fabsf(bh.stickY) > 0.01f) ? XR_TRUE : XR_FALSE;
                    if (state->changedSinceLastSync && S.lastDisplayTime > 0) state->lastChangeTime = S.lastDisplayTime;
                }
            }
        }
    }
    return r;
}

SHIM_EXPORT XrResult XRAPI_CALL xrWaitFrame(XrSession session, const XrFrameWaitInfo *frameWaitInfo, XrFrameState *frameState) {
    auto fn = realSym<PFN_xrWaitFrame>("xrWaitFrame");
    if (!fn) return XR_ERROR_RUNTIME_FAILURE;
    XrResult r = fn(session, frameWaitInfo, frameState);
    if (XR_SUCCEEDED(r) && frameState) {
        S.lastDisplayTime = frameState->predictedDisplayTime;
        pollBareHands(frameState->predictedDisplayTime, 1.f / 72.f);
    }
    return r;
}

// ---- World scale & height: what the game was told must be undone before the frame reaches the compositor ----
// The game renders from scaled eye positions. If those same numbers are submitted, the compositor reprojects every
// frame from a place the head never was, which shows up as flicker and a world that moves with the head.
struct ScaleSnap { XrTime t = 0; float ws = 1.f, ho = 0.f; };
static std::mutex gScaleMtx;
static ScaleSnap gScaleHist[16];
static uint32_t gScaleN = 0;
static void rememberScale(XrTime t, float ws, float ho) {
    std::lock_guard<std::mutex> lk(gScaleMtx);
    for (auto &h : gScaleHist) if (h.t == t) { h.ws = ws; h.ho = ho; return; }
    gScaleHist[gScaleN++ & 15] = {t, ws, ho};
}
static ScaleSnap scaleForFrame(XrTime t) {
    std::lock_guard<std::mutex> lk(gScaleMtx);
    for (auto &h : gScaleHist) if (h.t == t && t != 0) return h;
    if (gScaleN > 0) return gScaleHist[(gScaleN - 1) & 15];   // the game asked for its views at another time
    return {t, S.wsLive.load(), S.hoLive.load()};
}
static void easeScale(float dt) {
    float k = 1.f - expf(-9.f * dt);
    float ws = S.wsLive.load(), wt = S.worldScale.load();
    S.wsLive.store(fabsf(wt - ws) < 0.002f ? wt : ws + (wt - ws) * k);
    float ho = S.hoLive.load(), ht = S.heightOfs.load();
    S.hoLive.store(fabsf(ht - ho) < 0.001f ? ht : ho + (ht - ho) * k);
}

struct UnscaledFrame {
    std::deque<XrCompositionLayerProjection> proj;
    std::deque<std::vector<XrCompositionLayerProjectionView>> views;
    std::deque<XrCompositionLayerDepthInfoKHR> depth;
    std::deque<XrCompositionLayerSpaceWarpInfoFB> warp;
    std::deque<XrCompositionLayerQuad> quads;
    std::deque<XrCompositionLayerCylinderKHR> cyls;
    std::deque<XrCompositionLayerEquirectKHR> eq1;
    std::deque<XrCompositionLayerEquirect2KHR> eq2;
    std::vector<const XrCompositionLayerBaseHeader *> layers;
    XrFrameEndInfo info{XR_TYPE_FRAME_END_INFO};
};
static void unscalePose(XrPosef &p, const ScaleSnap &sc, bool fixedSpace) {
    p.position.x *= sc.ws;
    p.position.y = (p.position.y - (fixedSpace ? sc.ho : 0.f)) * sc.ws;
    p.position.z *= sc.ws;
}
static const void *unscaleViewChain(const void *next, const ScaleSnap &sc, UnscaledFrame &o) {
    auto *n = (const XrBaseInStructure *) next;
    if (!n) return nullptr;
    if (n->type == XR_TYPE_COMPOSITION_LAYER_DEPTH_INFO_KHR) {
        o.depth.push_back(*(const XrCompositionLayerDepthInfoKHR *) n);
        auto &d = o.depth.back();
        d.nearZ *= sc.ws; d.farZ *= sc.ws;
        d.next = unscaleViewChain(n->next, sc, o);
        return &d;
    }
    if (n->type == XR_TYPE_COMPOSITION_LAYER_SPACE_WARP_INFO_FB) {
        o.warp.push_back(*(const XrCompositionLayerSpaceWarpInfoFB *) n);
        auto &w = o.warp.back();
        w.nearZ *= sc.ws; w.farZ *= sc.ws;
        w.appSpaceDeltaPose.position.x *= sc.ws;
        w.appSpaceDeltaPose.position.y *= sc.ws;
        w.appSpaceDeltaPose.position.z *= sc.ws;
        w.next = unscaleViewChain(n->next, sc, o);
        return &w;
    }
    return next;
}
static const XrFrameEndInfo *unscaleFrame(const XrFrameEndInfo *in, const ScaleSnap &sc, UnscaledFrame &o) {
    o.layers.reserve(in->layerCount);
    for (uint32_t i = 0; i < in->layerCount; i++) {
        const XrCompositionLayerBaseHeader *l = in->layers[i];
        if (!l) { o.layers.push_back(l); continue; }
        bool fixedSpace = isStaticSpace(l->space);
        switch (l->type) {
            case XR_TYPE_COMPOSITION_LAYER_PROJECTION: {
                o.proj.push_back(*(const XrCompositionLayerProjection *) l);
                auto &p = o.proj.back();
                o.views.emplace_back(p.views, p.views + p.viewCount);
                for (auto &v : o.views.back()) { unscalePose(v.pose, sc, fixedSpace); v.next = unscaleViewChain(v.next, sc, o); }
                p.views = o.views.back().data();
                o.layers.push_back((const XrCompositionLayerBaseHeader *) &p);
                break;
            }
            case XR_TYPE_COMPOSITION_LAYER_QUAD: {
                o.quads.push_back(*(const XrCompositionLayerQuad *) l);
                auto &q = o.quads.back();
                unscalePose(q.pose, sc, fixedSpace); q.size.width *= sc.ws; q.size.height *= sc.ws;
                o.layers.push_back((const XrCompositionLayerBaseHeader *) &q);
                break;
            }
            case XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR: {
                o.cyls.push_back(*(const XrCompositionLayerCylinderKHR *) l);
                auto &q = o.cyls.back();
                unscalePose(q.pose, sc, fixedSpace); q.radius *= sc.ws;
                o.layers.push_back((const XrCompositionLayerBaseHeader *) &q);
                break;
            }
            case XR_TYPE_COMPOSITION_LAYER_EQUIRECT_KHR: {
                o.eq1.push_back(*(const XrCompositionLayerEquirectKHR *) l);
                auto &q = o.eq1.back();
                unscalePose(q.pose, sc, fixedSpace); q.radius *= sc.ws;
                o.layers.push_back((const XrCompositionLayerBaseHeader *) &q);
                break;
            }
            case XR_TYPE_COMPOSITION_LAYER_EQUIRECT2_KHR: {
                o.eq2.push_back(*(const XrCompositionLayerEquirect2KHR *) l);
                auto &q = o.eq2.back();
                unscalePose(q.pose, sc, fixedSpace); q.radius *= sc.ws;
                o.layers.push_back((const XrCompositionLayerBaseHeader *) &q);
                break;
            }
            default: o.layers.push_back(l);
        }
    }
    o.info = *in;
    o.info.layers = o.layers.data();
    return &o.info;
}

#include "walls.h"

#ifdef METULAS_TEST
#include "ctrl_probe.h"
/** setprop debug.metulas.scale "<world scale> <field of view>": and does the frame that goes out fit the real head? */
static void scaleCheck(XrSession session, const XrFrameEndInfo *f) {
    static int n = 0, frames = 0; static float maxPos = 0, maxRot = 0, maxJump = 0, wasPos = 0; static double sum = 0;
    {   // for the test scripts: may a picture be taken, or is the room in it?
        static int64_t said = 0; bool room = f->environmentBlendMode != XR_ENVIRONMENT_BLEND_MODE_OPAQUE, full = false;
        for (uint32_t i = 0; i < f->layerCount; i++) if (f->layers[i]) { room |= f->layers[i]->type == XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB; full |= f->layers[i]->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION; }
        if (monotonicMs() - said > 700) { said = monotonicMs(); SLOGI("picture: %s", room ? "ROOM" : full ? "game" : "nothing"); }
    }
    if (n++ % 36 == 0) {
        char v[92] = ""; float ws = 1, fs = 1;
        if (__system_property_get("debug.metulas.scale", v) > 0 && sscanf(v, "%f %f", &ws, &fs) == 2) {
            gTestScale = true; S.worldScale.store(ws); S.fovScale.store(fs); S.videoFlags.store((S.videoFlags.load() & ~(3 << 6)) | (2 << 6));
        }
    }
    auto loc = realSym<PFN_xrLocateViews>("xrLocateViews");
    const XrCompositionLayerProjection *p = nullptr;
    for (uint32_t i = 0; i < f->layerCount && !p; i++) if (f->layers[i] && f->layers[i]->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) p = (const XrCompositionLayerProjection *) f->layers[i];
    if (!loc || !p || p->viewCount < 2) return;
    XrViewLocateInfo li{XR_TYPE_VIEW_LOCATE_INFO}; li.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO; li.displayTime = f->displayTime; li.space = p->space;
    XrViewState vs{XR_TYPE_VIEW_STATE}; XrView v[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}}; uint32_t c = 0;
    if (XR_FAILED(loc(session, &li, &vs, 2, &c, v)) || c < 2) return;
    float pos = 0, rot = 0;
    for (int e = 0; e < 2; e++) {
        const XrPosef &a = v[e].pose, &b = p->views[e].pose;
        pos = std::max(pos, vlen(vsub(v3(a.position.x, a.position.y, a.position.z), v3(b.position.x, b.position.y, b.position.z))) * 1000.f);
        rot = std::max(rot, 2.f * acosf(std::min(1.f, fabsf(a.orientation.x * b.orientation.x + a.orientation.y * b.orientation.y + a.orientation.z * b.orientation.z + a.orientation.w * b.orientation.w))) * 57.2958f);
    }
    frames++; sum += pos; maxPos = std::max(maxPos, pos); maxRot = std::max(maxRot, rot); maxJump = std::max(maxJump, fabsf(pos - wasPos)); wasPos = pos;
    if (frames < 108) return;
    const XrPosef &l = p->views[0].pose, &r = p->views[1].pose; const float eyes = vlen(vsub(v3(l.position.x, l.position.y, l.position.z), v3(r.position.x, r.position.y, r.position.z))) * 1000.f;
    SLOGI("scale: world %.2f fov %.2f | off by %.2f mm (most %.2f, jump %.2f) %.2f deg | eyes %.1f mm, picture %.0f%% x %.0f%% of the lens", S.wsLive.load(), S.fovScale.load(), sum / frames, maxPos, maxJump, maxRot, eyes,
          100.f * (tanf(p->views[0].fov.angleRight) - tanf(p->views[0].fov.angleLeft)) / (tanf(v[0].fov.angleRight) - tanf(v[0].fov.angleLeft)),
          100.f * (tanf(p->views[0].fov.angleUp) - tanf(p->views[0].fov.angleDown)) / (tanf(v[0].fov.angleUp) - tanf(v[0].fov.angleDown)));
    frames = 0; sum = 0; maxPos = maxRot = maxJump = 0;
}
#endif

SHIM_EXPORT XrResult XRAPI_CALL xrEndFrame(XrSession session, const XrFrameEndInfo *frameEndInfo) {
    auto fn = realSym<PFN_xrEndFrame>("xrEndFrame");
    if (!fn) return XR_ERROR_RUNTIME_FAILURE;
    if (session != S.sess || !frameEndInfo) return fn(session, frameEndInfo);
#ifdef METULAS_TEST
    {   // setprop debug.metulas.bare 1: hands over nothing at all, to see what lies under this app
        char bare[92] = ""; __system_property_get("debug.metulas.bare", bare);
        if (bare[0] == '1') { XrFrameEndInfo none = *frameEndInfo; none.layerCount = 0; none.layers = nullptr; return fn(session, &none); }
    }
#endif

    UnscaledFrame trueFrame;
    {
        ScaleSnap sc = scaleForFrame(frameEndInfo->displayTime);
        if ((fabsf(sc.ws - 1.f) > 0.0005f || fabsf(sc.ho) > 0.0005f) && frameEndInfo->layerCount > 0 && frameEndInfo->layers)
            frameEndInfo = unscaleFrame(frameEndInfo, sc, trueFrame);
#ifdef METULAS_TEST
        ctrlProbe(session, frameEndInfo->displayTime);
        scaleCheck(session, frameEndInfo);
#endif
    }

    int64_t nowMs = monotonicMs();
    if (S.firstFrameMs == 0) S.firstFrameMs = nowMs;
    bool hasProj = false;
    for (uint32_t i = 0; i < frameEndInfo->layerCount; i++) {
        if (frameEndInfo->layers[i] && frameEndInfo->layers[i]->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
            hasProj = true; break;
        }
    }
    float endDtMs = (S.lastEndFrameMs > 0) ? (float) (nowMs - S.lastEndFrameMs) : 16.f;
    S.lastEndFrameMs = nowMs;
    easeScale(std::max(0.004f, std::min(0.05f, endDtMs * 0.001f)));

    // Stay on the 3 loading dots until the ACTUAL 3D game scene has finished loading (NOT Meta's loading screen or Unity's 2D splash/load hitches!):
    // Requires: session FOCUSED, real 3D stereo projection layer (hasProj), actions attached, >= 3.0s since focus, and >= 2.2s continuous hitch-free rendering!
    bool focusedNow = (S.sessionState == XR_SESSION_STATE_FOCUSED);
    float focusSec = (focusedNow && S.focusedSinceMs > 0) ? (nowMs - S.focusedSinceMs) * 0.001f : 0.f;
    if (S.loadDoneAtSec < 0.f) {
        if (focusedNow && hasProj && endDtMs < 75.f && (S.actionsAttached || focusSec >= 4.5f)) {
            S.steadyRenderMs += std::min(40.f, endDtMs);
            if (focusSec >= 3.0f && S.steadyRenderMs >= 2200.f) {
                S.loadDoneAtSec = (nowMs - S.firstFrameMs) * 0.001f;
            }
        } else if (focusedNow && frameEndInfo->layerCount > 0 && focusSec >= 14.0f) {
            S.loadDoneAtSec = (nowMs - S.firstFrameMs) * 0.001f;
        } else {
            S.steadyRenderMs = 0.f;
        }
    }
    // Always poll bare hand tracking so controllers-on-floor hand tracking works EVERY frame (in-game AND in-menu!)
    pollBareHands(frameEndInfo->displayTime, std::max(0.004f, std::min(0.05f, endDtMs * 0.001f)));

    // ALWAYS tick animations & actions even if the game skipped xrSyncActions (or hasn't attached actions yet while loading!)
    // A game that asks for its buttons on another thread is always a frame off here: asking again then took its buttons away and read the menu button twice.
    if (S.lastPolledTime != frameEndInfo->displayTime && nowMs - S.lastSyncMs.load() > 200) {
        if (S.actionsAttached && S.toggleSet) {
            auto fnSync = realSym<PFN_xrSyncActions>("xrSyncActions");
            if (fnSync) {
                XrActiveActionSet aas[2]; uint32_t cnt = 0;
                aas[cnt++] = {S.toggleSet, XR_NULL_PATH};
                if ((S.menuOpen.load() || S.menuAnim > 0.01f) && S.uiSet) aas[cnt++] = {S.uiSet, XR_NULL_PATH};
                XrActionsSyncInfo si{XR_TYPE_ACTIONS_SYNC_INFO};
                si.countActiveActionSets = cnt; si.activeActionSets = aas;
                fnSync(session, &si);
            }
        }
        float dt = (S.lastFrameMs > 0) ? std::max(0.004f, std::min(0.05f, (nowMs - S.lastFrameMs) * 0.001f)) : (1.f / 72.f);
        S.lastFrameMs = nowMs;
        S.lastPolledTime = frameEndInfo->displayTime;
        tickShimFrame(frameEndInfo->displayTime, dt);
    }

    float loadSec = (nowMs - S.firstFrameMs) * 0.001f;
    float loadAlpha = (S.loadDoneAtSec < 0.f) ? 1.f
                    : std::max(0.f, 1.f - (loadSec - S.loadDoneAtSec) / 0.40f);
#ifdef METULAS_RUNTIME
    loadAlpha = 0.f;        // the unchanged game starts the way it always does
#endif
#ifdef METULAS_TEST
    {   // setprop debug.metulas.menu <n>: what the Meta button does
        static char was[92] = ""; char now[92] = ""; __system_property_get("debug.metulas.menu", now);
        if (strcmp(was, now) && S.firstFrameMs && nowMs - S.firstFrameMs > 6000) {
            strcpy(was, now); const bool open = !S.menuOpen.load(); if (open) { S.uiValid = false; S.smoothDotInit = false; S.dotAlpha = 0.f; S.dragPanel = -1; }
            S.lastMetaToggleMs = nowMs; S.menuOpen.store(open); if (open) sayMenuOpen(S.lastDisplayTime); else { uint8_t op = 0; ipcSend(2, &op, 1); } triggerDismissQuestBarAsync(); SLOGI("test: menu %d", (int) open);
        }
    }
#endif
    bool showMenu = S.authVerified.load() && (S.menuOpen.load() || S.menuAnim > 0.01f);

    // Apply live Refresh Rate, Motion Smoothing / Legacy Reprojection, and Recenter inside patched games!
    if (S.authVerified.load()) {
        float wantHz = S.refreshHz.load();
        if (S.extRefreshRate && wantHz >= 60.f && fabsf(wantHz - S.appliedRefreshHz) > 0.5f) {
            S.appliedRefreshHz = wantHz;
            auto gipa = realSym<PFN_xrGetInstanceProcAddr>("xrGetInstanceProcAddr");
            PFN_xrRequestDisplayRefreshRateFB fnRR = nullptr;
            if (gipa && S.inst) gipa(S.inst, "xrRequestDisplayRefreshRateFB", (PFN_xrVoidFunction *) &fnRR);
            if (fnRR) fnRR(session, wantHz);
        }
        int vf = S.videoFlags.load();
        if (S.extPerfSettings && vf != S.appliedVideoFlags) {
            S.appliedVideoFlags = vf;
            auto gipa = realSym<PFN_xrGetInstanceProcAddr>("xrGetInstanceProcAddr");
            PFN_xrPerfSettingsSetPerformanceLevelEXT fnPerf = nullptr;
            if (gipa && S.inst) gipa(S.inst, "xrPerfSettingsSetPerformanceLevelEXT", (PFN_xrVoidFunction *) &fnPerf);
            if (fnPerf) {
                bool motionSmooth = (vf & 8) != 0, legacyReproj = (vf & 16) != 0;
                XrPerfSettingsLevelEXT lv = legacyReproj ? XR_PERF_SETTINGS_LEVEL_SUSTAINED_LOW_EXT
                        : (motionSmooth ? XR_PERF_SETTINGS_LEVEL_BOOST_EXT : XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT);
                fnPerf(session, XR_PERF_SETTINGS_DOMAIN_GPU_EXT, lv);
                fnPerf(session, XR_PERF_SETTINGS_DOMAIN_CPU_EXT, lv);
            }
        }
        if ((vf & 16) != 0) {
            static int64_t lastLegMs = 0;
            float hz = (S.appliedRefreshHz >= 60.f) ? S.appliedRefreshHz : 72.f;
            int64_t halfMs = (int64_t) lroundf(2000.f / hz);
            if (lastLegMs > 0 && (nowMs - lastLegMs) < halfMs - 1) {
                usleep((useconds_t) std::min<int64_t>(18000, (halfMs - (nowMs - lastLegMs)) * 1000));
            }
            lastLegMs = monotonicMs();
        }
        int rSeq = S.recenterSeq.load();
        if (rSeq != S.appliedRecenterSeq) {
            S.appliedRecenterSeq = rSeq;
            if (S.menuOpen.load()) placeUiInFrontOfHead(frameEndInfo->displayTime);
        }
    }

    // Hardware zero-cost Night Display + Color Correction Filter + Brightness Dimmer via XR_KHR_composition_layer_color_scale_bias!
    bool nightOn = S.nightDisplay.load();
    int cFilt = S.colorFilter.load();
    float bDim = std::max(0.25f, std::min(1.0f, S.brightnessDim.load()));
    bool needColorMod = S.extColorScale && (nightOn || cFilt > 0 || bDim < 0.99f);
    XrColor4f tintScale = {bDim, bDim, bDim, 1.f};
    XrColor4f tintBias  = {0.f, 0.f, 0.f, 0.f};
    if (nightOn) { tintScale.r *= 1.00f; tintScale.g *= 0.78f; tintScale.b *= 0.54f; }
    if (cFilt == 1)      { tintScale.r *= 1.00f; tintScale.g *= 0.86f; tintScale.b *= 1.06f; tintBias.r = 0.03f; tintBias.b = 0.02f; }
    else if (cFilt == 2) { tintScale.r *= 0.88f; tintScale.g *= 1.00f; tintScale.b *= 1.06f; tintBias.g = 0.03f; tintBias.b = 0.02f; }
    else if (cFilt == 3) { tintScale.r *= 1.06f; tintScale.g *= 0.96f; tintScale.b *= 0.80f; tintBias.r = 0.02f; tintBias.g = 0.02f; }
    else if (cFilt == 4) { tintScale.r *= 0.92f; tintScale.g *= 0.90f; tintScale.b *= 0.86f; }

    if (S.menuVer == 6 && !gPhone && S.loadDoneAtSec >= 0.f) steamSurface();
    int fovMode = (S.videoFlags.load() >> 6) & 3; // 0=Game Wide, 1=Real SteamVR Crop, 2=Smooth Panini
    float curFs = S.fovScale.load();
    bool wantFovRemap = (fovMode == 0 || fovMode == 2) && (fabsf(curFs - 1.f) > 0.005f) && S.hasRealEyeFov;
    if (loadAlpha <= 0.005f && !showMenu && !wantFovRemap && !needColorMod && !gGameWalls) { maybeCaptureGameEye(frameEndInfo, nowMs); return fn(session, frameEndInfo); }

    if (loadAlpha > 0.005f || showMenu || gGameWalls) ensureSwapchains();

    std::vector<const XrCompositionLayerBaseHeader *> layers;
    layers.reserve(frameEndInfo->layerCount + NP + 5);
    int gameProjIdx = -1;
    const XrCompositionLayerProjection *gameProjPtr = nullptr;
    for (uint32_t i = 0; i < frameEndInfo->layerCount; i++) {
        layers.push_back(frameEndInfo->layers[i]);
        if (gameProjIdx < 0 && frameEndInfo->layers[i] && frameEndInfo->layers[i]->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
            const auto *pl = (const XrCompositionLayerProjection *) frameEndInfo->layers[i];
            if (pl->viewCount >= 2) { gameProjIdx = (int) i; gameProjPtr = pl; }
        }
    }

    // 0. FOV Mode Projection Handling:
    // - Mode 0 (Game Wide FOV): zero-cost rectilinear remap — game rendered wider/narrower FOV, submit across full physical lenses!
    // - Mode 1 (Real SteamVR Crop): leave game's cropped FOV intact so compositor renders exact black-border high-PPD crop!
    // - Mode 2 (Smooth Panini): smooth wide-angle GPU warp pass (straight verticals, even horizontal spread)!
    XrCompositionLayerProjection warpedProj{};
    XrCompositionLayerProjectionView warpedViews[2]{};
    bool didFovWarp = false;
    if (wantFovRemap && gameProjIdx >= 0 && gameProjPtr) {
        bool moves = false, ours = true;            // moves: the game also hands in how things move (space warp), which has to fit its picture; ours: it really drew with our angles
        for (int e = 0; e < 2; e++) {
            for (auto *x = (const XrBaseInStructure *) gameProjPtr->views[e].next; x; x = x->next) if (x->type == XR_TYPE_COMPOSITION_LAYER_SPACE_WARP_INFO_FB) moves = true;
            if (fabsf(gameProjPtr->views[e].fov.angleLeft - S.realEyeFov[e].angleLeft) < 1e-3f && fabsf(gameProjPtr->views[e].fov.angleRight - S.realEyeFov[e].angleRight) < 1e-3f) ours = false;
        }
        if (!ours) { }
        else if (fovMode == 2 && !moves && runFovWarpPass(gameProjPtr, warpedProj, warpedViews)) {
            layers[gameProjIdx] = (const XrCompositionLayerBaseHeader *) &warpedProj;
            didFovWarp = true;
        } else {
            warpedProj = *gameProjPtr;
            warpedViews[0] = gameProjPtr->views[0];
            warpedViews[1] = gameProjPtr->views[1];
            warpedViews[0].fov = S.realEyeFov[0];
            warpedViews[1].fov = S.realEyeFov[1];
            warpedProj.viewCount = 2;
            warpedProj.views = warpedViews;
            layers[gameProjIdx] = (const XrCompositionLayerBaseHeader *) &warpedProj;
            didFovWarp = true;
        }
    }

    // 0b. Apply Night Display / Color Filter / Brightness Dimmer cleanly onto the game's projection layer!
    XrCompositionLayerProjection tintedGameProj{};
    XrCompositionLayerColorScaleBiasKHR gameCsb{XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR};
    if (needColorMod && gameProjIdx >= 0) {
        const auto *srcProj = didFovWarp ? &warpedProj : gameProjPtr;
        if (srcProj) {
            tintedGameProj = *srcProj;
            gameCsb.next = tintedGameProj.next;
            gameCsb.colorScale = tintScale;
            gameCsb.colorBias  = tintBias;
            tintedGameProj.next = &gameCsb;
            layers[gameProjIdx] = (const XrCompositionLayerBaseHeader *) &tintedGameProj;
        }
    }

    // 1. 2-second seamless 3-loading-dots curtain over game startup (menu still renders ON TOP if opened!)
    XrCompositionLayerQuad qBlack{XR_TYPE_COMPOSITION_LAYER_QUAD};
    XrCompositionLayerQuad qDots{XR_TYPE_COMPOSITION_LAYER_QUAD};
    XrCompositionLayerColorScaleBiasKHR csbBlack{XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR};
    if (loadAlpha > 0.005f && R3D.blackSc && R3D.loadSc && S.viewSpace) {
        uploadThreeDotsFrame(loadSec, loadAlpha);
        csbBlack.colorScale = {loadAlpha, loadAlpha, loadAlpha, loadAlpha};
        csbBlack.colorBias = {0, 0, 0, 0};

        qBlack.next = S.extColorScale ? &csbBlack : nullptr;
        qBlack.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        qBlack.space = S.viewSpace;
        qBlack.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        qBlack.subImage.swapchain = R3D.blackSc;
        qBlack.subImage.imageRect = {{0, 0}, {16, 16}};
        qBlack.pose.orientation = {0, 0, 0, 1};
        qBlack.pose.position = {0, 0, -1.6f};
        qBlack.size = {8.f, 8.f};
        layers.push_back((const XrCompositionLayerBaseHeader *) &qBlack);

        qDots.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        qDots.space = S.viewSpace;
        qDots.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        qDots.subImage.swapchain = R3D.loadSc;
        qDots.subImage.imageRect = {{0, 0}, {320, 128}};
        qDots.pose.orientation = {0, 0, 0, 1};
        qDots.pose.position = {0, 0, -1.5f};
        qDots.size = {0.32f, 0.128f};
        layers.push_back((const XrCompositionLayerBaseHeader *) &qDots);
    }

    // 2. Actual Metulas 3D Menu (curved/flat panels + Dock + Keyboard + Toast + smooth animations + 3D Hands & Controllers!)
    XrCompositionLayerCylinderKHR cylLayers[NP];
    XrCompositionLayerQuad quadLayers[NP];
    XrCompositionLayerColorScaleBiasKHR csb[NP];
    XrCompositionLayerProjection ctrlLayer{};
    XrCompositionLayerProjectionView ctrlViews[2]{};

    CapSnap photo;                                  // the menu goes into photos and videos of the game too
    gCap.wantEye = -1; gCap.eyeNow = false;
    if (showMenu && S.localSpace) {
        if (!S.uiValid) placeUiInFrontOfHead(frameEndInfo->displayTime);
        const bool taking = capDue(nowMs); const int eye = S.capEye.load() == 1 ? 1 : 0; const size_t mine = layers.size();
        if (taking) { gCap.wantEye = eye; gCap.wantNow = S.photoPending.load(); }
        for (int i = 1; i < NP; i++) uploadPanelIfDirty(S.panels[i]);
        liveFrame();
        steamLayers(layers, 16 - (int) layers.size() - 1 - (gGameWalls ? 4 : 0), S.menuOpen.load() ? 1.f : S.menuAnim, tintScale, tintBias);

        const int drawOrder[6] = {P_LEFT, P_RIGHT, P_MAIN, P_TOAST, P_DOCK, P_KEY};
        for (int pi : drawOrder) {
            ShimPanel &p = S.panels[pi];
            if (!p.sc || !p.hasData || steamHides(pi)) continue;
            float a = p.alpha * S.menuAnim;
            if (a <= 0.02f) continue;
            if (S.openedAtMs && a > .5f && pi != P_TOAST) { SLOGI("The menu is there after %lld ms", (long long) (monotonicMs() - S.openedAtMs)); S.openedAtMs = 0; }

            float ease = 1.f - (1.f - a) * (1.f - a) * (1.f - a);
            bool v57Anim = (feel57(S.menuVer));
            bool isWin = (pi == P_MAIN || pi == P_LEFT || pi == P_RIGHT);
            bool isDock = (pi == P_DOCK);
            float spr = v57Anim ? ((isWin ? 0.015f : 0.010f) * sinf(ease * 3.14159265f) * ease) : 0.f;
            float scAnim = v57Anim ? ((isWin ? 0.89f : 0.91f) + (isWin ? 0.11f : 0.09f) * ease + spr) : (0.93f + 0.07f * ease);
            V3 animPos = v57Anim
                    ? vadd(p.pos, vrot(p.rot, v3(0.f, (isWin ? -0.048f : isDock ? -0.032f : -0.025f) * (1.f - ease) * p.scale,
                                                 (isWin ? -0.052f : isDock ? -0.028f : -0.02f) * (1.f - ease) * p.scale)))
                    : p.pos;
            float uw = p.uw > 0 ? p.uw : (float) p.wpx;
            float uh = p.uh > 0 ? p.uh : (float) p.hpx;
            float wm = p.wm * (uw / (float) p.wpx) * p.scale * scAnim;
            float hm = p.hm * (uh / (float) p.hpx) * p.scale * scAnim;
            int32_t uwPx = std::max(1, std::min(p.wpx, (int32_t) lroundf(uw)));
            int32_t uhPx = std::max(1, std::min(p.hpx, (int32_t) lroundf(uh)));
            XrRect2Di rect = {{0, (S.gfx == GFX_GLES) ? (p.hpx - uhPx) : 0}, {uwPx, uhPx}};

            csb[pi] = {XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR};
            float outA = v57Anim ? ease : a;
            csb[pi].colorScale = {outA * tintScale.r, outA * tintScale.g, outA * tintScale.b, outA};
            csb[pi].colorBias = {tintBias.r * outA, tintBias.g * outA, tintBias.b * outA, 0};

            const bool film = pi == gLive.at && uw > 1 && uh > 1;       // the PC's screen, behind the hole in this window
            const float fx0 = gLive.u[0] * p.wpx / uw, fx1 = gLive.u[2] * p.wpx / uw, fy0 = gLive.u[1] * p.hpx / uh, fy1 = gLive.u[3] * p.hpx / uh;
            static XrCompositionLayerCylinderKHR filmCyl; static XrCompositionLayerQuad filmQuad;
            bool curved = S.extCylinder && (((S.fullView || S.menuVer == 2 || S.menuVer == 5 || S.menuVer == 6) && (pi == P_MAIN || pi == P_LEFT || pi == P_RIGHT))
                       || ((S.menuVer == 2 || S.menuVer == 5 || S.menuVer == 6) && pi == P_DOCK));
            if (curved && wm > 0.01f && hm > 0.01f) {
                const float chord = 2.f * CURV_R_NORM * sinf(CURV_HALF_ANG);
                const float R = (CURV_R_NORM / chord) * wm;
                // Cylinder center sits +R along panel's +Z so curved surface passes directly through animPos!
                V3 cylCenter = vadd(animPos, vrot(p.rot, v3(0, 0, R)));
                XrCompositionLayerCylinderKHR &cl = cylLayers[pi];
                cl = {XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR};
                cl.next = S.extColorScale ? &csb[pi] : nullptr;
                cl.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                cl.space = S.localSpace;
                cl.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                cl.subImage.swapchain = p.sc;
                cl.subImage.imageRect = rect;
                cl.subImage.imageArrayIndex = 0;
                cl.pose.orientation = {p.rot.x, p.rot.y, p.rot.z, p.rot.w};
                cl.pose.position = {cylCenter.x, cylCenter.y, cylCenter.z};
                cl.radius = R;
                cl.centralAngle = 2.f * CURV_HALF_ANG;
                cl.aspectRatio = (2.f * CURV_HALF_ANG * R) / hm;
                if (film) {
                    filmCyl = cl;
                    const float ang = 2.f * CURV_HALF_ANG;
                    const Q4 q = qmul(p.rot, qaxis(v3(0, 1, 0), -((fx0 + fx1) * .5f - .5f) * ang));
                    const V3 c = vadd(cylCenter, vrot(p.rot, v3(0, (.5f - (fy0 + fy1) * .5f) * hm, 0)));
                    filmCyl.subImage = liveImage();
                    filmCyl.pose.orientation = {q.x, q.y, q.z, q.w}; filmCyl.pose.position = {c.x, c.y, c.z};
                    filmCyl.centralAngle = ang * (fx1 - fx0);
                    filmCyl.aspectRatio = (filmCyl.centralAngle * R) / std::max(.01f, hm * (fy1 - fy0));
                    layers.push_back((const XrCompositionLayerBaseHeader *) &filmCyl);
                }
                layers.push_back((const XrCompositionLayerBaseHeader *) &cl);
            } else {
                XrCompositionLayerQuad &ql = quadLayers[pi];
                ql = {XR_TYPE_COMPOSITION_LAYER_QUAD};
                ql.next = S.extColorScale ? &csb[pi] : nullptr;
                ql.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                ql.space = S.localSpace;
                ql.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                ql.subImage.swapchain = p.sc;
                ql.subImage.imageRect = rect;
                ql.subImage.imageArrayIndex = 0;
                ql.pose.orientation = {p.rot.x, p.rot.y, p.rot.z, p.rot.w};
                ql.pose.position = {animPos.x, animPos.y, animPos.z};
                ql.size = {wm, hm};
                if (film) {
                    filmQuad = ql;
                    const V3 c = vadd(animPos, vrot(p.rot, v3(((fx0 + fx1) * .5f - .5f) * wm, (.5f - (fy0 + fy1) * .5f) * hm, 0)));
                    filmQuad.subImage = liveImage();
                    filmQuad.pose.position = {c.x, c.y, c.z}; filmQuad.size = {wm * (fx1 - fx0), hm * (fy1 - fy0)};
                    layers.push_back((const XrCompositionLayerBaseHeader *) &filmQuad);
                }
                layers.push_back((const XrCompositionLayerBaseHeader *) &ql);
            }
        }

        // Composite full stereo 3D Metulas Controllers + 3D VrShell Hands + Laser + Cursor ON TOP!
        bool seeHands = true;
#ifdef METULAS_RUNTIME
        if (gPhone) seeHands = gLink.hands() == 2;
#endif
        if (seeHands && renderStereo3DOverlay(frameEndInfo, S.menuAnim, ctrlLayer, ctrlViews)) {
            layers.push_back((const XrCompositionLayerBaseHeader *) &ctrlLayer);
        }
        if (taking && gameProjPtr) {
            auto views = realSym<PFN_xrLocateViews>("xrLocateViews");
            XrViewLocateInfo at{XR_TYPE_VIEW_LOCATE_INFO}; at.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO; at.displayTime = frameEndInfo->displayTime; at.space = S.localSpace;
            XrViewState st{XR_TYPE_VIEW_STATE}; XrView v[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}}; uint32_t n = 0;
            if (views && XR_SUCCEEDED(views(session, &at, &st, 2, &n, v)) && n >= 2) {
                const XrFovf f = didFovWarp ? S.realEyeFov[eye] : gameProjPtr->views[eye].fov; const XrPosef &p = v[eye].pose;
                photo.view = {{p.position.x, p.position.y, p.position.z}, {p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w}, tanf(f.angleLeft), tanf(f.angleRight), tanf(f.angleDown), tanf(f.angleUp)};
                capList(layers, mine, tintScale, photo.layers);
                photo.on = true;
            }
        }
    }
    maybeCaptureGameEye(frameEndInfo, nowMs, photo.on ? &photo : nullptr);

    if (gGameWalls) wallsLayers(frameEndInfo->displayTime, layers);

    // Guard Quest's 16-layer composition limit so multi-layer games never fail with XR_ERROR_LAYER_LIMIT_EXCEEDED!
    if (layers.size() > 16 && frameEndInfo->layerCount > 0) {
        size_t over = layers.size() - 16;
        size_t gameCount = frameEndInfo->layerCount;
        for (int idx = (int) gameCount - 1; idx >= 0 && over > 0; idx--) {
            if (layers[idx] && layers[idx]->type != XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
                layers.erase(layers.begin() + idx);
                over--;
            }
        }
        if (layers.size() > 16) layers.resize(16);
    }

    XrFrameEndInfo mod = *frameEndInfo;
    mod.layerCount = (uint32_t) layers.size();
    mod.layers = layers.data();
    return fn(session, &mod);
}

static void scaleSpaceVelocityChain(void *next, float inv) {
    auto *cur = reinterpret_cast<XrBaseOutStructure *>(next);
    while (cur) {
        if (cur->type == XR_TYPE_SPACE_VELOCITY) {
            auto *sv = reinterpret_cast<XrSpaceVelocity *>(cur);
            if (sv->velocityFlags & XR_SPACE_VELOCITY_LINEAR_VALID_BIT) {
                sv->linearVelocity.x *= inv;
                sv->linearVelocity.y *= inv;
                sv->linearVelocity.z *= inv;
            }
        }
        cur = cur->next;
    }
}

SHIM_EXPORT XrResult XRAPI_CALL xrEnumerateViewConfigurationViews(XrInstance instance, XrSystemId systemId,
                                                                   XrViewConfigurationType viewConfigType,
                                                                   uint32_t viewCapacityInput, uint32_t *viewCountOutput,
                                                                   XrViewConfigurationView *views) {
    auto fn = realSym<PFN_xrEnumerateViewConfigurationViews>("xrEnumerateViewConfigurationViews");
    if (!fn) return XR_ERROR_FUNCTION_UNSUPPORTED;
    XrResult r = fn(instance, systemId, viewConfigType, viewCapacityInput, viewCountOutput, views);
    if (XR_SUCCEEDED(r) && views && viewCountOutput && viewCapacityInput > 0) {
        float rs = S.resScale.load();
        if (fabsf(rs - 1.f) > 0.02f) {
            float lin = sqrtf(std::max(0.20f, std::min(2.00f, rs)));
            uint32_t n = std::min(viewCapacityInput, *viewCountOutput);
            for (uint32_t i = 0; i < n; i++) {
                uint32_t maxW = views[i].maxImageRectWidth ? views[i].maxImageRectWidth : 3072u;
                uint32_t maxH = views[i].maxImageRectHeight ? views[i].maxImageRectHeight : 3072u;
                uint32_t rw = (uint32_t) lroundf(views[i].recommendedImageRectWidth * lin);
                uint32_t rh = (uint32_t) lroundf(views[i].recommendedImageRectHeight * lin);
                views[i].recommendedImageRectWidth  = std::max(512u, std::min(maxW, (rw + 3u) & ~3u));
                views[i].recommendedImageRectHeight = std::max(512u, std::min(maxH, (rh + 3u) & ~3u));
            }
        }
    }
    return r;
}

static bool trySynthesizeBareSpaceLocation(XrSpace space, XrSpace baseSpace, XrTime time, XrSpaceLocationFlags &flags, XrPosef &pose, void *nextChain) {
    GameSpaceInfo si{};
    GameActBind gb{};
    {
        std::lock_guard<std::mutex> lk(S.gameBindMtx);
        auto sit = S.gameSpaces.find(space);
        if (sit == S.gameSpaces.end()) return false;
        si = sit->second;
        auto ait = S.gameActs.find(si.action);
        if (ait != S.gameActs.end()) gb = ait->second;
    }
    if (si.isDetached) {
        if (snapshotBareHand(0).active || snapshotBareHand(1).active) flags = 0;
        return false;
    }
    int h = (si.subHand >= 0) ? si.subHand : gb.hand;
    if (h < 0 || h > 1) return false;
    BareHandState bh = snapshotBareHand(h);
    // On Quest, bh.active is ONLY true when Horizon OS has switched to bare hand tracking!
    // Unconditionally override resting floor-controller poses so in-game hands move immediately with your real hands!
    if (!bh.active) return false;
    bool isAim = (gb.role == GAR_AIM);
    V3 hp = isAim ? bh.aimPos : bh.gripPos;
    Q4 hq = isAim ? bh.aimRot : bh.gripRot;
    V3 hv = bh.linVel;
    V3 offP = {si.poseInAct.position.x, si.poseInAct.position.y, si.poseInAct.position.z};
    Q4 offQ = {si.poseInAct.orientation.x, si.poseInAct.orientation.y, si.poseInAct.orientation.z, si.poseInAct.orientation.w};
    if (offQ.x * offQ.x + offQ.y * offQ.y + offQ.z * offQ.z + offQ.w * offQ.w < 0.1f) offQ = {0, 0, 0, 1};
    hp = vadd(hp, vrot(hq, offP));
    hq = qmul(hq, offQ);
    if (baseSpace != S.localSpace && S.localSpace) {
        auto fnLoc = realSym<PFN_xrLocateSpace>("xrLocateSpace");
        XrTime qTime = (time > 0) ? time : S.lastDisplayTime;
        if (fnLoc && qTime > 0) {
            XrSpaceLocation l2b{XR_TYPE_SPACE_LOCATION};
            if (XR_SUCCEEDED(fnLoc(S.localSpace, baseSpace, qTime, &l2b))
                    && (l2b.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT)) {
                V3 bp = {l2b.pose.position.x, l2b.pose.position.y, l2b.pose.position.z};
                Q4 bq = {l2b.pose.orientation.x, l2b.pose.orientation.y, l2b.pose.orientation.z, l2b.pose.orientation.w};
                hp = vadd(bp, vrot(bq, hp));
                hq = qmul(bq, hq);
                hv = vrot(bq, hv);
            }
        }
    }
    pose.position = {hp.x, hp.y, hp.z};
    pose.orientation = {hq.x, hq.y, hq.z, hq.w};
    flags = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_POSITION_TRACKED_BIT
          | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT;
    for (auto *cur = reinterpret_cast<XrBaseOutStructure *>(nextChain); cur; cur = cur->next) {
        if (cur->type == XR_TYPE_SPACE_VELOCITY) {
            auto *sv = reinterpret_cast<XrSpaceVelocity *>(cur);
            sv->velocityFlags |= XR_SPACE_VELOCITY_LINEAR_VALID_BIT | XR_SPACE_VELOCITY_ANGULAR_VALID_BIT;
            sv->linearVelocity = {hv.x, hv.y, hv.z};
            sv->angularVelocity = {0.f, 0.f, 0.f};
        }
    }
    if (!S.loggedBareLocate[h]) {
        S.loggedBareLocate[h] = true;
        SLOGI("Synthesizing bare hand %d pose into game xrLocateSpace! (role=%d pos=%.2f,%.2f,%.2f)",
              h, (int) gb.role, hp.x, hp.y, hp.z);
    }
    return true;
}

SHIM_EXPORT XrResult XRAPI_CALL xrLocateSpace(XrSpace space, XrSpace baseSpace, XrTime time, XrSpaceLocation *location) {
    auto fn = realSym<PFN_xrLocateSpace>("xrLocateSpace");
    if (!fn) return XR_ERROR_FUNCTION_UNSUPPORTED;
    XrResult r = fn(space, baseSpace, time, location);
    if (XR_SUCCEEDED(r) && location) {
        if (time > 0) pollBareHands(time, 1.f / 72.f);
        trySynthesizeBareSpaceLocation(space, baseSpace, time, location->locationFlags, location->pose, location->next);
        float ws = S.wsLive.load();
        float hOfs = (isStaticSpace(baseSpace) && !isStaticSpace(space)) ? S.hoLive.load() : 0.f;   // never between hand and head
        if (fabsf(ws - 1.f) > 0.0005f || fabsf(hOfs) > 0.0005f) {
            float inv = 1.f / ws;
            if (location->locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) {
                location->pose.position.x *= inv;
                location->pose.position.y = location->pose.position.y * inv + hOfs;
                location->pose.position.z *= inv;
            }
            if (fabsf(ws - 1.f) > 0.0005f) scaleSpaceVelocityChain(location->next, inv);
        }
    }
    return r;
}

SHIM_EXPORT XrResult XRAPI_CALL xrLocateSpaces(XrSession session, const XrSpacesLocateInfo *locateInfo, XrSpaceLocations *spaceLocations) {
    auto fn = realSym<PFN_xrLocateSpaces>("xrLocateSpaces");
    if (!fn) return XR_ERROR_FUNCTION_UNSUPPORTED;
    XrResult r = fn(session, locateInfo, spaceLocations);
    if (XR_SUCCEEDED(r) && locateInfo && spaceLocations && spaceLocations->locations) {
        if (S.lastBareTime == 0 && locateInfo->time > 0) pollBareHands(locateInfo->time, 1.f / 72.f);
        for (uint32_t i = 0; i < spaceLocations->locationCount && i < locateInfo->spaceCount; i++) {
            trySynthesizeBareSpaceLocation(locateInfo->spaces[i], locateInfo->baseSpace, locateInfo->time,
                                           spaceLocations->locations[i].locationFlags, spaceLocations->locations[i].pose, nullptr);
        }
        float ws = S.wsLive.load(), ho = S.hoLive.load();
        if (fabsf(ws - 1.f) > 0.0005f || fabsf(ho) > 0.0005f) {
            float inv = 1.f / ws;
            bool baseFixed = isStaticSpace(locateInfo->baseSpace);
            for (uint32_t i = 0; i < spaceLocations->locationCount && i < locateInfo->spaceCount; i++) {
                if (spaceLocations->locations[i].locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) {
                    float hOfs = (baseFixed && !isStaticSpace(locateInfo->spaces[i])) ? ho : 0.f;
                    spaceLocations->locations[i].pose.position.x *= inv;
                    spaceLocations->locations[i].pose.position.y = spaceLocations->locations[i].pose.position.y * inv + hOfs;
                    spaceLocations->locations[i].pose.position.z *= inv;
                }
            }
        }
    }
    return r;
}

SHIM_EXPORT XrResult XRAPI_CALL xrLocateViews(XrSession session, const XrViewLocateInfo *viewLocateInfo, XrViewState *viewState,
                                               uint32_t viewCapacityInput, uint32_t *viewCountOutput, XrView *views) {
    auto fn = realSym<PFN_xrLocateViews>("xrLocateViews");
    if (!fn) return XR_ERROR_FUNCTION_UNSUPPORTED;
    XrResult r = fn(session, viewLocateInfo, viewState, viewCapacityInput, viewCountOutput, views);
    if (XR_SUCCEEDED(r) && views && viewCountOutput && *viewCountOutput > 0) {
        uint32_t n = std::min(viewCapacityInput, *viewCountOutput);
        if (n >= 2) {
            S.realEyeFov[0] = views[0].fov;
            S.realEyeFov[1] = views[1].fov;
            S.hasRealEyeFov = true;
        }
        float ws = S.wsLive.load();
        float fs = S.fovScale.load();
        float hOfs = (viewLocateInfo && isStaticSpace(viewLocateInfo->space)) ? S.hoLive.load() : 0.f;
        if (viewLocateInfo) rememberScale(viewLocateInfo->displayTime, ws, S.hoLive.load());
        bool doWs = fabsf(ws - 1.f) > 0.0005f;
        bool doHo = fabsf(hOfs) > 0.0005f;
        bool doFs = (n >= 2) && (fabsf(fs - 1.f) > 0.005f);
        if (doWs || doFs || doHo) {
            float inv = 1.f / ws;
            if (doFs) {
                int fovMode = (S.videoFlags.load() >> 6) & 3; // 0=Game Wide, 1=Real SteamVR Crop, 2=Smooth Panini
                float fClamp = std::max(0.50f, std::min(fovMode == 1 ? 1.00f : 1.50f, fs));
                S.lastFovScale = fClamp;
                if (fovMode == 2) {
                    S.lastFovAx0 = std::max({fabsf(S.realEyeFov[0].angleLeft), fabsf(S.realEyeFov[0].angleRight),
                                             fabsf(S.realEyeFov[1].angleLeft), fabsf(S.realEyeFov[1].angleRight), 0.1f});
                    S.lastFovAy0 = std::max({fabsf(S.realEyeFov[0].angleUp),   fabsf(S.realEyeFov[0].angleDown),
                                             fabsf(S.realEyeFov[1].angleUp),   fabsf(S.realEyeFov[1].angleDown),  0.1f});
                    S.lastFovC = shimFovMiddle(S.lastFovAx0, fClamp);
                    computeShimFovAxis(S.lastFovAx0, fClamp, 1.65f, S.lastFovC, S.lastFovKx, S.lastFovPx);
                    computeShimFovAxis(S.lastFovAy0, fClamp, 2.00f, S.lastFovC, S.lastFovKy, S.lastFovPy);
                    for (int e = 0; e < 2; e++) {
                        S.lastGameFov[e].angleLeft  = evalShimFovAngle(S.realEyeFov[e].angleLeft,  S.lastFovAx0, S.lastFovKx, S.lastFovPx, S.lastFovC);
                        S.lastGameFov[e].angleRight = evalShimFovAngle(S.realEyeFov[e].angleRight, S.lastFovAx0, S.lastFovKx, S.lastFovPx, S.lastFovC);
                        S.lastGameFov[e].angleUp    = evalShimFovAngle(S.realEyeFov[e].angleUp,    S.lastFovAy0, S.lastFovKy, S.lastFovPy, S.lastFovC);
                        S.lastGameFov[e].angleDown  = evalShimFovAngle(S.realEyeFov[e].angleDown,  S.lastFovAy0, S.lastFovKy, S.lastFovPy, S.lastFovC);
                    }
                } else {
                    for (int e = 0; e < 2; e++) {
                        S.lastGameFov[e].angleLeft  = scaleShimRectilinearFov(S.realEyeFov[e].angleLeft,  fClamp);
                        S.lastGameFov[e].angleRight = scaleShimRectilinearFov(S.realEyeFov[e].angleRight, fClamp);
                        S.lastGameFov[e].angleUp    = scaleShimRectilinearFov(S.realEyeFov[e].angleUp,    fClamp);
                        S.lastGameFov[e].angleDown  = scaleShimRectilinearFov(S.realEyeFov[e].angleDown,  fClamp);
                    }
                }
            }
            for (uint32_t i = 0; i < n; i++) {
                if (doWs || doHo) {
                    views[i].pose.position.x *= inv;
                    views[i].pose.position.y = views[i].pose.position.y * inv + hOfs;
                    views[i].pose.position.z *= inv;
                }
                if (doFs && i < 2) {
                    views[i].fov = S.lastGameFov[i];
                }
            }
        }
    }
    return r;
}

SHIM_EXPORT XrResult XRAPI_CALL xrCreateReferenceSpace(XrSession session, const XrReferenceSpaceCreateInfo *info, XrSpace *space);

SHIM_EXPORT XrResult XRAPI_CALL xrGetInstanceProcAddr(XrInstance instance, const char *name, PFN_xrVoidFunction *function) {
    if (name && function) {
        if (!strcmp(name, "xrEnumerateInstanceExtensionProperties")) { *function = (PFN_xrVoidFunction) xrEnumerateInstanceExtensionProperties; return XR_SUCCESS; }
        if (!strcmp(name, "xrInitializeLoaderKHR")) { *function = (PFN_xrVoidFunction) xrInitializeLoaderKHR; return XR_SUCCESS; }
        if (!strcmp(name, "xrCreateInstance")) { *function = (PFN_xrVoidFunction) xrCreateInstance; return XR_SUCCESS; }
        if (!strcmp(name, "xrDestroyInstance")) { *function = (PFN_xrVoidFunction) xrDestroyInstance; return XR_SUCCESS; }
        if (!strcmp(name, "xrCreateSession")) { *function = (PFN_xrVoidFunction) xrCreateSession; return XR_SUCCESS; }
        if (!strcmp(name, "xrDestroySession")) { *function = (PFN_xrVoidFunction) xrDestroySession; return XR_SUCCESS; }
        if (!strcmp(name, "xrCreateSwapchain")) { *function = (PFN_xrVoidFunction) xrCreateSwapchain; return XR_SUCCESS; }
        if (!strcmp(name, "xrDestroySwapchain")) { *function = (PFN_xrVoidFunction) xrDestroySwapchain; return XR_SUCCESS; }
        if (!strcmp(name, "xrEnumerateSwapchainImages")) { *function = (PFN_xrVoidFunction) xrEnumerateSwapchainImages; return XR_SUCCESS; }
        if (!strcmp(name, "xrAcquireSwapchainImage")) { *function = (PFN_xrVoidFunction) xrAcquireSwapchainImage; return XR_SUCCESS; }
        if (!strcmp(name, "xrReleaseSwapchainImage")) { *function = (PFN_xrVoidFunction) xrReleaseSwapchainImage; return XR_SUCCESS; }
        if (!strcmp(name, "xrPollEvent")) { *function = (PFN_xrVoidFunction) xrPollEvent; return XR_SUCCESS; }
        if (!strcmp(name, "xrCreateAction")) { *function = (PFN_xrVoidFunction) xrCreateAction; return XR_SUCCESS; }
        if (!strcmp(name, "xrSuggestInteractionProfileBindings")) { *function = (PFN_xrVoidFunction) xrSuggestInteractionProfileBindings; return XR_SUCCESS; }
        if (!strcmp(name, "xrAttachSessionActionSets")) { *function = (PFN_xrVoidFunction) xrAttachSessionActionSets; return XR_SUCCESS; }
        if (!strcmp(name, "xrCreateActionSpace")) { *function = (PFN_xrVoidFunction) xrCreateActionSpace; return XR_SUCCESS; }
        if (!strcmp(name, "xrCreateReferenceSpace")) { *function = (PFN_xrVoidFunction) xrCreateReferenceSpace; return XR_SUCCESS; }
        if (!strcmp(name, "xrDestroySpace")) { *function = (PFN_xrVoidFunction) xrDestroySpace; return XR_SUCCESS; }
        if (!strcmp(name, "xrSyncActions")) { *function = (PFN_xrVoidFunction) xrSyncActions; return XR_SUCCESS; }
        if (!strcmp(name, "xrGetActionStateBoolean")) { *function = (PFN_xrVoidFunction) xrGetActionStateBoolean; return XR_SUCCESS; }
        if (!strcmp(name, "xrGetActionStateFloat")) { *function = (PFN_xrVoidFunction) xrGetActionStateFloat; return XR_SUCCESS; }
        if (!strcmp(name, "xrGetActionStateVector2f")) { *function = (PFN_xrVoidFunction) xrGetActionStateVector2f; return XR_SUCCESS; }
        if (!strcmp(name, "xrGetActionStatePose")) { *function = (PFN_xrVoidFunction) xrGetActionStatePose; return XR_SUCCESS; }
        if (!strcmp(name, "xrGetCurrentInteractionProfile")) { *function = (PFN_xrVoidFunction) xrGetCurrentInteractionProfile; return XR_SUCCESS; }
        if (!strcmp(name, "xrEnumerateBoundSourcesForAction")) { *function = (PFN_xrVoidFunction) xrEnumerateBoundSourcesForAction; return XR_SUCCESS; }
        if (!strcmp(name, "xrEnumerateViewConfigurationViews")) { *function = (PFN_xrVoidFunction) xrEnumerateViewConfigurationViews; return XR_SUCCESS; }
        if (!strcmp(name, "xrLocateSpace")) { *function = (PFN_xrVoidFunction) xrLocateSpace; return XR_SUCCESS; }
        if (!strcmp(name, "xrLocateSpaces")) { *function = (PFN_xrVoidFunction) xrLocateSpaces; return XR_SUCCESS; }
        if (!strcmp(name, "xrLocateViews")) { *function = (PFN_xrVoidFunction) xrLocateViews; return XR_SUCCESS; }
        if (!strcmp(name, "xrBeginSession")) { *function = (PFN_xrVoidFunction) xrBeginSession; return XR_SUCCESS; }
        if (!strcmp(name, "xrWaitFrame")) { *function = (PFN_xrVoidFunction) xrWaitFrame; return XR_SUCCESS; }
        if (!strcmp(name, "xrEndFrame")) { *function = (PFN_xrVoidFunction) xrEndFrame; return XR_SUCCESS; }
        if (!strcmp(name, "xrLocateHandJointsEXT")) { *function = (PFN_xrVoidFunction) shim_xrLocateHandJointsEXT; return XR_SUCCESS; }
    }
    auto fn = realSym<PFN_xrGetInstanceProcAddr>("xrGetInstanceProcAddr");
    return fn ? fn(instance, name, function) : XR_ERROR_FUNCTION_UNSUPPORTED;
}

#ifdef METULAS_RUNTIME
SHIM_EXPORT XrResult XRAPI_CALL xrNegotiateLoaderRuntimeInterface(const XrNegotiateLoaderInfo *info, XrNegotiateRuntimeRequest *req) {
    auto fn = realSym<PFN_xrNegotiateLoaderRuntimeInterface>("xrNegotiateLoaderRuntimeInterface");
    if (!fn) return XR_ERROR_INITIALIZATION_FAILED;
    const AsMetulas me;
    XrResult r = fn(info, req);
    if (XR_SUCCEEDED(r)) { gRealAsk = req->getInstanceProcAddr; req->getInstanceProcAddr = xrGetInstanceProcAddr; }
    return r;
}
#endif

// ---- Pass-through trampolines for all remaining OpenXR 1.0 core symbols ----
#define FWD1(n, T1) SHIM_EXPORT XrResult XRAPI_CALL n(T1 a) { auto f = realSym<PFN_##n>(#n); return f ? f(a) : XR_ERROR_FUNCTION_UNSUPPORTED; }
#define FWD2(n, T1, T2) SHIM_EXPORT XrResult XRAPI_CALL n(T1 a, T2 b) { auto f = realSym<PFN_##n>(#n); return f ? f(a,b) : XR_ERROR_FUNCTION_UNSUPPORTED; }
#define FWD3(n, T1, T2, T3) SHIM_EXPORT XrResult XRAPI_CALL n(T1 a, T2 b, T3 c) { auto f = realSym<PFN_##n>(#n); return f ? f(a,b,c) : XR_ERROR_FUNCTION_UNSUPPORTED; }
#define FWD4(n, T1, T2, T3, T4) SHIM_EXPORT XrResult XRAPI_CALL n(T1 a, T2 b, T3 c, T4 d) { auto f = realSym<PFN_##n>(#n); return f ? f(a,b,c,d) : XR_ERROR_FUNCTION_UNSUPPORTED; }
#define FWD5(n, T1, T2, T3, T4, T5) SHIM_EXPORT XrResult XRAPI_CALL n(T1 a, T2 b, T3 c, T4 d, T5 e) { auto f = realSym<PFN_##n>(#n); return f ? f(a,b,c,d,e) : XR_ERROR_FUNCTION_UNSUPPORTED; }
#define FWD6(n, T1, T2, T3, T4, T5, T6) SHIM_EXPORT XrResult XRAPI_CALL n(T1 a, T2 b, T3 c, T4 d, T5 e, T6 g) { auto f = realSym<PFN_##n>(#n); return f ? f(a,b,c,d,e,g) : XR_ERROR_FUNCTION_UNSUPPORTED; }

FWD3(xrApplyHapticFeedback, XrSession, const XrHapticActionInfo*, const XrHapticBaseHeader*)
FWD2(xrBeginFrame, XrSession, const XrFrameBeginInfo*)
/** Here the headset decides whether hands may take over from the controllers: it looks for the permission in the package that it noted at xrCreateSession. */
SHIM_EXPORT XrResult XRAPI_CALL xrBeginSession(XrSession session, const XrSessionBeginInfo *info) {
    auto fn = realSym<PFN_xrBeginSession>("xrBeginSession");
    if (!fn) return XR_ERROR_FUNCTION_UNSUPPORTED;
    const AsMetulas me;
    return fn(session, info);
}
FWD3(xrCreateActionSet, XrInstance, const XrActionSetCreateInfo*, XrActionSet*)
SHIM_EXPORT XrResult XRAPI_CALL xrCreateReferenceSpace(XrSession session, const XrReferenceSpaceCreateInfo *info, XrSpace *space) {
    auto fn = realSym<PFN_xrCreateReferenceSpace>("xrCreateReferenceSpace");
    if (!fn) return XR_ERROR_FUNCTION_UNSUPPORTED;
    XrResult r = fn(session, info, space);
    if (XR_SUCCEEDED(r) && info && space) {
        std::lock_guard<std::mutex> lk(gSpaceMtx);
        gRefSpaces[(uint64_t) *space] = info->referenceSpaceType;
    }
    return r;
}
FWD1(xrDestroyAction, XrAction)
FWD1(xrDestroyActionSet, XrActionSet)
FWD1(xrEndSession, XrSession)
FWD3(xrEnumerateApiLayerProperties, uint32_t, uint32_t*, XrApiLayerProperties*)
FWD6(xrEnumerateEnvironmentBlendModes, XrInstance, XrSystemId, XrViewConfigurationType, uint32_t, uint32_t*, XrEnvironmentBlendMode*)
SHIM_EXPORT XrResult XRAPI_CALL xrEnumerateInstanceExtensionProperties(const char *layer, uint32_t cap, uint32_t *n, XrExtensionProperties *p) {
    inFront();
    auto fn = realSym<PFN_xrEnumerateInstanceExtensionProperties>("xrEnumerateInstanceExtensionProperties");
    if (!fn) return XR_ERROR_RUNTIME_FAILURE;
    const AsMetulas me;             // the runtime makes the list once
    return fn(layer, cap, n, p);
}
FWD4(xrEnumerateReferenceSpaces, XrSession, uint32_t, uint32_t*, XrReferenceSpaceType*)
FWD4(xrEnumerateSwapchainFormats, XrSession, uint32_t, uint32_t*, int64_t*)
FWD5(xrEnumerateViewConfigurations, XrInstance, XrSystemId, uint32_t, uint32_t*, XrViewConfigurationType*)
FWD5(xrGetInputSourceLocalizedName, XrSession, const XrInputSourceLocalizedNameGetInfo*, uint32_t, uint32_t*, char*)
FWD2(xrGetInstanceProperties, XrInstance, XrInstanceProperties*)
FWD3(xrGetReferenceSpaceBoundsRect, XrSession, XrReferenceSpaceType, XrExtent2Df*)
FWD3(xrGetSystem, XrInstance, const XrSystemGetInfo*, XrSystemId*)
FWD3(xrGetSystemProperties, XrInstance, XrSystemId, XrSystemProperties*)
FWD4(xrGetViewConfigurationProperties, XrInstance, XrSystemId, XrViewConfigurationType, XrViewConfigurationProperties*)
FWD5(xrPathToString, XrInstance, XrPath, uint32_t, uint32_t*, char*)
SHIM_EXPORT XrResult XRAPI_CALL xrRequestExitSession(XrSession a) {
    auto f = realSym<PFN_xrRequestExitSession>("xrRequestExitSession");
    if (a == S.sess) S.leaving.store(true);
    return f ? f(a) : XR_ERROR_FUNCTION_UNSUPPORTED;
}
FWD3(xrResultToString, XrInstance, XrResult, char*)
FWD2(xrStopHapticFeedback, XrSession, const XrHapticActionInfo*)
FWD3(xrStringToPath, XrInstance, const char*, XrPath*)
FWD3(xrStructureTypeToString, XrInstance, XrStructureType, char*)
FWD2(xrWaitSwapchainImage, XrSwapchain, const XrSwapchainImageWaitInfo*)

} // extern "C"
