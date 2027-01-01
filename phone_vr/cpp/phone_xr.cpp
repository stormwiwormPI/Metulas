// libmetulas_xr.so: an OpenXR runtime for phones. A VR game loads it (through the runtime broker of the Metulas VR helper app, or because it was
// patched into the game) and then sees a headset with two Touch controllers. Behind that are the phone's screen, its motion sensor, the buttons that
// GameView puts on the screen, and a gamepad if there is one.
#include <android/log.h>
#include <android/native_window_jni.h>
#include <android/sensor.h>
#include <jni.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl32.h>
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_android.h>

#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES
#define XR_USE_GRAPHICS_API_VULKAN
#define XR_USE_TIMESPEC
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <openxr/openxr_loader_negotiation.h>
#include <openxr/openxr_reflection.h>

#include "compose.h"
#include "compose_spv.h"
#include "gameview_dex.h"
#include "menu_link.h"

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "MetulasVR", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "MetulasVR", __VA_ARGS__)
#define EXPORT extern "C" __attribute__((visibility("default")))
#define API extern "C" __attribute__((visibility("hidden"))) XrResult XRAPI_PTR

static int64_t nowNs() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000LL + t.tv_nsec; }
static float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
static Q4 qnorm(Q4 q) { float l = sqrtf(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w); return l > 1e-9f ? Q4{q.x / l, q.y / l, q.z / l, q.w / l} : Q4{0, 0, 0, 1}; }
static Pose toPose(const XrPosef &p) { return {{p.position.x, p.position.y, p.position.z}, qnorm({p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w})}; }
static XrPosef toXr(const Pose &p) { return {{p.q.x, p.q.y, p.q.z, p.q.w}, {p.p.x, p.p.y, p.p.z}}; }

// ---------------------------------------------------------------- what the person does with the phone (GameView writes it, the game reads it)

enum { B_A = 1, B_B = 2, B_X = 4, B_Y = 8, B_MENU = 16, B_LS = 32, B_RS = 64 };
struct Input {
    std::mutex mx;
    float trig[2]{}, grip[2]{}, stick[2][2]{};
    int buttons = 0;
    float yaw = 0, pitch = 0;                       // looking around with a finger
    bool gyro = true, sensorOk = false, zeroed = false;
    Q4 sensor{0, 0, 0, 1};
    V3 spin{0, 0, 0};                               // how fast the phone turns, from the last two readings
    int64_t sensorAt = 0;
    float yaw0 = 0;
    int rot = 1;                                    // Surface.ROTATION_*
    bool pointing = false;                          // a finger on the picture: the right hand points there
    float px = 0, py = 0;                           // -1..1, up is plus
    bool pad = false;                               // a gamepad is in use
    float reach[2][3]{};                            // hands moved with a finger: right, up, forward (metres)
    float turn[2][2]{};                             // and turned: left/right, up/down
    float height = 1.6f;
    Optics lens;
    float hz = 60;
    int w = 0, h = 0;                               // the screen in pixels
} gIn;

static const Q4 Q_WORLD = {-.70710678f, 0, 0, .70710678f};
static Q4 sensorToXr(Q4 s, int rot) {              // the phone's own axes to a view through its screen, held sideways
    const float a = rot == 1 ? -1.5707963f : rot == 3 ? 1.5707963f : rot == 2 ? 3.1415927f : 0.f;
    return qmul(Q_WORLD, qmul(s, qaxis(v3(0, 0, 1), a)));
}
static float yawOf(Q4 q) { V3 f = qrot(q, v3(0, 0, -1)); return atan2f(-f.x, -f.z); }

/** Where the head is at a moment (gIn.mx held). */
static Pose headAt(int64_t t) {
    const Q4 pitch = qaxis(v3(1, 0, 0), gIn.pitch);
    Pose h;
    if (!(gIn.gyro || gIn.lens.on) || !gIn.sensorOk) h.q = qmul(qaxis(v3(0, 1, 0), gIn.yaw), pitch);
    else {
        Q4 s = gIn.sensor;
        const float dt = clampf((t - gIn.sensorAt) * 1e-9f, 0.f, .05f), l = len(gIn.spin);
        if (l > .02f) s = qmul(s, qaxis(mul(gIn.spin, 1.f / l), l * dt));
        h.q = qmul(qaxis(v3(0, 1, 0), gIn.yaw - gIn.yaw0), sensorToXr(s, gIn.rot));
        if (fabsf(gIn.pitch) > 1e-4f) h.q = qmul(h.q, pitch);
    }
    h.q = qnorm(h.q);
    const V3 eyes = qrot(h.q, v3(0, .075f, -.08f));     // eyes sit in front of the neck
    h.p = add(v3(0, gIn.height - .075f, .08f), eyes);
    return h;
}
static void halfView(float &tx, float &ty) {            // tangent of half of what one eye sees
    const float w = std::max(gIn.w, 16), h = std::max(gIn.h, 9);
    if (gIn.lens.on) { ty = tanf(gIn.lens.eyeFov); tx = ty * (w * .5f / h); }
    else { ty = .64f; tx = ty * (w / h); if (tx > 1.45f) { ty *= 1.45f / tx; tx = 1.45f; } }
}
static float halfIpd() { return gIn.lens.on ? clampf(gIn.lens.ipdMm * .0005f, .025f, .038f) : 0.f; }

/** The pointing pose of a hand (0 left, 1 right). The hands hang in front of the body and point at what you look at. */
static Pose aimAt(int hand, const Pose &head) {
    static Pose last[2]; static int64_t at[2]; static float k[2];
    const float side = hand ? 1.f : -1.f;
    const float yaw = yawOf(head.q); const V3 f = qrot(head.q, v3(0, 0, -1));
    const float pitch = asinf(clampf(f.y, -1.f, 1.f));
    const Q4 body = qmul(qaxis(v3(0, 1, 0), yaw), qaxis(v3(1, 0, 0), pitch * .6f));
    Pose a;
    a.p = add(head.p, qrot(body, v3(side * .19f + gIn.reach[hand][0], -.27f + gIn.reach[hand][1], -.36f - gIn.reach[hand][2])));
    V3 target = add(head.p, mul(f, 3.f));
    const bool point = hand == 1 && gIn.pointing;
    if (point) {
        float tx, ty; halfView(tx, ty);
        const V3 d = norm(qrot(head.q, v3(gIn.px * tx, gIn.py * ty, -1.f)));
        target = add(head.p, mul(d, 2.2f));
        a.p = add(head.p, mul(d, -.12f));      // right behind the eye: out of sight, and the ray meets exactly what the finger covers, near or far
    }
    const V3 d = norm(sub(target, a.p));
    a.q = qmul(qaxis(v3(0, 1, 0), atan2f(-d.x, -d.z)), qaxis(v3(1, 0, 0), asinf(clampf(d.y, -1.f, 1.f))));
    if (!point) a.q = qmul(qmul(qaxis(v3(0, 1, 0), gIn.turn[hand][0]), a.q), qaxis(v3(1, 0, 0), gIn.turn[hand][1]));
    // a hand glides back from where a finger called it instead of jumping
    const int64_t t = nowNs(); const float dt = clampf((t - at[hand]) * 1e-9f, 0.f, .1f); at[hand] = t;
    k[hand] = point ? 1.f : std::max(0.f, k[hand] - dt * 5.f);
    if (!point && k[hand] > 0.f) { const float s = k[hand] * k[hand] * (3.f - 2.f * k[hand]); a.p = add(mul(a.p, 1.f - s), mul(last[hand].p, s)); a.q = qnlerp(a.q, last[hand].q, s); }
    else if (point) last[hand] = a;
    return a;
}
/** A Touch controller's grip, from its pointing pose (Valve's and Meta's models agree on 60 degrees between them). */
static Pose gripOf(int hand, const Pose &aim) { return pmul(aim, Pose{{hand ? -.0097f : .0097f, -.031f, .0746f}, qaxis(v3(1, 0, 0), 1.0471976f)}); }

// ---------------------------------------------------------------- objects

struct Session; struct ActionSet;
struct Instance { XrVersion api = XR_API_VERSION_1_0; std::set<std::string> ext; std::string app; } *gInst = nullptr;
static JavaVM *gVm = nullptr;
static jobject gActivity = nullptr, gView = nullptr;
static jclass gViewCls = nullptr;
static jmethodID gStart = nullptr, gBuzz = nullptr, gShown = nullptr, gEnded = nullptr, gMenuShown = nullptr;
static MenuLink *gMenu = nullptr;                   // the Metulas menu that can open over the game (libmetulas_menu.so)
static std::recursive_mutex gMx;
static std::deque<XrEventDataBuffer> gEvents;

struct Space { int kind; XrPath sub = 0; struct Action *act = nullptr; Pose off; };      // kind: XrReferenceSpaceType, or 0 for an action
struct Swap { bool vk = false; int64_t fmt = 0; uint32_t w = 0, h = 0, layers = 1, mips = 1; bool depth = false, linear = false; std::vector<GLuint> gl; std::vector<VkImage> img; std::vector<VkDeviceMemory> mem;
    std::vector<std::vector<VkImageView>> view; std::deque<uint32_t> held; uint32_t next = 0; int shown = -1; };
struct Action { ActionSet *set; std::string name; XrActionType type; std::vector<XrPath> subs; std::map<XrPath, std::vector<XrPath>> binds;       // profile -> paths
    struct St { float x = 0, y = 0; bool on = false, changed = false; XrTime at = 0; } st[3]; };                      // left, right, either
struct ActionSet { std::string name; uint32_t prio; std::vector<Action *> acts; bool attached = false; };

struct Session {
    bool vk = false, running = false, ended = false;
    XrSessionState state = XR_SESSION_STATE_UNKNOWN;
    EGLDisplay dpy = EGL_NO_DISPLAY; EGLContext appCtx = EGL_NO_CONTEXT;
    VkInstance vi = VK_NULL_HANDLE; VkPhysicalDevice vp = VK_NULL_HANDLE; VkDevice vd = VK_NULL_HANDLE; uint32_t qf = 0, qi = 0; VkQueue vq = VK_NULL_HANDLE;
    std::vector<ActionSet *> sets; XrPath profile = 0;
    int64_t wake = 0; bool waited = false, begun = false; uint64_t frames = 0;
    std::condition_variable_any cv;
} *gSes = nullptr;

static ANativeWindow *gWin = nullptr;           // the screen, from GameView
static std::atomic<int> gWinRev{0};
static bool gPaused = false;

static std::vector<std::string> gPaths{""};
static std::map<std::string, XrPath> gPathMap;
static XrPath path(const std::string &s) { auto i = gPathMap.find(s); if (i != gPathMap.end()) return i->second; gPaths.push_back(s); return gPathMap[s] = gPaths.size() - 1; }
static const std::string &str(XrPath p) { return gPaths[p < gPaths.size() ? p : 0]; }

template<class T> static const T *chained(const void *next, XrStructureType t) {
    for (auto *b = (const XrBaseInStructure *) next; b; b = b->next) if (b->type == t) return (const T *) b;
    return nullptr;
}
template<class T, class F> static XrResult list(uint32_t cap, uint32_t *n, T *out, uint32_t have, F fill) {
    if (!n) return XR_ERROR_VALIDATION_FAILURE;
    *n = have;
    if (!cap) return XR_SUCCESS;
    if (cap < have) return XR_ERROR_SIZE_INSUFFICIENT;
    for (uint32_t i = 0; i < have; i++) fill(out[i], i);
    return XR_SUCCESS;
}
static XrResult text(uint32_t cap, uint32_t *n, char *out, const std::string &s) {
    *n = s.size() + 1;
    if (!cap) return XR_SUCCESS;
    if (cap < s.size() + 1) return XR_ERROR_SIZE_INSUFFICIENT;
    memcpy(out, s.c_str(), s.size() + 1);
    return XR_SUCCESS;
}
template<class T> static void event(const T &e) { XrEventDataBuffer b{XR_TYPE_EVENT_DATA_BUFFER}; memcpy(&b, &e, sizeof e); gEvents.push_back(b); }
static void go(XrSessionState s) {
    if (!gSes || gSes->state == s) return;
    gSes->state = s;
    XrEventDataSessionStateChanged e{XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED};
    e.session = (XrSession) gSes; e.state = s; e.time = nowNs();
    event(e);
    LOGI("session state %d", s);
}
/** Walks the session to where it belongs now: the game in front and its screen there, or not. */
static void steer() {
    if (!gSes || gSes->ended) return;
    const bool can = gWin && !gPaused, under = gWin && gPaused;            // under: something lies over the game, which stays on the screen
    if (!gSes->running) { if (can && gSes->state != XR_SESSION_STATE_READY && gSes->state != XR_SESSION_STATE_STOPPING) go(XR_SESSION_STATE_READY); return; }
    if (gSes->state == XR_SESSION_STATE_STOPPING) { gSes->cv.notify_all(); return; }          // the game has to end the session first, also when it is already in front again
    if (can) {
        if (gSes->frames < 1) return;
        if (gSes->state == XR_SESSION_STATE_READY) go(XR_SESSION_STATE_SYNCHRONIZED);
        if (gSes->state == XR_SESSION_STATE_SYNCHRONIZED) go(XR_SESSION_STATE_VISIBLE);
        if (gSes->state == XR_SESSION_STATE_VISIBLE) go(XR_SESSION_STATE_FOCUSED);
    } else {
        if (gSes->state == XR_SESSION_STATE_FOCUSED) go(XR_SESSION_STATE_VISIBLE);
        if (under) { gSes->cv.notify_all(); return; }
        if (gSes->state == XR_SESSION_STATE_VISIBLE) go(XR_SESSION_STATE_SYNCHRONIZED);
        if (gSes->state == XR_SESSION_STATE_SYNCHRONIZED || gSes->state == XR_SESSION_STATE_READY) go(XR_SESSION_STATE_STOPPING);
    }
    gSes->cv.notify_all();
}

struct Env { JNIEnv *e = nullptr; bool mine = false; Env() { if (gVm && gVm->GetEnv((void **) &e, JNI_VERSION_1_6) != JNI_OK) { mine = gVm->AttachCurrentThread(&e, nullptr) == JNI_OK; } }
    ~Env() { if (mine) gVm->DetachCurrentThread(); } bool bad() { if (e->ExceptionCheck()) { e->ExceptionDescribe(); e->ExceptionClear(); return true; } return false; } };

#include "java_side.h"
#include "screen.h"

// ---------------------------------------------------------------- instance

static const struct { const char *n; uint32_t v; } EXT[] = {
    {XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME, 3}, {XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME, 8}, {XR_KHR_VULKAN_ENABLE_EXTENSION_NAME, 8}, {XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME, 2},
    {XR_KHR_ANDROID_THREAD_SETTINGS_EXTENSION_NAME, 6}, {XR_KHR_CONVERT_TIMESPEC_TIME_EXTENSION_NAME, 1}, {XR_KHR_COMPOSITION_LAYER_DEPTH_EXTENSION_NAME, 6},
    {XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME, 4}, {XR_KHR_COMPOSITION_LAYER_EQUIRECT2_EXTENSION_NAME, 1}, {XR_KHR_COMPOSITION_LAYER_COLOR_SCALE_BIAS_EXTENSION_NAME, 5},
    {XR_KHR_SWAPCHAIN_USAGE_INPUT_ATTACHMENT_BIT_EXTENSION_NAME, 3}, {XR_KHR_VISIBILITY_MASK_EXTENSION_NAME, 2}, {XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME, 4},
    {XR_EXT_LOCAL_FLOOR_EXTENSION_NAME, 1}, {XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME, 1}, {XR_FB_COLOR_SPACE_EXTENSION_NAME, 3}, {XR_FB_SWAPCHAIN_UPDATE_STATE_EXTENSION_NAME, 3},
    {XR_FB_FOVEATION_EXTENSION_NAME, 1}, {XR_FB_FOVEATION_CONFIGURATION_EXTENSION_NAME, 1}, {XR_FB_COMPOSITION_LAYER_IMAGE_LAYOUT_EXTENSION_NAME, 1}, {XR_FB_COMPOSITION_LAYER_ALPHA_BLEND_EXTENSION_NAME, 3},
    {XR_OCULUS_ANDROID_SESSION_STATE_ENABLE_EXTENSION_NAME, 1}};

API xrEnumerateInstanceExtensionProperties_(const char *layer, uint32_t cap, uint32_t *n, XrExtensionProperties *out) {
    if (layer) return XR_ERROR_API_LAYER_NOT_PRESENT;
    return list(cap, n, out, sizeof EXT / sizeof *EXT, [](XrExtensionProperties &p, uint32_t i) { strcpy(p.extensionName, EXT[i].n); p.extensionVersion = EXT[i].v; });
}
API xrEnumerateApiLayerProperties_(uint32_t, uint32_t *n, XrApiLayerProperties *) { *n = 0; return XR_SUCCESS; }

API xrCreateInstance_(const XrInstanceCreateInfo *ci, XrInstance *out) {
    std::lock_guard<std::recursive_mutex> lk(gMx);
    if (gInst) return XR_ERROR_LIMIT_REACHED;
    if (XR_VERSION_MAJOR(ci->applicationInfo.apiVersion) != 1) return XR_ERROR_API_VERSION_UNSUPPORTED;
    for (uint32_t i = 0; i < ci->enabledExtensionCount; i++) {
        bool known = false;
        for (auto &e : EXT) known |= !strcmp(e.n, ci->enabledExtensionNames[i]);
        known |= !strcmp("XR_KHR_loader_init", ci->enabledExtensionNames[i]) || !strcmp("XR_KHR_loader_init_android", ci->enabledExtensionNames[i]);
        if (!known) { LOGE("the game needs %s", ci->enabledExtensionNames[i]); return XR_ERROR_EXTENSION_NOT_PRESENT; }
    }
    auto *a = chained<XrInstanceCreateInfoAndroidKHR>(ci->next, XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR);
    if (a) { gVm = (JavaVM *) a->applicationVM; }
    if (!gVm || (!a && !gActivity)) { LOGE("no activity in xrCreateInstance"); return XR_ERROR_INITIALIZATION_FAILED; }
    gInst = new Instance();
    gInst->api = ci->applicationInfo.apiVersion;
    gInst->app = ci->applicationInfo.applicationName;
    for (uint32_t i = 0; i < ci->enabledExtensionCount; i++) gInst->ext.insert(ci->enabledExtensionNames[i]);
    LOGI("game \"%s\", engine \"%s\", OpenXR %d.%d", ci->applicationInfo.applicationName, ci->applicationInfo.engineName, (int) XR_VERSION_MAJOR(gInst->api), (int) XR_VERSION_MINOR(gInst->api));
    for (auto &e : gInst->ext) LOGI("  %s", e.c_str());
    startView(a ? (jobject) a->applicationActivity : gActivity);
    startSensor();
    *out = (XrInstance) gInst;
    return XR_SUCCESS;
}
API xrDestroyInstance_(XrInstance) {
    std::lock_guard<std::recursive_mutex> lk(gMx);
    delete gInst; gInst = nullptr;
    gEvents.clear();
    return XR_SUCCESS;
}
API xrGetInstanceProperties_(XrInstance, XrInstanceProperties *p) { p->runtimeVersion = XR_MAKE_VERSION(14, 0, 0); strcpy(p->runtimeName, "Metulas"); return XR_SUCCESS; }
API xrPollEvent_(XrInstance, XrEventDataBuffer *b) {
    std::lock_guard<std::recursive_mutex> lk(gMx);
    steer();
    if (gEvents.empty()) return XR_EVENT_UNAVAILABLE;
    *b = gEvents.front();
    gEvents.pop_front();
    return XR_SUCCESS;
}
#define NAME(e, v) case e: s = #e; break;
API xrResultToString_(XrInstance, XrResult v, char *b) { const char *s = nullptr; switch (v) { XR_LIST_ENUM_XrResult(NAME) default: break; } if (s) snprintf(b, XR_MAX_RESULT_STRING_SIZE, "%s", s); else snprintf(b, XR_MAX_RESULT_STRING_SIZE, "XR_UNKNOWN_%s_%d", v < 0 ? "FAILURE" : "SUCCESS", v); return XR_SUCCESS; }
API xrStructureTypeToString_(XrInstance, XrStructureType v, char *b) { const char *s = nullptr; switch (v) { XR_LIST_ENUM_XrStructureType(NAME) default: break; } if (s) snprintf(b, XR_MAX_STRUCTURE_NAME_SIZE, "%s", s); else snprintf(b, XR_MAX_STRUCTURE_NAME_SIZE, "XR_UNKNOWN_STRUCTURE_TYPE_%d", v); return XR_SUCCESS; }

API xrStringToPath_(XrInstance, const char *s, XrPath *p) { std::lock_guard<std::recursive_mutex> lk(gMx); if (!s || s[0] != '/') return XR_ERROR_PATH_FORMAT_INVALID; *p = path(s); return XR_SUCCESS; }
API xrPathToString_(XrInstance, XrPath p, uint32_t cap, uint32_t *n, char *b) { std::lock_guard<std::recursive_mutex> lk(gMx); if (!p || p >= gPaths.size()) return XR_ERROR_PATH_INVALID; return text(cap, n, b, gPaths[p]); }

// ---------------------------------------------------------------- system: a headset with two controllers

API xrGetSystem_(XrInstance, const XrSystemGetInfo *i, XrSystemId *id) { if (i->formFactor != XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY) return XR_ERROR_FORM_FACTOR_UNSUPPORTED; *id = 1; return XR_SUCCESS; }
API xrGetSystemProperties_(XrInstance, XrSystemId id, XrSystemProperties *p) {
    if (id != 1) return XR_ERROR_SYSTEM_INVALID;
    p->systemId = 1; p->vendorId = 0x2833;
    strcpy(p->systemName, "Oculus Quest2");         // the simplest headset games know: they choose their light graphics for it
    p->graphicsProperties = {4096, 4096, 16};
    p->trackingProperties = {XR_TRUE, XR_TRUE};
    for (auto *b = (XrBaseOutStructure *) p->next; b; b = b->next) {
        if (b->type == XR_TYPE_SYSTEM_COLOR_SPACE_PROPERTIES_FB) ((XrSystemColorSpacePropertiesFB *) b)->colorSpace = XR_COLOR_SPACE_REC709_FB;
        if (b->type == XR_TYPE_SYSTEM_HAND_TRACKING_PROPERTIES_EXT) ((XrSystemHandTrackingPropertiesEXT *) b)->supportsHandTracking = XR_FALSE;
    }
    return XR_SUCCESS;
}
API xrEnumerateEnvironmentBlendModes_(XrInstance, XrSystemId, XrViewConfigurationType, uint32_t cap, uint32_t *n, XrEnvironmentBlendMode *o) { return list(cap, n, o, 1, [](XrEnvironmentBlendMode &m, uint32_t) { m = XR_ENVIRONMENT_BLEND_MODE_OPAQUE; }); }
API xrEnumerateViewConfigurations_(XrInstance, XrSystemId, uint32_t cap, uint32_t *n, XrViewConfigurationType *o) { return list(cap, n, o, 1, [](XrViewConfigurationType &m, uint32_t) { m = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO; }); }
API xrGetViewConfigurationProperties_(XrInstance, XrSystemId, XrViewConfigurationType t, XrViewConfigurationProperties *p) { if (t != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO) return XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED; p->viewConfigurationType = t; p->fovMutable = XR_TRUE; return XR_SUCCESS; }
API xrEnumerateViewConfigurationViews_(XrInstance, XrSystemId, XrViewConfigurationType t, uint32_t cap, uint32_t *n, XrViewConfigurationView *o) {
    if (t != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO) return XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
    waitScreen();
    std::lock_guard<std::mutex> lk(gIn.mx);
    // both eyes are drawn either way, so the size stays modest: a phone has less to give than a headset
    float w = gIn.w ? gIn.w : 1600, h = gIn.h ? gIn.h : 720;
    if (gIn.lens.on) w *= .5f;
    const float most = gIn.lens.on ? 1100.f * 1100.f : 1400.f * 650.f, k = std::min(1.f, sqrtf(most / (w * h)));
    const uint32_t rw = ((uint32_t) (w * k) + 7) & ~7u, rh = ((uint32_t) (h * k) + 7) & ~7u;
    return list(cap, n, o, 2, [&](XrViewConfigurationView &v, uint32_t) { v.recommendedImageRectWidth = rw; v.recommendedImageRectHeight = rh; v.maxImageRectWidth = v.maxImageRectHeight = 4096; v.recommendedSwapchainSampleCount = 1; v.maxSwapchainSampleCount = 1; });
}

// ---------------------------------------------------------------- session

API xrCreateSession_(XrInstance, const XrSessionCreateInfo *ci, XrSession *out) {
    std::lock_guard<std::recursive_mutex> lk(gMx);
    if (gSes) return XR_ERROR_LIMIT_REACHED;
    auto *g = chained<XrGraphicsBindingOpenGLESAndroidKHR>(ci->next, XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR);
    auto *v = chained<XrGraphicsBindingVulkanKHR>(ci->next, XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR);
    if (!g && !v) return XR_ERROR_GRAPHICS_DEVICE_INVALID;
    auto *s = new Session();
    if (g) { s->dpy = g->display; s->appCtx = g->context; }
    else { s->vk = true; s->vi = v->instance; s->vp = v->physicalDevice; s->vd = v->device; s->qf = v->queueFamilyIndex; s->qi = v->queueIndex; vkGetDeviceQueue(s->vd, s->qf, s->qi, &s->vq); }
    gSes = s;
    if (!(s->vk ? vkStart() : glStart())) { gSes = nullptr; delete s; return XR_ERROR_RUNTIME_FAILURE; }
    LOGI("session with %s", s->vk ? "Vulkan" : "OpenGL ES");
    go(XR_SESSION_STATE_IDLE);
    steer();
    *out = (XrSession) s;
    return XR_SUCCESS;
}
API xrDestroySession_(XrSession) {
    std::lock_guard<std::recursive_mutex> lk(gMx);
    if (!gSes) return XR_ERROR_HANDLE_INVALID;
    gSes->vk ? vkStop() : glStop();
    for (auto *s : gSes->sets) s->attached = false;
    delete gSes; gSes = nullptr;
    return XR_SUCCESS;
}
API xrBeginSession_(XrSession, const XrSessionBeginInfo *) {
    std::lock_guard<std::recursive_mutex> lk(gMx);
    if (gSes->running) return XR_ERROR_SESSION_RUNNING;
    if (gSes->state != XR_SESSION_STATE_READY) return XR_ERROR_SESSION_NOT_READY;
    gSes->running = true; gSes->waited = gSes->begun = false; gSes->frames = 0;
    return XR_SUCCESS;
}
API xrEndSession_(XrSession) {
    std::lock_guard<std::recursive_mutex> lk(gMx);
    if (!gSes->running) return XR_ERROR_SESSION_NOT_RUNNING;
    if (gSes->state != XR_SESSION_STATE_STOPPING) return XR_ERROR_SESSION_NOT_STOPPING;
    gSes->running = false;
    go(XR_SESSION_STATE_IDLE);
    if (gSes->ended) go(XR_SESSION_STATE_EXITING);
    else steer();
    return XR_SUCCESS;
}
API xrRequestExitSession_(XrSession) {
    std::lock_guard<std::recursive_mutex> lk(gMx);
    if (!gSes->running) return XR_ERROR_SESSION_NOT_RUNNING;
    if (gSes->state == XR_SESSION_STATE_FOCUSED) go(XR_SESSION_STATE_VISIBLE);
    if (gSes->state == XR_SESSION_STATE_VISIBLE) go(XR_SESSION_STATE_SYNCHRONIZED);
    go(XR_SESSION_STATE_STOPPING);
    gSes->ended = true;
    callView(gEnded);
    return XR_SUCCESS;
}

// ---------------------------------------------------------------- places

static Pose spacePose(const Space *s, XrTime t, bool &ok) {
    std::lock_guard<std::mutex> lk(gIn.mx);
    ok = true;
    const Pose head = headAt(t);
    if (s->kind == 0) {
        XrPath sub = s->sub;
        if (!sub && s->act->subs.size() == 1) sub = s->act->subs[0];
        int hand = str(sub).find("left") != std::string::npos ? 0 : 1; bool grip = false, any = false;
        for (XrPath b : s->act->binds[gSes ? gSes->profile : 0]) {
            const std::string &n = str(b);
            const int h = n.find("/left/") != std::string::npos ? 0 : 1;
            if (sub && h != hand) continue;
            if (!sub && !any) hand = h;
            any = true; grip = n.find("/grip") != std::string::npos || n.find("/palm") != std::string::npos;
        }
        ok = any && gSes && gSes->state == XR_SESSION_STATE_FOCUSED;
        const Pose aim = aimAt(hand, head);
        return pmul(grip ? gripOf(hand, aim) : aim, s->off);
    }
    Pose b;
    if (s->kind == XR_REFERENCE_SPACE_TYPE_VIEW) b = head;
    else if (s->kind == XR_REFERENCE_SPACE_TYPE_LOCAL) b.p = v3(0, gIn.height, 0);
    return pmul(b, s->off);
}
API xrEnumerateReferenceSpaces_(XrSession, uint32_t cap, uint32_t *n, XrReferenceSpaceType *o) {
    static const XrReferenceSpaceType T[] = {XR_REFERENCE_SPACE_TYPE_VIEW, XR_REFERENCE_SPACE_TYPE_LOCAL, XR_REFERENCE_SPACE_TYPE_STAGE, XR_REFERENCE_SPACE_TYPE_LOCAL_FLOOR};
    const bool floor = gInst->ext.count(XR_EXT_LOCAL_FLOOR_EXTENSION_NAME) || gInst->api >= XR_API_VERSION_1_1;
    return list(cap, n, o, floor ? 4 : 3, [](XrReferenceSpaceType &t, uint32_t i) { t = T[i]; });
}
API xrCreateReferenceSpace_(XrSession, const XrReferenceSpaceCreateInfo *ci, XrSpace *out) {
    if (ci->referenceSpaceType != XR_REFERENCE_SPACE_TYPE_VIEW && ci->referenceSpaceType != XR_REFERENCE_SPACE_TYPE_LOCAL && ci->referenceSpaceType != XR_REFERENCE_SPACE_TYPE_STAGE && ci->referenceSpaceType != XR_REFERENCE_SPACE_TYPE_LOCAL_FLOOR) return XR_ERROR_REFERENCE_SPACE_UNSUPPORTED;
    auto *s = new Space{(int) ci->referenceSpaceType}; s->off = toPose(ci->poseInReferenceSpace);
    *out = (XrSpace) s;
    return XR_SUCCESS;
}
API xrGetReferenceSpaceBoundsRect_(XrSession, XrReferenceSpaceType t, XrExtent2Df *b) { if (t == XR_REFERENCE_SPACE_TYPE_STAGE) { *b = {2.5f, 2.5f}; return XR_SUCCESS; } *b = {0, 0}; return XR_SPACE_BOUNDS_UNAVAILABLE; }
API xrCreateActionSpace_(XrSession, const XrActionSpaceCreateInfo *ci, XrSpace *out) {
    auto *a = (Action *) ci->action;
    if (a->type != XR_ACTION_TYPE_POSE_INPUT) return XR_ERROR_ACTION_TYPE_MISMATCH;
    auto *s = new Space{0, ci->subactionPath, a}; s->off = toPose(ci->poseInActionSpace);
    *out = (XrSpace) s;
    return XR_SUCCESS;
}
API xrLocateSpace_(XrSpace a, XrSpace b, XrTime t, XrSpaceLocation *l) {
    std::lock_guard<std::recursive_mutex> lk(gMx);
    bool oa, ob;
    const auto *sa = (Space *) a, *sb = (Space *) b;
    const Pose ib = pinv(spacePose(sb, t, ob)), p = pmul(ib, spacePose(sa, t, oa));
    l->locationFlags = oa && ob ? XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_TRACKED_BIT | XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT : 0;
    l->pose = toXr(p);          // also while it does not count: some games look at it anyway, and hands at zero would lie on the floor and push the player off it
    if (auto *v = (XrSpaceVelocity *) chained<XrSpaceVelocity>(l->next, XR_TYPE_SPACE_VELOCITY)) {
        v->velocityFlags = oa && ob ? XR_SPACE_VELOCITY_LINEAR_VALID_BIT | XR_SPACE_VELOCITY_ANGULAR_VALID_BIT : 0;
        v->linearVelocity = v->angularVelocity = {0, 0, 0};
        if (oa && ob && sa->kind == 0) {        // what a throw needs: how fast the hand goes, from where it was at the last question
            static std::map<const Space *, std::pair<int64_t, std::pair<Pose, V3>>> was;
            auto &w = was[sa];
            const int64_t n = nowNs();
            const Pose now = spacePose(sa, n, oa);
            const float dt = (n - w.first) * 1e-9f;
            if (dt > .2f) w = {n, {now, v3(0, 0, 0)}};
            else if (dt > .004f) w = {n, {now, add(mul(w.second.second, .5f), mul(sub(now.p, w.second.first.p), .5f / dt))}};
            const V3 vel = qrot(ib.q, w.second.second);
            v->linearVelocity = {vel.x, vel.y, vel.z};
        }
    }
    return XR_SUCCESS;
}
API xrDestroySpace_(XrSpace s) { delete (Space *) s; return XR_SUCCESS; }

API xrLocateViews_(XrSession, const XrViewLocateInfo *i, XrViewState *st, uint32_t cap, uint32_t *n, XrView *v) {
    std::lock_guard<std::recursive_mutex> lk(gMx);
    if (i->viewConfigurationType != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO) return XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
    bool ok; const Pose ib = pinv(spacePose((Space *) i->space, i->displayTime, ok));
    st->viewStateFlags = ok ? XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_TRACKED_BIT | XR_VIEW_STATE_POSITION_TRACKED_BIT : 0;
    std::lock_guard<std::mutex> lk2(gIn.mx);
    const Pose head = headAt(i->displayTime);
    float tx, ty; halfView(tx, ty);
    const float hi = halfIpd();
    return list(cap, n, v, 2, [&](XrView &w, uint32_t e) { w.pose = toXr(pmul(ib, pmul(head, Pose{v3(e ? hi : -hi, 0, 0), {0, 0, 0, 1}}))); w.fov = {-atanf(tx), atanf(tx), atanf(ty), -atanf(ty)}; });
}

// ---------------------------------------------------------------- pictures

API xrEnumerateSwapchainFormats_(XrSession, uint32_t cap, uint32_t *n, int64_t *o) {
    static const int64_t GL[] = {GL_SRGB8_ALPHA8, GL_RGBA8, GL_RGBA16F, GL_RGB10_A2, GL_DEPTH24_STENCIL8, GL_DEPTH_COMPONENT24, GL_DEPTH_COMPONENT16, GL_DEPTH_COMPONENT32F, GL_DEPTH32F_STENCIL8};
    static const int64_t VK[] = {VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D16_UNORM, VK_FORMAT_D32_SFLOAT, VK_FORMAT_D32_SFLOAT_S8_UINT};
    if (gSes->vk) return list(cap, n, o, sizeof VK / 8, [](int64_t &f, uint32_t i) { f = VK[i]; });
    return list(cap, n, o, sizeof GL / 8, [](int64_t &f, uint32_t i) { f = GL[i]; });
}
API xrCreateSwapchain_(XrSession, const XrSwapchainCreateInfo *ci, XrSwapchain *out) {
    std::lock_guard<std::recursive_mutex> lk(gMx);
    if (ci->faceCount != 1) return XR_ERROR_FEATURE_UNSUPPORTED;
    auto *s = new Swap(); s->vk = gSes->vk; s->fmt = ci->format; s->w = ci->width; s->h = ci->height; s->layers = ci->arraySize; s->mips = std::max(1u, ci->mipCount);
    const int count = ci->createFlags & XR_SWAPCHAIN_CREATE_STATIC_IMAGE_BIT ? 1 : 3;
    if (!(s->vk ? vkImages(*s, ci, count) : glImages(*s, count))) { delete s; LOGE("no pictures of format %lld", (long long) ci->format); return XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED; }
    LOGI("swapchain %ux%u x%u format 0x%llx", s->w, s->h, s->layers, (long long) s->fmt);
    *out = (XrSwapchain) s;
    return XR_SUCCESS;
}
API xrDestroySwapchain_(XrSwapchain c) {
    std::lock_guard<std::recursive_mutex> lk(gMx);
    auto *s = (Swap *) c;
    if (gSes) s->vk ? vkFree(*s) : glFree(*s);
    delete s;
    return XR_SUCCESS;
}
API xrEnumerateSwapchainImages_(XrSwapchain c, uint32_t cap, uint32_t *n, XrSwapchainImageBaseHeader *o) {
    auto *s = (Swap *) c;
    const uint32_t have = s->vk ? s->img.size() : s->gl.size();
    *n = have;
    if (!cap) return XR_SUCCESS;
    if (cap < have) return XR_ERROR_SIZE_INSUFFICIENT;
    for (uint32_t i = 0; i < have; i++) if (s->vk) ((XrSwapchainImageVulkanKHR *) o)[i].image = s->img[i]; else ((XrSwapchainImageOpenGLESKHR *) o)[i].image = s->gl[i];
    return XR_SUCCESS;
}
API xrAcquireSwapchainImage_(XrSwapchain c, const XrSwapchainImageAcquireInfo *, uint32_t *i) {
    std::lock_guard<std::recursive_mutex> lk(gMx);
    auto *s = (Swap *) c; const uint32_t have = s->vk ? s->img.size() : s->gl.size();
    if (s->held.size() >= have) return XR_ERROR_CALL_ORDER_INVALID;
    *i = s->next; s->held.push_back(s->next); s->next = (s->next + 1) % have;
    return XR_SUCCESS;
}
API xrWaitSwapchainImage_(XrSwapchain, const XrSwapchainImageWaitInfo *) { return XR_SUCCESS; }
API xrReleaseSwapchainImage_(XrSwapchain c, const XrSwapchainImageReleaseInfo *) {
    std::lock_guard<std::recursive_mutex> lk(gMx);
    auto *s = (Swap *) c;
    if (s->held.empty()) return XR_ERROR_CALL_ORDER_INVALID;
    s->shown = s->held.front(); s->held.pop_front();
    return XR_SUCCESS;
}

// ---------------------------------------------------------------- frames

API xrWaitFrame_(XrSession, const XrFrameWaitInfo *, XrFrameState *f) {
    std::unique_lock<std::recursive_mutex> lk(gMx);
    if (!gSes || !gSes->running) return XR_ERROR_SESSION_NOT_RUNNING;
    gSes->cv.wait_for(lk, std::chrono::milliseconds(500), [] { return !gSes || !gSes->waited; });       // the frame before this one has to have begun
    if (!gSes) return XR_ERROR_SESSION_LOST;
    float hz; { std::lock_guard<std::mutex> l2(gIn.mx); hz = clampf(gIn.hz, 30.f, 144.f); }
    const int64_t period = (int64_t) (1e9 / hz), now = nowNs();
    int64_t wake = gSes->wake + period;
    if (wake < now) wake = now; else if (wake > now + period * 2) wake = now + period;
    gSes->wake = wake; gSes->waited = true;
    const bool see = gSes->state == XR_SESSION_STATE_VISIBLE || gSes->state == XR_SESSION_STATE_FOCUSED;
    lk.unlock();
    if (wake > now) { timespec t{(time_t) (wake / 1000000000LL), (long) (wake % 1000000000LL)}; clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, nullptr); }
    f->predictedDisplayTime = wake + period * 2; f->predictedDisplayPeriod = period; f->shouldRender = see;
    return XR_SUCCESS;
}
API xrBeginFrame_(XrSession, const XrFrameBeginInfo *) {
    std::lock_guard<std::recursive_mutex> lk(gMx);
    if (!gSes->running) return XR_ERROR_SESSION_NOT_RUNNING;
    if (!gSes->waited) return XR_ERROR_CALL_ORDER_INVALID;
    const bool twice = gSes->begun;
    gSes->waited = false; gSes->begun = true;
    gSes->cv.notify_all();
    return twice ? XR_FRAME_DISCARDED : XR_SUCCESS;
}

/** The numbers for one layer seen by one eye; false when that eye does not see it. */
static bool layerFor(const XrCompositionLayerBaseHeader *l, int eye, const Pose &eyePose, float tx, float ty, bool flat, U &u, Swap *&sw, uint32_t &page) {
    memset(&u, 0, sizeof u);
    u.scale[0] = u.scale[1] = u.scale[2] = u.scale[3] = 1.f;
    Pose lp; const XrSwapchainSubImage *sub = nullptr; XrEyeVisibility vis = XR_EYE_VISIBILITY_BOTH; bool ok;
    const Pose base = spacePose((Space *) l->space, nowNs(), ok);
    float kind = 0;
    if (l->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
        auto *p = (const XrCompositionLayerProjection *) l;
        if (p->viewCount < 2) return false;
        const auto &v = p->views[flat ? 0 : eye];
        lp = toPose(v.pose); sub = &v.subImage;
        u.a[0] = tanf(v.fov.angleLeft); u.a[1] = tanf(v.fov.angleRight); u.a[2] = tanf(v.fov.angleUp); u.a[3] = tanf(v.fov.angleDown);
    } else if (l->type == XR_TYPE_COMPOSITION_LAYER_QUAD) {
        auto *q = (const XrCompositionLayerQuad *) l;
        lp = toPose(q->pose); sub = &q->subImage; vis = q->eyeVisibility; kind = L_QUAD; u.a[0] = q->size.width; u.a[1] = q->size.height;
    } else if (l->type == XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR) {
        auto *q = (const XrCompositionLayerCylinderKHR *) l;
        lp = toPose(q->pose); sub = &q->subImage; vis = q->eyeVisibility; kind = L_CYLINDER; u.a[0] = q->radius; u.a[1] = q->centralAngle; u.a[2] = q->radius * q->centralAngle / std::max(.01f, q->aspectRatio);
    } else if (l->type == XR_TYPE_COMPOSITION_LAYER_EQUIRECT2_KHR) {
        auto *q = (const XrCompositionLayerEquirect2KHR *) l;
        lp = toPose(q->pose); sub = &q->subImage; vis = q->eyeVisibility; kind = L_SPHERE; u.a[0] = std::isfinite(q->radius) ? q->radius : 0.f; u.a[1] = q->centralHorizontalAngle; u.a[2] = q->upperVerticalAngle; u.a[3] = q->lowerVerticalAngle;
    } else return false;
    if ((vis == XR_EYE_VISIBILITY_LEFT && eye == 1) || (vis == XR_EYE_VISIBILITY_RIGHT && (eye == 0 || flat))) return false;
    sw = (Swap *) sub->swapchain; page = sub->imageArrayIndex;
    if (!sw || sw->shown < 0 || sw->depth || page >= sw->layers) return false;
    const Pose layer = l->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION ? Pose{base.p, qnorm(qmul(base.q, lp.q))} : pmul(base, lp);
    Pose rel = pmul(pinv(layer), eyePose);
    for (int c = 0; c < 3; c++) { const V3 x = qrot(rel.q, v3(c == 0, c == 1, c == 2)); u.row[0][c] = x.x; u.row[1][c] = x.y; u.row[2][c] = x.z; }
    u.row[0][3] = rel.p.x; u.row[1][3] = rel.p.y; u.row[2][3] = rel.p.z;
    u.disp[0] = tx; u.disp[1] = ty; u.disp[3] = kind;
    const auto &r = sub->imageRect;
    u.rect[0] = r.offset.x / (float) sw->w; u.rect[1] = r.offset.y / (float) sw->h; u.rect[2] = r.extent.width / (float) sw->w; u.rect[3] = r.extent.height / (float) sw->h;
    if (auto *cs = chained<XrCompositionLayerColorScaleBiasKHR>(l->next, XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR)) { memcpy(u.scale, &cs->colorScale, 16); memcpy(u.bias, &cs->colorBias, 16); }
    u.how[0] = l->layerFlags & XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT ? 1.f : 0.f;
    u.how[1] = l->layerFlags & XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT ? 1.f : 0.f;
    u.how[2] = sw->linear ? 1.f : 0.f;
    bool flip = sw->vk;
    if (auto *il = chained<XrCompositionLayerImageLayoutFB>(l->next, XR_TYPE_COMPOSITION_LAYER_IMAGE_LAYOUT_FB)) if (il->flags & XR_COMPOSITION_LAYER_IMAGE_LAYOUT_VERTICAL_FLIP_BIT_FB) flip = !flip;
    u.how[3] = flip ? 1.f : 0.f;
    u.more[0] = page;
    return true;
}

API xrEndFrame_(XrSession, const XrFrameEndInfo *e) {
    std::lock_guard<std::recursive_mutex> lk(gMx);
    if (!gSes->running) return XR_ERROR_SESSION_NOT_RUNNING;
    if (!gSes->begun) return XR_ERROR_CALL_ORDER_INVALID;
    gSes->begun = false;
    std::vector<Draw> draws;
    Optics lens; float tx, ty, hi; Pose head; int w, h;
    {
        std::lock_guard<std::mutex> l2(gIn.mx);
        lens = gIn.lens; halfView(tx, ty); hi = halfIpd(); w = gIn.w; h = gIn.h;
        head = headAt(nowNs() + (int64_t) (1.5e9 / gIn.hz));          // the newest the sensor knows, for when this picture lights up
    }
    const int eyes = lens.on ? 2 : 1;
    for (int eye = 0; eye < eyes; eye++) for (uint32_t i = 0; i < e->layerCount; i++) {
        if (!e->layers[i]) continue;
        Draw d; d.eye = eye;
        if (!layerFor(e->layers[i], eye, pmul(head, Pose{v3(eye ? hi : -hi, 0, 0), {0, 0, 0, 1}}), tx, ty, eyes == 1, d.u, d.sw, d.page)) continue;
        if (lens.on) {
            const float shift = (lens.ipdMm - 63.f) * .0045f;
            const float f[8] = {eye ? -shift : shift, lens.vert, lens.k1, lens.k2, lens.scale, lens.shape, h ? w * .5f / h : 1.f, eye ? 1.f : -1.f};
            d.u.disp[2] = 1.f; memcpy(d.u.lens, f, 16); memcpy(d.u.lens2, f + 4, 16);
        }
        draws.push_back(d);
    }
    if (gWin) { if (gSes->vk) vkShow(draws, eyes); else glShow(draws, eyes); }
    gSes->frames++;
    if (gSes->frames == 1) LOGI("first frame");
    if (!draws.empty() && !gHasPicture) { gHasPicture = true; LOGI("first picture"); callView(gShown); }
    static int64_t at = 0; static uint64_t was = 0; const int64_t n = nowNs();
    if (n - at > 5000000000LL) { if (at && gSes->frames > was) LOGI("%.1f pictures a second, %zu layers", (gSes->frames - was) * 1e9 / (n - at), draws.size()); at = n; was = gSes->frames; }
    steer();
    return XR_SUCCESS;
}

#include "actions.h"
#include "extras.h"

// ---------------------------------------------------------------- the way in

#define CORE(X) X(EnumerateInstanceExtensionProperties) X(EnumerateApiLayerProperties) X(CreateInstance) X(DestroyInstance) X(GetInstanceProperties) X(PollEvent) X(ResultToString) X(StructureTypeToString) \
    X(StringToPath) X(PathToString) X(GetSystem) X(GetSystemProperties) X(EnumerateEnvironmentBlendModes) X(EnumerateViewConfigurations) X(GetViewConfigurationProperties) X(EnumerateViewConfigurationViews) \
    X(CreateSession) X(DestroySession) X(BeginSession) X(EndSession) X(RequestExitSession) X(EnumerateReferenceSpaces) X(CreateReferenceSpace) X(GetReferenceSpaceBoundsRect) X(CreateActionSpace) X(LocateSpace) \
    X(DestroySpace) X(LocateViews) X(EnumerateSwapchainFormats) X(CreateSwapchain) X(DestroySwapchain) X(EnumerateSwapchainImages) X(AcquireSwapchainImage) X(WaitSwapchainImage) X(ReleaseSwapchainImage) \
    X(WaitFrame) X(BeginFrame) X(EndFrame) X(CreateActionSet) X(DestroyActionSet) X(CreateAction) X(DestroyAction) X(SuggestInteractionProfileBindings) X(AttachSessionActionSets) X(GetCurrentInteractionProfile) \
    X(GetActionStateBoolean) X(GetActionStateFloat) X(GetActionStateVector2f) X(GetActionStatePose) X(SyncActions) X(EnumerateBoundSourcesForAction) X(GetInputSourceLocalizedName) X(ApplyHapticFeedback) X(StopHapticFeedback)

EXPORT XrResult XRAPI_PTR xrGetInstanceProcAddr(XrInstance, const char *name, PFN_xrVoidFunction *f) {
    static const std::map<std::string, PFN_xrVoidFunction> M = {
#define X(n) {"xr" #n, (PFN_xrVoidFunction) xr##n##_},
        CORE(X) EXTRAS(X)
#undef X
        {"xrGetInstanceProcAddr", (PFN_xrVoidFunction) xrGetInstanceProcAddr}, {"xrInitializeLoaderKHR", (PFN_xrVoidFunction) xrInitializeLoaderKHR}};
    if (!name || !f) return XR_ERROR_VALIDATION_FAILURE;
    auto i = M.find(name);
    *f = i == M.end() ? nullptr : i->second;
    return i == M.end() ? XR_ERROR_FUNCTION_UNSUPPORTED : XR_SUCCESS;
}
EXPORT XrResult XRAPI_PTR xrNegotiateLoaderRuntimeInterface(const XrNegotiateLoaderInfo *, XrNegotiateRuntimeRequest *r) {
    if (!r) return XR_ERROR_INITIALIZATION_FAILED;
    r->runtimeInterfaceVersion = XR_CURRENT_LOADER_RUNTIME_VERSION; r->runtimeApiVersion = XR_CURRENT_API_VERSION; r->getInstanceProcAddr = xrGetInstanceProcAddr;
    return XR_SUCCESS;
}
static void menuShown(bool on) { Env e; if (e.e && gView && gMenuShown) { e.e->CallVoidMethod(gView, gMenuShown, (jboolean) on); e.bad(); } }
static int menuHands() { std::lock_guard<std::mutex> lk(gIn.mx); return gIn.lens.on || gIn.pad ? 2 : gIn.pointing ? 1 : 0; }
EXPORT void metulasMenuLink(MenuLink *l) { l->shown = menuShown; l->hands = menuHands; gMenu = l; }
// Built into a patched game this library takes the loader's place, so the names a game links to are here as well.
#define X(n) __asm__(".globl xr" #n "\n.type xr" #n ",%function\n.set xr" #n ",xr" #n "_\n");
CORE(X)
#undef X
