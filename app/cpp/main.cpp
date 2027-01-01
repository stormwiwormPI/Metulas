// Metulas - native OpenXR renderer (v44 Quest home recreation).
// Renders the v44 home environments, the shell's UI panels (drawn by Java into bitmaps), the Quest 2
// controller model with v44 hand poses, tracked hands, laser pointers and passthrough; captures photos
// and video of the shell's own view for the Share menu.

#include <android_native_app_glue.h>
#include <android/log.h>
#include <android/bitmap.h>
#include <android/asset_manager.h>
#include <android/native_window_jni.h>
#include <android/sensor.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <jni.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/system_properties.h>
#include <vector>
#include <map>
#include <unordered_map>
#include <mutex>
#include <string>
#include <algorithm>
#include <cctype>

#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include "xmath.h"

#define LOG_TAG "Metulas"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)
// startup timing (uptime ms, same clock as SystemClock.uptimeMillis in the Java log lines)
static double upMs() { timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6; }
#define STARTUP(step) LOGW("startup: %s at %.0f", step, upMs())
#define XRC(x) do { XrResult r_ = (x); if (XR_FAILED(r_)) LOGE("%s failed: %d (line %d)", #x, (int)r_, __LINE__); } while (0)

enum { P_BOOT = 0, P_DOCK = 1, P_MAIN = 2, P_KEY = 3, P_LEFT = 4, P_RIGHT = 5, P_TOAST = 6, P_CALL = 7, NP = 8 };
// S_RECENTER and S_PHOTO are counters: a change means "do it once" (the shell runs on its own thread)
enum { S_ENV, S_MODE, S_BOOT, S_DOCK, S_MAIN, S_RECENTER, S_LASER, S_KEY, S_PHOTO, S_REC, S_NIGHT, S_LEFT, S_RIGHT, S_ENVID, S_THUMB,
       S_HAPTIC, S_HANDS, S_EYE, S_RECFPS, S_SCALESEQ, S_SCALEP, S_SCALEV, S_RECDOT, S_CTRL, S_FULLVIEW, S_TOAST, S_WEBXR, S_HEIGHT,
       S_MIRROR, S_AV_SKIN, S_AV_HAIR, S_AV_EYES, S_AV_FACE, S_AV_WEAR, S_FADE, S_SHARE, S_AV_SCALE,
       S_AV_MORPH1, S_AV_MORPH2, S_AV_MORPH3, S_COLOR_FILTER, S_REFRESH_HZ, S_MOBILITY, S_PT_GREY, S_EE_STATE, S_STORE_HERO, S_CALL, S_WORLD_SCALE, S_FOV_SCALE, S_RES_SCALE, S_VIDEO_FLAGS,
       S_VOID,      // a black room with a window in it (setup, powering off): the controllers stay, nothing holds them; 2 = no bare hands either
       S_FAR,       // the main window is a setup's screen: this many metres away, 13 dp to a degree, curved around the head (0 = a normal window)
       S_COUNT };

// ---------------------------------------------------------------- globals
struct Panel {
    GLuint tex = 0;
    int wpx = 0, hpx = 0, levels = 1;
    float wm = 1, hm = 1;
    V3 pos = {0, 1.5f, -1.5f};
    Q4 rot = {0, 0, 0, 1};
    float alpha = 0;
    float scale = 1, baseDist = 1.5f;   // scaled with distance so it keeps its apparent size
    float uw = -1, uh = -1;              // used part of the bitmap (px, from its top-left); windows can be resized
    double ovrUntil = 0;                 // a corner resize set uw/uh; ignore the shell's sizes until then
    V3 tpos = {0, 1.5f, -1.5f};          // where the panel animates to (recenter, swap, snap back)
    Q4 trot = {0, 0, 0, 1};
    float tscale = 1;
    double lastUploadMs = 0;             // monotonic ms of last texture upload (defers expensive mipmap regen while scrolling/animating)
    bool mipDirty = false;
    bool linearOnly = false;
};

struct Hand {
    XrPath path;
    XrSpace aimSpace = XR_NULL_HANDLE, gripSpace = XR_NULL_HANDLE;
    bool aimValid = false, gripValid = false;
    V3 aimPos, gripPos;
    Q4 aimRot, gripRot;
    float trigger = 0, thumbY = 0, thumbX = 0, squeeze = 0;
    float press[7] = {0};
    float touch[5] = {0};          // capacitive: 0 A/X, 1 B/Y, 2 thumbstick, 3 trigger, 4 thumb rest
    bool ctrlAimValid = false;   // controller aim pose (kept even when a tracked hand overrides aimPos)
    V3 ctrlAimPos{};
    Q4 ctrlAimRot{0, 0, 0, 1};   // per controller part: 1 A/X, 2 B/Y, 3 menu, 4 stick, 5 trigger, 6 grip
};

static struct {
    android_app *app;
    JNIEnv *env;
    jobject activity;
    jmethodID mPanelSpecs, mFrame, mPointer, mMenu, mBack, mPad, mSticks, mPtAvail, mDecodeAsset, mOnPhoto, mOnShareFrame, mRecSurface, mRecReleased, mSwap, mSolid,
            mUploads, mFront, mOnThumb, mInitEnv, mDebugOpen, mResize, mFocus, mEnvPath, mSpatial, mWebXrInit, mWebXrTick, mCtrlBat, mMirrorClick, mRefreshRate, mDirectTouch,
            mHasOpenXr, mSetPhoneMode, mPhonePtInit, mPhonePtTick, mOnAvatarPortrait, mGpuLayer;
    jfloatArray gpuLayerArr = nullptr;
    GLuint gpuLayerTex = 0;
    jmethodID mSteamLayers = nullptr;    // the real Steam interface: a web page whose surfaces are drawn as panels (SteamUi.java)
    jfloatArray steamArr = nullptr;
    GLuint steamTex = 0;
    jobject front[NP] = {nullptr};   // published panel pixels (int[] per panel, RGBA bytes), also the upload lock
    jintArray rows = nullptr;        // changed row range per panel, filled by takeUploads()
    jfloatArray xrPoseArr = nullptr; // 73-float 6DoF eye/head/controller array streamed into in-Metulas WebXR runtime
    jfloatArray xrMatArr = nullptr;  // 16-float SurfaceTexture UV transform matrix
    GLuint xrExtTex = 0;             // GL_TEXTURE_EXTERNAL_OES zero-copy WebXR surface texture
    GLuint xrTagFbo = 0, xrTagTex = 0; // 1x1 FBO to decode exact per-frame WebGL pose tag for hardware ATW
    XrView xrHist[128][2] = {};      // OpenXR view pose ring buffer for exact hardware ATW reprojection!
    int xrPoseSeq = 0;
    int xrExactSeq = 0;
    float solid[NP][16] = {{0}};  // per panel: up to four rects (px) that are actually visible / hittable
    bool resumed = false;

    EGLDisplay display = EGL_NO_DISPLAY;
    EGLConfig config;
    EGLContext context = EGL_NO_CONTEXT;
    EGLSurface surface = EGL_NO_SURFACE;
    bool surfaceIsPbuffer = false;
    bool recordable = false;
    bool astcSupported = true;
    int maxTexSize = 4096;
    PFNGLFRAMEBUFFERTEXTURE2DMULTISAMPLEEXTPROC fbTexMS = nullptr;
    PFNGLRENDERBUFFERSTORAGEMULTISAMPLEEXTPROC rbStorageMS = nullptr;
    PFNEGLPRESENTATIONTIMEANDROIDPROC presentationTime = nullptr;
    bool aniso = false;
    int msaaSamples = 0;
    bool initialPerfApplied = false;

    XrInstance instance = XR_NULL_HANDLE;
    XrSystemId system = XR_NULL_SYSTEM_ID;
    XrSession session = XR_NULL_HANDLE;
    XrSessionState state = XR_SESSION_STATE_UNKNOWN;
    bool running = false;
    XrSpace appSpace = XR_NULL_HANDLE, viewSpace = XR_NULL_HANDLE;
    bool extLocalFloor = false, extPassthrough = false, extHandTracking = false, extHandMesh = false, extHandAim = false;
    bool extHandSource = false;   // XR_EXT_hand_tracking_data_source: hands posed around the held controllers
    bool extRefresh = false, extPerf = false, extTouchPlus = false, extTouchPro = false, extBatteryDisplay = false, extPicoCtrl = false;
    int openXrBat[2] = {-1, -1};
    double nextBatPoll = 0;
    int64_t colorFormat = 0;
    bool srgb = false;

    XrSwapchain dotSwapchain = XR_NULL_HANDLE;   // the recording indicator (red dot)
    struct Eye {
        XrSwapchain swapchain;
        int w, h;
        std::vector<XrSwapchainImageOpenGLESKHR> images;
        std::map<GLuint, GLuint> fbos;
        GLuint depth = 0;
        bool noMsaa = false;
    } eyes[2];
    XrViewConfigurationView viewCfg[2];

    XrActionSet actionSet;
    XrAction aAim, aGrip, aTrigger, aSqueeze, aThumbY, aThumbX, aMenu, aBack, aHaptic, aBtn1, aBtn2, aStick;
    XrAction aTouch[5];
    Hand hands[2];
    int activeHand = 1;

    XrPassthroughFB passthrough = XR_NULL_HANDLE;
    XrPassthroughLayerFB ptLayer = XR_NULL_HANDLE;
    bool ptRunning = false;
    PFN_xrCreatePassthroughFB xrCreatePassthroughFB = nullptr;
    PFN_xrDestroyPassthroughFB xrDestroyPassthroughFB = nullptr;
    PFN_xrPassthroughStartFB xrPassthroughStartFB = nullptr;
    PFN_xrPassthroughPauseFB xrPassthroughPauseFB = nullptr;
    PFN_xrCreatePassthroughLayerFB xrCreatePassthroughLayerFB = nullptr;
    PFN_xrDestroyPassthroughLayerFB xrDestroyPassthroughLayerFB = nullptr;
    PFN_xrPassthroughLayerResumeFB xrPassthroughLayerResumeFB = nullptr;
    PFN_xrPassthroughLayerPauseFB xrPassthroughLayerPauseFB = nullptr;
    PFN_xrPassthroughLayerSetStyleFB xrPassthroughLayerSetStyleFB = nullptr;
    int ptGreyApplied = -1;
    PFN_xrRequestDisplayRefreshRateFB xrRequestRefreshFB = nullptr;
    PFN_xrGetDisplayRefreshRateFB xrGetRefreshFB = nullptr;
    PFN_xrPerfSettingsSetPerformanceLevelEXT xrSetPerfLevel = nullptr;
    std::vector<float> availRates;
    float appliedRefreshHz = 0.f;
    float liveRefreshHz = 90.f;
    double lastRefreshTryMs = 0.0;

    Panel panels[NP];
    bool bootPlaced = false, needRecenter = false, needSwapchainRebuild = false;
    uint32_t baseEyeW = 0, baseEyeH = 0;
    float targetSwapResLin = 1.f;
    double resRebuildDue = 0.0;
    int appliedVideoFlags = -1;
    XrTime lastTime = 0;
    double envTime = 0;
    float shell[S_COUNT] = {0};

    EGLSurface recSurface = EGL_NO_SURFACE;
    ANativeWindow *recWindow = nullptr;
    int recW = 0, recH = 0;
    long recFrame = 0;

    // Cross-device Phone / Tablet / VR-Box fallback mode (when no OpenXR HMD runtime is present)
    bool xrMode = true;
    int winW = 1920, winH = 1080;
    bool vrBoxMode = false;       // Always OFF by default on phones
    bool vrBoxGazeClick = true;
    float vrBoxIpdMm = 63.f;
    float vrBoxDistort = 0.16f;
    float vrBoxDistort2 = 0.04f;
    float vrBoxLensScale = 1.00f; // 0.65 (small Cardboard 25mm) .. 1.30 (large 42mm VR Box / BoboVR)
    float vrBoxVertShift = 0.0f;  // -0.18 .. +0.18 vertical lens center offset
    float vrBoxLensShape = 0.5f;  // 0.0=round (Cardboard v1), 0.5=rounded-sq (VR Box), 1.0=wide (BoboVR/Destek)
    float vrBoxEyeFov = 0.82f;    // vertical half-FOV rad (0.65 .. 1.05)
    bool phoneCamHands = false;
    bool phonePassthrough = false;
    bool phoneStanding = true;
    bool phoneLeftHanded = false;
    float phoneGyroSens = 1.0f;
    GLuint phonePtTex = 0;
    bool phoneCtrlUi = true;      // Mobile virtual controller & movement sticks ON by default
    bool phoneGyroOn = true;
    int phoneDisplayRot = 1;      // Surface.ROTATION_90 default landscape
    float phoneYaw = 0.f, phonePitch = 0.f, phoneGyroYaw0 = 0.f;
    bool phoneGyroZeroed = false;
    Q4 phoneSensorQ{0, 0, 0, 1};
    bool phoneSensorOk = false;
    ASensorManager *sensorMgr = nullptr;
    const ASensor *rotSensor = nullptr;
    ASensorEventQueue *sensorQ = nullptr;
    GLuint phoneEyeTex[2] = {0, 0}, phoneEyeFbo[2] = {0, 0}, phoneEyeDepth[2] = {0, 0};
    int phoneEyeW = 0, phoneEyeH = 0;

    struct PhoneCamHand {
        bool valid = false;
        bool is6Dof = true;
        float x = 0, y = 0, z = 0.42f, pinch = 0;
        float lm[63] = {0};
    };
    PhoneCamHand phoneCam[2];
    bool phoneTouching = false, phoneTapPending = false, phoneDragLook = false, phoneInvertDrag = false;
    bool phoneTouchOnPanel = false, phoneTouchScrolling = false, phoneReleaseHold = false, phoneDownChecked = false;
    bool phoneOnSteam = false;              // the finger holds a Steam surface: it drags there, two fingers look around
    bool phoneHwTrigger = false;
    // Virtual mobile controller inputs (left move stick, right aim/look stick, Quest action buttons)
    bool phoneAimMode = true;     // true = right stick aims 3D controller laser; false = turns camera
    float phoneAimYaw = 0.f, phoneAimPitch = 0.f;
    float phoneMoveX = 0.f, phoneMoveY = 0.f;
    float phoneLookX = 0.f, phoneLookY = 0.f;
    float phoneScrollBtn = 0.f;
    bool phoneBtnTrig = false, phoneBtnTrigL = false, phoneBtnGrip = false, phoneBtnGripL = false, phoneBtnA = false, phoneBtnB = false, phoneBtnTp = false;
    int phoneTouchPointers = 0;
    float phoneTouchX = 0.5f, phoneTouchY = 0.5f, phoneDownX = 0, phoneDownY = 0, phoneLastX = 0, phoneLastY = 0;
    double phoneDownMs = 0.0;
    float phoneScrollDy = 0.f;
    double gazeDwellStartMs = 0.0;
    int gazeDwellPanel = -1;
    float gazeDwellX = 0.f, gazeDwellY = 0.f, gazeDwellFrac = 0.f;
    bool gazeDwellFired = false;
    std::mutex phoneMtx;
} G;

// ---------------------------------------------------------------- GL programs
static GLuint compile(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetShaderInfoLog(s, sizeof log, nullptr, log);
        LOGE("shader error: %s", log);
    }
    return s;
}

static GLuint program(const char *vs, const char *fs) {
    GLuint p = glCreateProgram();
    glAttachShader(p, compile(GL_VERTEX_SHADER, vs));
    glAttachShader(p, compile(GL_FRAGMENT_SHADER, fs));
    glLinkProgram(p);
    GLint ok;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetProgramInfoLog(p, sizeof log, nullptr, log);
        LOGE("link error: %s", log);
    }
    return p;
}

static const char *ENV_VS = R"(#version 300 es
layout(location=0) in vec3 aPos; layout(location=1) in vec2 aUV;
layout(location=2) in vec4 aJ; layout(location=3) in vec4 aW;
uniform mat4 uVP; uniform mat4 uModel; uniform int uSkinned;
layout(std140) uniform Joints { mat4 uJ[96]; };
out vec2 vUV; out vec3 vWorld;
void main() {
  vec4 p = vec4(aPos, 1.0);
  vec4 w;
  if (uSkinned == 1) {
    mat4 s = uJ[int(aJ.x)] * aW.x + uJ[int(aJ.y)] * aW.y + uJ[int(aJ.z)] * aW.z + uJ[int(aJ.w)] * aW.w;
    w = s * p;
  } else w = uModel * p;
  gl_Position = uVP * w; vUV = aUV; vWorld = w.xyz;
})";
static const char *ENV_FS = R"(#version 300 es
precision highp float;
in vec2 vUV; in vec3 vWorld;
uniform sampler2D uTex; uniform vec4 uColor; uniform float uFade;
uniform vec3 uEnvEye; uniform int uEnvStyle; uniform int uEnvSrgb;
out vec4 o;
void main() {
  vec4 c = texture(uTex, vUV) * uColor;
  if (uEnvStyle == 1) {
    // Official Oculus 1.43 TheVoid.glfx directional lighting + subtle origin axis lines + 100% seamless horizon fog (zero white sky-edge seams!)
    vec3 p = vWorld;
    float rEye = length(p - uEnvEye);
    vec3 fogCol = (uEnvSrgb == 1) ? vec3(0.59, 0.595, 0.605) : vec3(0.79, 0.795, 0.80);
    if (rEye < 120.0) {
      vec3 n = (p.y > 3.0) ? vec3(0.0, -1.0, 0.0) : vec3(0.0, 1.0, 0.0);
      vec3 lightPos = vec3(1.8, 4.24, 6.94);
      float diff = clamp(dot(n, normalize(lightPos - p)), 0.0, 1.0);
      float shade = clamp(0.82 + 0.18 * diff, 0.0, 1.0);
      vec3 baseRgb = c.rgb * shade;
      if (p.y < 1.0) {
        float ax = min(abs(p.x), abs(p.z));
        float axLine = 1.0 - smoothstep(0.006, 0.018, ax);
        baseRgb *= mix(1.0, 0.72, axLine * clamp(1.0 - rEye * 0.04, 0.0, 1.0));
      }
      float fogAmt = 1.0 - clamp(exp2(-0.052 * rEye), 0.0, 1.0);
      fogAmt = clamp(max(fogAmt, smoothstep(58.0, 96.0, rEye)), 0.0, 1.0);
      c.rgb = mix(baseRgb, fogCol, fogAmt);
    } else {
      // Seamless misty light-grey horizon matching floor/ceiling fogCol (eliminates white skybox gap!)
      vec3 dir = normalize(p - uEnvEye);
      float h = abs(dir.y);
      c.rgb = mix(fogCol, fogCol * 0.96, smoothstep(0.0, 0.45, h));
    }
  } else if (uEnvStyle == 2) {
    // Real 3D directional + warm hemisphere lighting for ported Oculus Home 1.0 & Rift Home 2.0 scenes
    float dist = length(vWorld);
    if (dist < 42.0) {
      vec3 n = normalize(cross(dFdx(vWorld), dFdy(vWorld)));
      if (!gl_FrontFacing) n = -n;
      vec3 sunDir = normalize(vec3(0.35, 0.85, 0.42));
      float ndl = max(dot(n, sunDir), 0.0);
      float hemi = 0.5 + 0.5 * n.y;
      vec3 lit = mix(vec3(0.66, 0.64, 0.62), vec3(1.06, 1.03, 0.99), hemi) + vec3(0.24, 0.22, 0.19) * ndl;
      c.rgb *= clamp(lit, vec3(0.58), vec3(1.18));
    }
  } else if (uEnvStyle == 3) {
    // Authentic SteamVR 2.0 Twilight Aurora floor: pitch-dark obsidian/black floor with subtle thin grey-white grid & concentric playspace rings!
    if (vWorld.y < 0.35) {
      vec3 p = vWorld;
      float rXZ = length(p.xz);
      float rEye = length(p - uEnvEye);
      vec3 baseFloor = (uEnvSrgb == 1) ? vec3(0.003, 0.003, 0.004) : vec3(0.025, 0.026, 0.032);
      vec3 horizCol  = (uEnvSrgb == 1) ? vec3(0.009, 0.010, 0.014) : vec3(0.062, 0.065, 0.082);
      vec3 col = baseFloor;
      // Thin crisp 1.0m perspective grid lines
      vec2 g = abs(fract(p.xz - 0.5) - 0.5) / max(fwidth(p.xz) * 1.15, vec2(0.002));
      float grid = 1.0 - min(min(g.x, g.y), 1.0);
      // Thin concentric SteamVR rings every 2.0m
      float ringD = abs(fract(rXZ * 0.5 + 0.5) - 0.5) / max(fwidth(rXZ * 0.5) * 1.2, 0.002);
      float ring = 1.0 - min(ringD, 1.0);
      float fadeG = exp(-0.075 * rXZ);
      vec3 lineCol = (uEnvSrgb == 1) ? vec3(0.055, 0.062, 0.078) : vec3(0.24, 0.26, 0.31);
      vec3 ringCol = (uEnvSrgb == 1) ? vec3(0.085, 0.098, 0.125) : vec3(0.32, 0.36, 0.42);
      col += lineCol * grid * 0.65 * fadeG;
      col += ringCol * ring * 0.72 * exp(-0.10 * rXZ);
      float fogAmt = clamp(1.0 - exp2(-0.045 * rEye), 0.0, 1.0);
      fogAmt = max(fogAmt, smoothstep(24.0, 56.0, rXZ));
      c = vec4(mix(col, horizCol, fogAmt), 1.0);
    }
  } else if (uEnvStyle == 4) {
    // Darkened moody entity_01 shader preserving subtle muted color and pure pitch-black eyes
    float luma = dot(c.rgb, vec3(0.299, 0.587, 0.114));
    vec3 muted = mix(vec3(luma), c.rgb, 0.85);
    c.rgb = clamp(muted * 0.90, vec3(0.0), vec3(1.0));
  }
  o = vec4(c.rgb * uFade, c.a);
})";

static const char *PANEL_VS = R"(#version 300 es
layout(location=0) in vec3 aPos; layout(location=1) in vec2 aUV;
uniform mat4 uVP; uniform mat4 uModel; uniform vec2 uUV; out vec2 vUV;
void main() { gl_Position = uVP * uModel * vec4(aPos, 1.0); vUV = aUV * uUV; })";
static const char *PANEL_FS = R"(#version 300 es
precision highp float;
in vec2 vUV; uniform sampler2D uTex; uniform float uAlpha; uniform float uProxWhite; out vec4 o;
void main() {
  vec4 c = texture(uTex, vUV, -0.6);
  if (c.a < 0.01) discard;
  vec3 rgb = mix(c.rgb, vec3(c.a), uProxWhite);
  o = vec4(rgb, c.a) * uAlpha;
})";

// Official Oculus 1.43 DashMeshCommon.glsl PBR + SOURCE_WITH_REACT shader for real 3D Rift Core 2.0 Dash & Keyboard models
static const char *RIFT_MESH_VS = R"(#version 300 es
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNorm;
layout(location=2) in vec2 aUV;
uniform mat4 uVP;
uniform mat4 uModel;
out vec3 vWorld;
out vec3 vNorm;
out vec2 vUV;
void main() {
  vec4 w = uModel * vec4(aPos, 1.0);
  vWorld = w.xyz;
  vNorm = normalize(mat3(uModel) * aNorm);
  vUV = aUV;
  gl_Position = uVP * w;
})";

static const char *RIFT_MESH_FS = R"(#version 300 es
precision highp float;
in vec3 vWorld;
in vec3 vNorm;
in vec2 vUV;
uniform sampler2D uAlbedo;
uniform sampler2D uCombo;
uniform sampler2D uReactTex;
uniform vec3 uEye;
uniform vec4 uTint;
uniform vec4 uReactUV;
uniform float uUseTex;
uniform float uReactMode;
uniform float uGlow;
uniform float uAlpha;
uniform int uSrgb;
out vec4 o;
void main() {
  vec3 N = normalize(vNorm);
  vec3 V = normalize(uEye - vWorld);
  // Exact Oculus 1.43 Module 3316 dual belt lights ([+0.2,+0.296,+0.328] & [-0.2,+0.296,+0.328])
  vec3 L1 = normalize(vec3( 0.42, 0.62, 0.68));
  vec3 L2 = normalize(vec3(-0.42, 0.62, 0.68));
  vec3 albedo = uTint.rgb;
  float rough = 0.42, cavity = 0.94, ao = 1.0;
  if (uUseTex > 0.5) {
    albedo *= texture(uAlbedo, vUV).rgb;
    vec3 cmb = texture(uCombo, vUV).rgb;
    rough = clamp(cmb.r, 0.14, 0.95);
    cavity = clamp(cmb.g, 0.40, 1.0);
    ao = clamp(cmb.b, 0.50, 1.0);
  }
  float ndl1 = max(dot(N, L1), 0.0);
  float ndl2 = max(dot(N, L2), 0.0);
  vec3 H1 = normalize(L1 + V);
  vec3 H2 = normalize(L2 + V);
  float specPow = mix(84.0, 16.0, rough);
  float spec = (pow(max(dot(N, H1), 0.0), specPow) + pow(max(dot(N, H2), 0.0), specPow) * 0.5) * mix(0.32, 0.06, rough) * cavity;
  float fres = pow(1.0 - max(dot(N, V), 0.0), 3.2) * 0.12;
  float hemi = 0.5 + 0.5 * N.y;
  vec3 lit = mix(vec3(0.38, 0.39, 0.42), vec3(0.68, 0.70, 0.73), hemi) * ao + (vec3(0.42) * ndl1 + vec3(0.30) * ndl2) * cavity;
  vec3 col = albedo * lit + vec3(spec + fres);
  if (uReactMode > 0.5) {
    // Official Oculus Dash SOURCE_WITH_REACT: crisp React UI texture mapped directly via 3D mesh UVs!
    vec2 ruv = vec2(uReactUV.x + vUV.x * uReactUV.z, uReactUV.y + (1.0 - vUV.y) * uReactUV.w);
    vec4 rc = texture(uReactTex, ruv, -0.5);
    // Preserve premultiplied UI brightness + subtle physical Dash glass specular sheen
    vec3 uiCol = rc.rgb + vec3(spec * 0.28 + fres * 0.25) * rc.a;
    col = mix(col, uiCol, rc.a);
    o = vec4(col * uAlpha, uAlpha);
    return;
  }
  col += vec3(0.14, 0.58, 0.98) * uGlow * 0.35;
  if (uSrgb == 1) col = pow(max(col, vec3(0.0)), vec3(2.2));
  o = vec4(col * uAlpha, uAlpha);
})";

static const char *SHAPE_VS = R"(#version 300 es
layout(location=0) in vec3 aPos; layout(location=1) in vec2 aUV; layout(location=2) in vec4 aCol;
uniform mat4 uVP; uniform mat4 uModel; out vec2 vUV; out vec4 vCol;
void main() { gl_Position = uVP * uModel * vec4(aPos, 1.0); vUV = aUV; vCol = aCol; })";
static const char *SHAPE_FS = R"(#version 300 es
precision mediump float;
in vec2 vUV; in vec4 vCol; uniform int uMode; uniform float uAlpha; uniform vec4 uRect; uniform vec4 uHot; out vec4 o;
void main() {
  vec4 c = vCol;
  if (uMode == 1) {
    float r = length(vUV * 2.0 - 1.0);
    if (uRect.y > 2.5) {
      // Exact SteamVR 2.x sky-blue glowing cursor dot (#47B6E6 -> #8CE2FF bright core + soft cyan halo)
      float press = clamp(uRect.x, 0.0, 1.0);
      float core  = 1.0 - smoothstep(0.56, 0.72, r);
      float halo  = (1.0 - smoothstep(0.45, 1.00, r)) * (0.34 + 0.18 * press);
      vec3 col    = mix(vec3(0.24, 0.72, 0.94), vec3(0.76, 0.95, 1.00), clamp((1.0 - r * 1.15) * 0.52 + press * 0.48, 0.0, 1.0));
      c = vec4(col, clamp(max(core, halo), 0.0, 1.0));
    } else if (uRect.y > 1.5) {
      // Exact Oculus 1.43 Rift Core 2.0 cursor.glfx (UIDrawCursor):
      // Crisp white-cyan inner cursor dot (u_cursorRadius) + Oculus Blue outer ring (u_ringInnerRadius..u_ringOutterRadius) + click ripple animation!
      vec2 dUV = vUV - vec2(0.5);
      float rc = length(dUV);
      float press = clamp(uRect.x, 0.0, 1.0);
      float hov   = clamp(uRect.z, 0.0, 1.0);
      float pulse = clamp(uRect.w, 0.0, 1.0);
      float curR  = mix(0.20, 0.125, press) * mix(0.75, 1.0, hov);
      float ringOut = mix(0.21, mix(0.385, 0.285, press), hov);
      float ringIn  = max(0.0, ringOut - mix(0.052, 0.068, press));
      float coreA = 1.0 - smoothstep(curR - 0.022, curR + 0.018, rc);
      float ringA = (smoothstep(ringIn - 0.018, ringIn + 0.016, rc) * (1.0 - smoothstep(ringOut - 0.018, ringOut + 0.018, rc))) * hov * (0.82 + 0.18 * press);
      // Click-release expanding Oculus Blue ripple ring
      float ripR  = mix(0.23, 0.48, pulse);
      float ripA  = (pulse > 0.002 && pulse < 0.995)
          ? (smoothstep(ripR - 0.045, ripR - 0.012, rc) * (1.0 - smoothstep(ripR, ripR + 0.028, rc)) * pow(1.0 - pulse, 1.5) * 0.85)
          : 0.0;
      // Soft luminous outer halo matching Oculus Dash bloom
      float haloA = (1.0 - smoothstep(ringOut * 0.65, ringOut + 0.12, rc)) * (0.20 + 0.24 * press) * hov;
      vec3 oculusBlue = mix(vec3(0.05, 0.56, 1.00), vec3(0.30, 0.84, 1.00), press);
      vec3 coreCol    = mix(vec3(0.84, 0.97, 1.00), vec3(1.00, 1.00, 1.00), 0.35 + 0.65 * press);
      float finalA    = clamp(max(max(coreA, ringA), max(ripA, haloA)), 0.0, 1.0);
      vec3 col        = mix(oculusBlue, coreCol, clamp(coreA / max(finalA, 0.001), 0.0, 1.0));
      c = vec4(col, finalA);
    } else if (uRect.y > 0.5) {
      // Exact Meta Quest v57 cursor: thin sleek hollow white ring when idle, smooth white inner disc grows from center to fill it on trigger/pinch!
      float ringIn  = smoothstep(0.76, 0.82, r);
      float ringOut = 1.0 - smoothstep(0.90, 0.96, r);
      float ringA   = ringIn * ringOut;
      float haloA   = smoothstep(0.88, 0.94, r) * (1.0 - smoothstep(0.94, 1.0, r)) * 0.36;
      float fill    = clamp(uRect.x, 0.0, 1.0);
      float ef      = 1.0 - (1.0 - fill) * (1.0 - fill);
      float dotRad  = ef * 0.84;
      float dotA    = smoothstep(0.01, 0.10, fill) * (1.0 - smoothstep(max(0.0, dotRad - 0.07), dotRad + 0.03, r));
      float whiteA  = clamp(max(ringA, dotA), 0.0, 1.0);
      float finalA  = clamp(max(whiteA, haloA), 0.0, 1.0);
      vec3 col      = mix(vec3(0.05), vec3(1.0), clamp(whiteA / max(finalA, 0.001), 0.0, 1.0));
      c = vec4(col, finalA);
    } else {
      c = vec4(mix(vec3(1.0), vec3(0.12), smoothstep(0.68, 0.82, r)), 1.0 - smoothstep(0.88, 1.0, r));
    }
  }
  if (uMode == 3) { float r = length(vUV * 2.0 - 1.0); c = vec4(vCol.rgb, vCol.a * (1.0 - smoothstep(0.82, 1.0, r))); }
  if (uMode == 4) {   // soft rounded rectangle: quad size uRect.xy, window half size uRect.zw (metres) — clearly visible dark faded outline for BOTH v41 & v57
    vec2 p = (vUV - 0.5) * uRect.xy;
    vec2 q = abs(p) - (uRect.zw - vec2(0.04));
    float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - 0.04;
    float a = 1.0 - smoothstep(-0.06, 0.06, d);
    float rim = (1.0 - smoothstep(0.0, 0.028, abs(d + 0.01))) * 0.42;
    c = vec4(vCol.rgb, clamp(vCol.a * a + rim, 0.0, 0.72));
  }
  if (uMode == 5) {   // Authentic Meta Quest v57 Near/Tablet Mode frosted glass grab bezel: soft inner fade + hand-proximity spotlight!
    vec2 p = vec2(vUV.x - 0.5, 0.5 - vUV.y) * uRect.xy;
    vec2 oh = uRect.xy * 0.5;
    float rOut = 0.036;
    vec2 qo = abs(p) - (oh - vec2(rOut));
    float dOut = length(max(qo, 0.0)) + min(max(qo.x, qo.y), 0.0) - rOut;
    float rIn = 0.018;
    vec2 qi = abs(p) - (uRect.zw - vec2(rIn));
    float dIn = length(max(qi, 0.0)) + min(max(qi.x, qi.y), 0.0) - rIn;
    // Soft feathered inner fade + crisp softly antialiased outer edge (never a harsh cutout ring!)
    float outerMask = 1.0 - smoothstep(-0.005, 0.002, dOut);
    float innerFade = smoothstep(-0.003, 0.018, dIn);
    float inBezel = outerMask * innerFade;
    float outerRim = (1.0 - smoothstep(0.0, 0.0045, abs(dOut + 0.002))) * inBezel;
    // Local radial spotlight around the user's hand / pointer (uHot.xy = local coords, uHot.z = spot strength, uHot.w = full-ring drag glow)
    float distH = length(p - uHot.xy);
    float spot = (1.0 - smoothstep(0.04, 0.24, distH)) * uHot.z;
    float localMask = max(spot, uHot.w * 0.72);
    // Subtle stippled micro-dot grip pattern only near hand/drag on left & right bezel edges
    float sideMask = smoothstep(uRect.zw.x - 0.002, uRect.zw.x + 0.012, abs(p.x)) * (1.0 - smoothstep(uRect.zw.y - 0.03, uRect.zw.y + 0.01, abs(p.y)));
    vec2 cell = fract(p * 185.0) - 0.5;
    float dotG = (1.0 - smoothstep(0.18, 0.30, length(cell))) * sideMask * 0.34;
    float a = inBezel * localMask * (vCol.a + outerRim * 0.36 + dotG);
    vec3 col = mix(vCol.rgb, vec3(1.0), outerRim * 0.45 + dotG * 0.5);
    c = vec4(col, clamp(a, 0.0, 0.90));
  }
  if (uMode == 6) {   // Exact Oculus 1.43 laser.glfx UIDrawLaserHead: parabolic glowing laser origin tip
    float parab = 4.0 * (vUV.y - 0.5) * (vUV.y - 0.5);
    float headMask = smoothstep(parab - 0.14, parab + 0.06, vUV.x);
    float dy = abs(vUV.y - 0.5) * 2.0;
    float core = 1.0 - smoothstep(0.18, 0.55, dy);
    float glow = (1.0 - smoothstep(0.25, 1.0, dy)) * 0.45;
    vec3 col = mix(vCol.rgb, vec3(1.0), core * 0.55);
    c = vec4(col, vCol.a * headMask * clamp(core + glow, 0.0, 1.0));
  }
  if (uMode == 7) {   // Exact Oculus 1.43 laser.glfx UIDrawLaserTail: 3-stop u_tipColor -> u_midColor -> u_endColor gradient + silky core & glow
    float t = clamp(vUV.x, 0.0, 1.0);
    vec4 ramp = (t < 0.5) ? mix(vCol, uRect, t * 2.0) : mix(uRect, uHot, (t - 0.5) * 2.0);
    float dy = abs(vUV.y - 0.5) * 2.0;
    float core = 1.0 - smoothstep(0.16, 0.46, dy);
    float glow = (1.0 - smoothstep(0.22, 1.0, dy)) * 0.44;
    vec3 col = mix(ramp.rgb, vec3(0.95, 0.99, 1.0), core * 0.48);
    c = vec4(col, ramp.a * clamp(core + glow, 0.0, 1.0));
  }
  if (uMode == 8) {   // Real zero-distortion circular peripheral FOV aperture mask (uRect.x = inner radius, uRect.y = outer radius)
    float r = length(vUV * 2.0 - 1.0);
    float fa = smoothstep(uRect.x, uRect.y, r);
    c = vec4(0.0, 0.0, 0.0, fa);
  }
  c.a *= uAlpha;
  if (uMode == 2) o = vec4(c.rgb, 1.0); else o = vec4(c.rgb * c.a, c.a);
})";

static const char *CTRL_VS = R"(#version 300 es
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNrm; layout(location=2) in vec2 aUV; layout(location=3) in float aBtn;
uniform mat4 uVP; uniform mat4 uModel; uniform mat4 uPart[7]; out vec2 vUV; out vec3 vN; out vec3 vW;
void main() {
  mat4 pm = uModel * uPart[int(aBtn + 0.5)];
  vec4 w = pm * vec4(aPos, 1.0); gl_Position = uVP * w; vUV = aUV; vN = mat3(pm) * aNrm; vW = w.xyz;
})";
static const char *CTRL_FS = R"(#version 300 es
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

// copies an eye image to the video encoder surface (centre square, re-encoded to sRGB)
static const char *BLIT_VS = R"(#version 300 es
layout(location=0) in vec3 aPos; layout(location=1) in vec2 aUV; uniform vec2 uScale; out vec2 vUV;
void main() { gl_Position = vec4(aPos.xy * 2.0, 0.0, 1.0); vUV = vec2(0.5 + (aUV.x - 0.5) * uScale.x, 0.5 + (0.5 - aUV.y) * uScale.y); })";
static const char *BLIT_FS = R"(#version 300 es
precision mediump float;
in vec2 vUV; uniform sampler2D uTex; uniform int uSrgb; out vec4 o;
void main() { vec3 c = texture(uTex, vUV).rgb; if (uSrgb == 1) c = pow(c, vec3(1.0 / 2.2)); o = vec4(c, 1.0); })";

// Zero-copy fullscreen stereo WebXR eye presenter (reads GPU SurfaceTexture directly via GL_TEXTURE_EXTERNAL_OES)
static const char *XR_VS = R"(#version 300 es
layout(location=0) in vec3 aPos; layout(location=1) in vec2 aUV;
uniform mat4 uTexMat; uniform vec4 uUvBox;
out vec2 vUV;
void main() {
  gl_Position = vec4(aPos.xy * 2.0, 0.0, 1.0);
  vec2 st = vec2(uUvBox.x + aUV.x * uUvBox.z, uUvBox.y + (1.0 - aUV.y) * uUvBox.w);
  vUV = (uTexMat * vec4(st, 0.0, 1.0)).xy;
})";
static const char *XR_FS = R"(#version 300 es
#extension GL_OES_EGL_image_external_essl3 : require
precision highp float;
in vec2 vUV; uniform samplerExternalOES uTex; uniform int uLinearize;
uniform vec4 uRoom, uRoomTint;       // the Frame's Room View: on (1 tinted, 2 own colours), picture strength, edges
out vec4 o;
float lum(vec2 d) { return dot(texture(uTex, vUV + d).rgb, vec3(0.299, 0.587, 0.114)); }
void main() {
  vec3 c = texture(uTex, vUV).rgb;
  if (uRoom.x > 0.5) {
    vec2 p = vec2(1.0 / 640.0, 1.0 / 480.0);
    vec3 t = uRoomTint.rgb;
    float l = dot(c, vec3(0.299, 0.587, 0.114));
    if (uRoom.x < 1.5) c = pow(min(pow(l, 2.2) * t, vec3(1.0)), vec3(1.0 / 2.2));      // the tint counts in linear light
    t /= max(1.0, max(t.r, max(t.g, t.b)));
    c *= uRoom.y;
    if (uRoom.z > 0.0) {
      vec2 g = vec2(lum(vec2(p.x, 0.0)) - lum(vec2(-p.x, 0.0)), lum(vec2(0.0, p.y)) - lum(vec2(0.0, -p.y)));
      c += t * smoothstep(0.05, 0.28, length(g)) * uRoom.z;
    }
  }
  if (uLinearize == 1) c = pow(max(c, vec3(0.0)), vec3(2.2));
  o = vec4(c, 1.0);
})";

// Film or picture sheet drawn onto a part of a panel, straight from the decoder's texture (GpuVideo.java)
static const char *LAYER_FS_BODY = R"(
precision highp float;
in vec2 vUV; uniform LAYER_SAMPLER uTex; uniform mat4 uTexMat; uniform vec4 uRect; uniform vec4 uCell; uniform vec2 uPx; uniform float uRadius, uAlpha; uniform int uLinearize;
out vec4 o;
void main() {
  vec2 q = (vUV - uRect.xy) / (uRect.zw - uRect.xy);
  if (q.x < 0.0 || q.y < 0.0 || q.x > 1.0 || q.y > 1.0) discard;
  vec2 st = uCell.xy + q * uCell.zw;
  vec4 c = LAYER_READ;
  if (uLinearize == 1) c.rgb = pow(max(c.rgb, vec3(0.0)), vec3(2.2));
  vec2 d = abs(q - 0.5) * uPx - (uPx * 0.5 - uRadius);
  float edge = uRadius > 0.0 ? clamp(0.5 - (length(max(d, 0.0)) + min(max(d.x, d.y), 0.0) - uRadius), 0.0, 1.0) : 1.0;
  o = vec4(c.rgb, 1.0) * uAlpha * edge;
})";

// Steam Frame's own room: four colours around you, light shafts from a moving noise strip, a glow on the horizon and one metre
// lines on the floor. Same steps and constants as SteamVR's PS_AURORA. In picture mode it shows one of SteamVR's backgrounds.
static const char *AURORA_VS = R"(#version 300 es
layout(location=0) in vec3 aPos;
uniform mat4 uVP; uniform vec3 uEye;
out vec3 vDir;
void main() { vDir = aPos; gl_Position = uVP * vec4(uEye + aPos * 12.0, 1.0); })";
static const char *AURORA_FS = R"(#version 300 es
precision highp float;
in vec3 vDir;
uniform vec3 uEye, uC[4]; uniform vec4 uK, uT, uRot; uniform vec3 uDome; uniform int uMode, uSrgb; uniform sampler2D uNoise, uImg;
out vec4 o;
void main() {
  vec3 d = normalize(vDir), c;
  if (uMode == 2) {
    vec3 q = d;
    if (uDome.y > 0.0) {                       // the picture stands around you as a dome with a floor
      vec3 e = uEye - vec3(0.0, uDome.x, 0.0);
      float b = dot(e, d), t = -b + sqrt(max(b * b - dot(e, e) + uDome.y * uDome.y, 0.0));
      if (d.y < -0.0005 && uDome.z < 0.5) t = min(t, uEye.y / -d.y);
      q = normalize(e + d * t);
    }
    float fx = atan(q.x, -q.z) / 6.2831853;
    vec2 uv = vec2(fx + 0.5, 0.5 - asin(clamp(q.y, -1.0, 1.0)) / 3.14159265);
    c = textureLod(uImg, uv, 0.0).rgb;
    if (uSrgb == 0) c = pow(c, vec3(2.2));
  } else {
    float s = smoothstep(-0.005, 0.0, d.y);
    float k = clamp(1.0 - abs(d.y) * (d.y > 0.0 ? uK.x : uK.y), 0.0, 1.0);
    vec2 r = vec2(d.x * uRot.x + d.z * uRot.y, d.x * uRot.z + d.z * uRot.w);
    vec4 w = clamp(vec4(-r.y, r.x, -r.x, r.y), 0.0, 1.0); w *= w;
    vec3 col = (uC[0] * w.x + uC[1] * w.y + uC[2] * w.z + uC[3] * w.w) * k * k;
    float u = atan(d.x, -d.z) / 6.2831853 + 0.5;
    vec3 p = vec3(5.0, 3.0, 2.0) * (vec3(4.0 * u) + vec3(0.345821, 0.76211, 0.164) + vec3(-1.41421354, 1.73205078, -2.23606801) * uT.x);
    float lod = mix(uK.w, 6.0, 0.15 * (1.0 - s));
    float n = (textureLod(uNoise, p.xx, lod).r + textureLod(uNoise, p.yy, lod).r + textureLod(uNoise, p.zz, lod).r) * uT.y;
    vec3 sky = col * n; sky *= sky;
    vec3 flo = col * uK.z; flo *= flo;
    vec2 g = uEye.xz + d.xz / max(abs(d.y), 1e-4) * abs(uEye.y);
    vec2 a = 0.5 - abs(mod(abs(g) + 0.5, 1.0) - 0.5), fw = max(fwidth(g), vec2(1e-5)), hf = fw * 0.5, iw = 1.0 / fw;
    vec2 ln = 1.0 - (1.0 - clamp((a - max(vec2(0.005), hf) + hf) * iw, 0.0, 1.0)) * (vec2(0.005) * min(vec2(200.0), iw));
    flo *= mix(0.3, 1.0, ln.x * ln.y);
    c = mix(flo, sky, s);
    float h = clamp(1.0 - 3.5 * abs(d.y), 0.0, 1.0); h *= h; h *= h;
    vec3 gl = mix(col, vec3(dot(col, vec3(0.2126, 0.7152, 0.0722))), 0.15) * mix(n, 1.0, 0.25) * h;
    c += gl * gl;
  }
  c *= uT.z;
  c = uSrgb == 1 ? c : pow(max(c, vec3(0.0)), vec3(1.0 / 2.2));
  // dark skies show steps in 8 bits: a grain below what can be seen hides them
  float gr = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) - 0.5;
  o = vec4(c * (1.0 + gr * 0.02) + gr * (uSrgb == 1 ? 0.0003 : 0.0039), 1.0);
})";
static const unsigned char AURORA_NOISE[64] = {110, 151, 153, 99, 141, 186, 156, 160, 158, 141, 141, 126, 142, 152, 69, 78, 114, 147, 186, 183, 174, 194, 180, 152, 154, 169, 163, 157, 161, 148, 127, 143, 67, 62, 64, 92, 124, 76, 122, 90, 119, 155, 183, 175, 143, 99, 137, 186, 153, 134, 149, 183, 140, 141, 126, 110, 107, 67, 131, 151, 150, 120, 116, 116};

// One surface of the Steam interface, on the same curve as the panel it belongs to; keeps the page's own see-through parts
static const char *STEAM_VS = R"(#version 300 es
uniform mat4 uVP, uModel; uniform vec4 uBox, uSrc; uniform vec2 uCurve;   // uBox: left, right, bottom, top in metres; uCurve: radius, tilt
out vec2 vSt;
void main() {
  float k = float(gl_VertexID / 2) / 24.0, r = float(gl_VertexID & 1);
  float x = mix(uBox.x, uBox.y, k), y = mix(uBox.w, uBox.z, r), up = y * cos(uCurve.y), dp = y * sin(uCurve.y);
  vec3 p = vec3(x, up, dp);
  if (uCurve.x > 0.0) { float a = x / uCurve.x, q = uCurve.x - dp; p = vec3(q * sin(a), up, uCurve.x - q * cos(a)); }
  vSt = vec2(mix(uSrc.x, uSrc.z, k), mix(uSrc.y, uSrc.w, r));
  gl_Position = uVP * uModel * vec4(p, 1.0);
})";
static const char *STEAM_FS = R"(#version 300 es
#extension GL_OES_EGL_image_external_essl3 : require
precision highp float;
in vec2 vSt; uniform samplerExternalOES uTex; uniform mat4 uTexMat; uniform vec4 uSrc, uTint; uniform int uLinearize;
out vec4 o;
vec4 rd(vec2 st) {
  st = clamp(st, uSrc.xy, uSrc.zw);
  vec4 c = texture(uTex, (uTexMat * vec4(st.x, 1.0 - st.y, 0.0, 1.0)).xy);
  if (uLinearize == 1) c.rgb = c.a > 0.001 ? pow(clamp(c.rgb / c.a, 0.0, 1.0), vec3(2.2)) * c.a : vec3(0.0);
  return c;
}
void main() {
  vec2 dx = dFdx(vSt), dy = dFdy(vSt);
  // four reads per pixel: small text stays calm when the head moves
  o = (rd(vSt + dx * 0.125 + dy * 0.375) + rd(vSt - dx * 0.125 - dy * 0.375) + rd(vSt + dx * 0.375 - dy * 0.125) + rd(vSt - dx * 0.375 + dy * 0.125)) * 0.25 * uTint.a;
  o.rgb *= uTint.rgb;
})";
// the same for a window whose picture Metulas draws itself (browser, desktop, party...)
static const char *STEAM_OWN_FS = R"(#version 300 es
precision highp float;
in vec2 vSt; uniform sampler2D uTex; uniform vec4 uSrc, uTint; out vec4 o;
void main() { o = texture(uTex, clamp(vSt, uSrc.xy, uSrc.zw), -0.6) * uTint.a; o.rgb *= uTint.rgb; })";

// VR Box / Cardboard Universal Android Headset Lens Compositor
// Supports ALL Android VR headsets: small circular Cardboard v1/v2, classic VR Box 2.0, Shinecon, BoboVR Z4/Z6, Destek V5, Gear VR shell!
static const char *VRBOX_VS = R"(#version 300 es
layout(location=0) in vec3 aPos; layout(location=1) in vec2 aUV;
out vec2 vUV;
void main() { gl_Position = vec4(aPos.xy * 2.0, 0.0, 1.0); vUV = vec2(aUV.x, 1.0 - aUV.y); })";
static const char *VRBOX_FS = R"(#version 300 es
precision highp float;
in vec2 vUV;
uniform sampler2D uTex;
uniform float uAspect;
uniform vec3 uLensShift;   // (ipdShiftX, eyeSign [-1=L,+1=R], vertShiftY)
uniform vec2 uDistort;     // (k1, k2)
uniform vec2 uLensOpt;     // (lensScale [0.65..1.30], lensShape [0=round, 0.5=rounded-sq, 1=wide])
out vec4 o;
void main() {
  // Subtle thin center alignment guide along the inner edge between left & right eyes
  float innerDist = uLensShift.y < 0.0 ? (1.0 - vUV.x) : vUV.x;
  if (innerDist < 0.0032 && abs(vUV.y - 0.5) < 0.36) {
    o = vec4(0.18, 0.22, 0.28, 1.0);
    return;
  }
  vec2 p = vUV * 2.0 - 1.0;
  p.x += uLensShift.x;
  p.y += uLensShift.z;
  float sc = max(0.55, uLensOpt.x);
  vec2 ps = p / sc;
  float asp = max(0.75, uAspect);
  vec2 pa = vec2(ps.x * asp, ps.y);
  // Morph smoothly between Circular (Cardboard v1: shape=0), Rounded-Square (VR Box: shape=0.5), and Wide (BoboVR/Destek: shape=1)
  float shape = clamp(uLensOpt.y, 0.0, 1.0);
  float bx = mix(0.86, 0.92 * asp, shape);
  float by = mix(0.86, 0.90, shape);
  float rad = mix(min(bx, by), 0.16, shape);
  vec2 q = abs(pa) - (vec2(bx, by) - vec2(rad));
  float sd = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - rad;
  float mask = 1.0 - smoothstep(-0.018, 0.018, sd);
  if (mask <= 0.002) { o = vec4(0.0, 0.0, 0.0, 1.0); return; }
  // Exact 2-term Brown-Conrady barrel distortion (k1 * r^2 + k2 * r^4)
  float r2 = dot(ps, ps);
  vec2 pd = ps * (1.0 + uDistort.x * r2 + uDistort.y * r2 * r2);
  vec2 uv = pd * 0.5 + 0.5;
  if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) { o = vec4(0.0, 0.0, 0.0, 1.0); return; }
  float vig = 1.0 - smoothstep(0.68, 1.08, length(pa)) * 0.16;
  vec3 c = texture(uTex, uv).rgb * mask * vig;
  o = vec4(c, 1.0);
})";

// Custom Skybox (v54-v57): procedural atmospheric/cosmic horizons (modes 1..6) + custom equirectangular panorama (mode 7)
static const char *SKY_VS = R"(#version 300 es
layout(location=0) in vec3 aPos;
uniform mat4 uVP; uniform vec3 uEye;
out vec3 vDir;
void main() {
  vDir = aPos;
  gl_Position = uVP * vec4(uEye + aPos * 12.0, 1.0);
})";
static const char *SKY_FS = R"(#version 300 es
precision highp float;
in vec3 vDir;
uniform int uMode; uniform float uTime; uniform float uFade; uniform int uSrgb; uniform int uHasTex;
uniform sampler2D uTex;
out vec4 o;
float h21(vec2 p) {
  p = fract(p * vec2(234.34, 435.345));
  p += dot(p, p + 34.23);
  return fract(p.x * p.y);
}
float n2(vec2 p) {
  vec2 i = floor(p), f = fract(p);
  f = f * f * (3.0 - 2.0 * f);
  return mix(mix(h21(i), h21(i + vec2(1.0, 0.0)), f.x),
             mix(h21(i + vec2(0.0, 1.0)), h21(i + vec2(1.0, 1.0)), f.x), f.y);
}
float fbm(vec2 p) {
  float v = 0.0, a = 0.5;
  for (int i = 0; i < 4; i++) { v += a * n2(p); p *= 2.05; a *= 0.5; }
  return v;
}
float starField(vec3 d, float density, float tw) {
  vec2 uv = vec2(atan(d.z, d.x), asin(clamp(d.y, -1.0, 1.0))) * density;
  vec2 id = floor(uv), f = fract(uv) - 0.5;
  float r = h21(id);
  if (r < 0.965) return 0.0;
  float dist = length(f);
  float br = smoothstep(0.28, 0.02, dist) * (0.55 + 0.45 * sin(uTime * 1.8 + r * 62.0) * tw);
  return br * smoothstep(-0.05, 0.18, d.y);
}
void main() {
  vec3 d = normalize(vDir);
  if (uMode == 7 && uHasTex == 1) {
    vec2 uv = vec2(atan(d.z, d.x) / 6.2831853 + 0.5, 0.5 - asin(clamp(d.y, -1.0, 1.0)) / 3.14159265);
    vec3 tc = texture(uTex, uv).rgb * uFade;
    o = vec4(tc, 1.0);
    return;
  }
  float y = d.y;
  float hy = clamp(y, 0.0, 1.0);
  float az = atan(d.z, d.x);
  vec3 col = vec3(0.05, 0.08, 0.14);
  if (uMode == 1) {
    // 1: Twilight Aurora
    col = mix(vec3(0.08, 0.14, 0.28), vec3(0.02, 0.04, 0.11), pow(hy, 0.55));
    col = mix(col, vec3(0.18, 0.24, 0.36), exp(-abs(y) * 9.0) * 0.65);
    float band = sin(az * 2.2 + fbm(vec2(az * 1.4, uTime * 0.05)) * 4.5 + uTime * 0.14);
    float cur = exp(-pow((y - 0.26 - 0.10 * band) * 5.2, 2.0)) * smoothstep(0.02, 0.18, y);
    float shimmer = 0.55 + 0.45 * fbm(vec2(az * 4.0 + uTime * 0.08, y * 7.0 - uTime * 0.12));
    vec3 aur = mix(vec3(0.14, 0.92, 0.62), vec3(0.42, 0.35, 0.96), smoothstep(0.22, 0.55, y));
    col += aur * cur * shimmer * 0.85;
    col += vec3(0.85, 0.92, 1.0) * starField(d, 42.0, 1.0) * 0.75;
  } else if (uMode == 2) {
    // 2: Deep Space Nebula
    vec2 sp = vec2(az * 1.6, y * 2.4);
    float f1 = fbm(sp + vec2(0.0, uTime * 0.015));
    float f2 = fbm(sp * 2.1 + vec2(f1 * 1.8, -uTime * 0.01));
    col = vec3(0.02, 0.015, 0.055);
    col += vec3(0.48, 0.12, 0.62) * smoothstep(0.32, 0.82, f1) * 0.62;
    col += vec3(0.10, 0.58, 0.78) * smoothstep(0.40, 0.86, f2) * 0.52;
    col += vec3(0.95, 0.45, 0.65) * pow(max(0.0, f1 * f2), 2.2) * 0.55;
    col += vec3(0.92, 0.95, 1.0) * (starField(d, 48.0, 1.0) + starField(d, 84.0, 0.6) * 0.55);
  } else if (uMode == 3) {
    // 3: Golden Sunset
    vec3 zen = vec3(0.16, 0.13, 0.34);
    vec3 mid = vec3(0.76, 0.30, 0.38);
    vec3 hor = vec3(1.00, 0.62, 0.28);
    col = y < 0.0 ? mix(hor * 0.72, vec3(0.12, 0.09, 0.16), clamp(-y * 3.0, 0.0, 1.0))
                  : mix(mix(hor, mid, smoothstep(0.0, 0.28, y)), zen, smoothstep(0.22, 0.82, y));
    vec3 sunD = normalize(vec3(-0.35, 0.13, -0.92));
    float sd = max(0.0, dot(d, sunD));
    col += vec3(1.0, 0.82, 0.48) * pow(sd, 14.0) * 0.55;
    col += vec3(1.0, 0.96, 0.84) * smoothstep(0.9965, 0.9990, sd) * 1.4;
    float cl = fbm(vec2(az * 3.5 + uTime * 0.012, y * 10.0));
    col = mix(col, vec3(1.0, 0.74, 0.46), smoothstep(0.56, 0.78, cl) * smoothstep(0.02, 0.16, y) * smoothstep(0.45, 0.14, y) * 0.42);
  } else if (uMode == 4) {
    // 4: Alpine Dawn
    vec3 zen = vec3(0.13, 0.36, 0.68);
    vec3 mid = vec3(0.56, 0.66, 0.84);
    vec3 hor = vec3(0.98, 0.75, 0.62);
    col = y < 0.0 ? mix(hor * 0.78, vec3(0.20, 0.25, 0.34), clamp(-y * 3.2, 0.0, 1.0))
                  : mix(mix(hor, mid, smoothstep(0.0, 0.24, y)), zen, smoothstep(0.20, 0.85, y));
    vec3 sunD = normalize(vec3(0.42, 0.10, -0.90));
    col += vec3(1.0, 0.88, 0.72) * pow(max(0.0, dot(d, sunD)), 10.0) * 0.42;
    float cl = fbm(vec2(az * 2.8 - uTime * 0.01, y * 8.0));
    col = mix(col, vec3(1.0, 0.92, 0.88), smoothstep(0.58, 0.82, cl) * smoothstep(0.04, 0.22, y) * smoothstep(0.55, 0.22, y) * 0.38);
  } else if (uMode == 5) {
    // 5: Cyber Horizon
    vec3 zen = vec3(0.05, 0.02, 0.16);
    vec3 mid = vec3(0.24, 0.07, 0.42);
    vec3 hor = vec3(0.06, 0.78, 0.92);
    col = y < 0.0 ? mix(vec3(0.05, 0.42, 0.56), vec3(0.03, 0.02, 0.09), clamp(-y * 3.5, 0.0, 1.0))
                  : mix(mix(hor, mid, smoothstep(0.0, 0.22, y)), zen, smoothstep(0.18, 0.78, y));
    float neon = exp(-abs(y - 0.04) * 26.0);
    col += mix(vec3(0.96, 0.18, 0.66), vec3(0.10, 0.90, 1.0), 0.5 + 0.5 * sin(az * 2.0)) * neon * 0.65;
    col += vec3(0.85, 0.94, 1.0) * starField(d, 46.0, 1.0) * 0.75;
  } else {
    // 6: Starry Night (also fallback for mode 7 if no custom image)
    col = mix(vec3(0.06, 0.11, 0.22), vec3(0.015, 0.03, 0.08), pow(hy, 0.52));
    if (y < 0.0) col = mix(vec3(0.06, 0.11, 0.22), vec3(0.015, 0.02, 0.045), clamp(-y * 3.5, 0.0, 1.0));
    float mwBand = exp(-pow((d.x * 0.65 + d.y * 0.55 - 0.12) * 3.8, 2.0)) * smoothstep(-0.02, 0.20, y);
    float mwTex = fbm(vec2(az * 4.0, y * 5.0));
    col += vec3(0.20, 0.28, 0.46) * mwBand * mwTex * 0.72;
    col += vec3(0.92, 0.96, 1.0) * (starField(d, 46.0, 1.0) + starField(d, 86.0, 0.7) * 0.6);
  }
  if (uSrgb == 1) col = pow(max(col, vec3(0.0)), vec3(2.2));
  o = vec4(col * uFade, 1.0);
})";

static GLuint progLayer[2] = {0, 0};      // 0 film, 1 picture sheet
static struct { int kind = 0; float f[32]; } gLayer;
static void guardInit();
static struct { V3 p{0, 1.55f, 0}; Q4 q{0, 0, 0, 1}; } gHeadNow;
static GLuint progSteam[2] = {0, 0};
#include "steam_room.h"
static bool steamOwn(int panel, float &u, float &v) {
    if (panel >= NP) return false;
    const Panel &P = G.panels[panel];
    u = P.uw > 0 ? (float) P.uw / P.wpx : 1.f; v = P.uh > 0 ? (float) P.uh / P.hpx : 1.f;
    return true;
}
static SteamIn steamIn() {
    SteamIn in; in.head = gHeadNow.p; in.time = G.envTime;
    for (int i = 0; i < 2; i++) { const Hand &h = G.hands[i]; in.h[i] = {h.aimPos, h.aimRot, h.aimValid, h.trigger, h.thumbY}; }
    return in;
}
/** Panels of the shell that the Steam interface shows in its own way. */
static bool steamHides(int p) { return gSteam.on && p != 0 && p != 4 && p != 5 && p != 7; }
static GLuint progEnv, progPanel, progShape, progCtrl, progBlit, progXr, progVrBox, progSky;
static GLint uEnvVP, uEnvModel, uEnvSkinned, uEnvJ, uEnvTex, uEnvColor, uEnvFade, uEnvEye, uEnvStyle, uEnvSrgb;
static GLint uPanVP, uPanModel, uPanTex, uPanAlpha, uPanUV, uPanProxWhite;
static GLint uShVP, uShModel, uShMode, uShAlpha, uShRect, uShHot;
static GLint uCtVP, uCtModel, uCtTex, uCtEye, uCtTint, uCtMat, uCtAlpha, uCtPart;
static GLint uBlScale, uBlTex, uBlSrgb;
static GLint uXrMat, uXrUvBox, uXrTex, uXrLin;
static GLint uXrRoom = -1, uXrRoomTint = -1;
static GLint uVbTex, uVbAspect, uVbShift, uVbDistort, uVbLensOpt;
static GLint uSkyVP, uSkyEye, uSkyMode, uSkyTime, uSkyFade, uSkySrgb, uSkyHasTex, uSkyTex;
static constexpr int CURV_SEG = 36;
static float CURV_R_NORM = 1.28f;                       // changes only while a setup's screen is up (farScreen)
static float CURV_HALF_ANG = 0.5f / CURV_R_NORM;
static float curvUnit() { return CURV_R_NORM == 1.28f ? CURV_R_NORM / (2.f * CURV_R_NORM * sinf(CURV_HALF_ANG)) : CURV_R_NORM; }     // the radius of a window that is 1 wide
static void curvedMesh(float *cq) {
    const float rUnit = curvUnit();
    int k = 0;
    auto emit = [&](float u, float y, float v) {
        float th = (u - 0.5f) / CURV_R_NORM;
        cq[k++] = rUnit * sinf(th); cq[k++] = y; cq[k++] = rUnit * (1.f - cosf(th)); cq[k++] = u; cq[k++] = v;
    };
    for (int i = 0; i < CURV_SEG; i++) {
        float u0 = i / (float) CURV_SEG, u1 = (i + 1) / (float) CURV_SEG;
        emit(u0, -.5f, 1); emit(u1, -.5f, 1); emit(u1, .5f, 0);
        emit(u0, -.5f, 1); emit(u1, .5f, 0); emit(u0, .5f, 0);
    }
}
static GLuint quadVao, quadVbo, curvedVao, curvedVbo, dynVao, dynVbo, skyVao, skyVbo, tpArcVao, tpArcVbo;
static GLuint gCustomSkyTex = 0;
static int gCustomSkyGenLoaded = -1;

// ---------------------------------------------------------------- assets (M4P1 single-container + M4X1 stream decryption)
static AAssetManager *gAssets = nullptr;

static inline uint64_t fnv1a64(const char *path) {
    uint64_t h = 14695981039346656037ULL;
    for (const char *s = path; *s; ++s) { h ^= (uint8_t) *s; h *= 1099511628211ULL; }
    return h;
}

static void xorStreamInPlace(uint8_t *buf, size_t len, uint64_t seed) {
    uint64_t st = seed;
    size_t i = 0;
    while (i + 8 <= len) {
        st += 0x9E3779B97F4A7C15ULL;
        uint64_t z = st;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        z ^= (z >> 31);
        uint64_t v;
        memcpy(&v, buf + i, 8);
        v ^= z;
        memcpy(buf + i, &v, 8);
        i += 8;
    }
    if (i < len) {
        st += 0x9E3779B97F4A7C15ULL;
        uint64_t z = st;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        z ^= (z >> 31);
        for (size_t k = 0; i + k < len; k++) buf[i + k] ^= (uint8_t) (z >> (k * 8));
    }
}

struct PakEntry { uint64_t hash; uint64_t off; uint32_t len; uint32_t salt; };
static std::mutex gPakMtx;
static bool gPakChecked = false, gPakReady = false;
static int gPakFd = -1;
static off_t gPakBase = 0;
static std::vector<PakEntry> gPakToc;

static bool preadAll(int fd, void *dst, size_t n, off_t off) {
    uint8_t *p = (uint8_t *) dst;
    size_t done = 0;
    while (done < n) {
        ssize_t r = pread(fd, p + done, n - done, off + (off_t) done);
        if (r <= 0) return false;
        done += (size_t) r;
    }
    return true;
}

static void ensurePakInit() {
    if (gPakChecked) return;
    std::lock_guard<std::mutex> lk(gPakMtx);
    if (gPakChecked) return;
    gPakChecked = true;
    if (!gAssets) return;
    AAsset *a = AAssetManager_open(gAssets, "m.pak", AASSET_MODE_UNKNOWN);
    if (!a) return;
    off_t start = 0, len = 0;
    int fd = AAsset_openFileDescriptor(a, &start, &len);
    AAsset_close(a);
    if (fd < 0 || len < 16) { if (fd >= 0) close(fd); return; }
    uint8_t hdr[16];
    if (!preadAll(fd, hdr, 16, start) || memcmp(hdr, "M4P1", 4) != 0) { close(fd); return; }
    uint32_t count = 0, tocSalt = 0;
    memcpy(&count, hdr + 4, 4);
    memcpy(&tocSalt, hdr + 8, 4);
    if (count == 0 || count > 65536 || (off_t) (16 + (size_t) count * 24) > len) { close(fd); return; }
    std::vector<uint8_t> toc((size_t) count * 24);
    if (!preadAll(fd, toc.data(), toc.size(), start + 16)) { close(fd); return; }
    uint64_t tocSeed = 0x51A7F3C9D2E8B401ULL ^ ((uint64_t) tocSalt * 0x9E3779B97F4A7C15ULL);
    xorStreamInPlace(toc.data(), toc.size(), tocSeed);
    gPakToc.resize(count);
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *q = toc.data() + (size_t) i * 24;
        memcpy(&gPakToc[i].hash, q, 8);
        memcpy(&gPakToc[i].off, q + 8, 8);
        memcpy(&gPakToc[i].len, q + 16, 4);
        memcpy(&gPakToc[i].salt, q + 20, 4);
    }
    gPakFd = fd;
    gPakBase = start;
    gPakReady = true;
}

static bool readFromPak(const char *path, std::vector<uint8_t> &out) {
    ensurePakInit();
    if (!gPakReady || gPakFd < 0 || !path) return false;
    uint64_t h = fnv1a64(path);
    size_t lo = 0, hi = gPakToc.size();
    while (lo < hi) {
        size_t mid = lo + ((hi - lo) >> 1);
        if (gPakToc[mid].hash < h) lo = mid + 1;
        else hi = mid;
    }
    if (lo >= gPakToc.size() || gPakToc[lo].hash != h) return false;
    const PakEntry &e = gPakToc[lo];
    out.resize(e.len);
    if (e.len > 0) {
        if (!preadAll(gPakFd, out.data(), e.len, gPakBase + (off_t) e.off)) { out.clear(); return false; }
        uint64_t seed = h ^ ((uint64_t) e.salt * 0x9E3779B97F4A7C15ULL) ^ 0xA54FF53A5F1D36F1ULL;
        xorStreamInPlace(out.data(), e.len, seed);
    }
    return true;
}

static bool decodeM4X1(const char *path, const uint8_t *src, size_t len, std::vector<uint8_t> &dst) {
    if (len < 8 || memcmp(src, "M4X1", 4) != 0) return false;
    uint32_t salt = 0;
    memcpy(&salt, src + 4, 4);
    uint64_t h = fnv1a64(path);
    uint64_t st = h ^ ((uint64_t) salt * 0x9E3779B97F4A7C15ULL) ^ 0xA54FF53A5F1D36F1ULL;
    size_t pay = len - 8;
    dst.resize(pay);
    memcpy(dst.data(), src + 8, pay);
    xorStreamInPlace(dst.data(), pay, st);
    return true;
}

static std::vector<uint8_t> readAsset(const char *path) {
    std::vector<uint8_t> out;
    if (readFromPak(path, out)) return out;
    AAsset *a = AAssetManager_open(gAssets, path, AASSET_MODE_BUFFER);
    if (!a) { LOGE("missing asset %s", path); return out; }
    const uint8_t *buf = (const uint8_t *) AAsset_getBuffer(a);
    size_t len = (size_t) AAsset_getLength(a);
    if (!decodeM4X1(path, buf, len, out)) {
        out.resize(len);
        memcpy(out.data(), buf, len);
    }
    AAsset_close(a);
    return out;
}

// An asset mapped in place (supports M4P1 container, plain uncompressed assets, and M4X1-protected assets). A path that
// starts with '/' is a file instead (environments imported into the app's storage), mapped the same way.
struct AssetMap {
    AAsset *a = nullptr;
    void *mapped = nullptr;
    std::vector<uint8_t> dec;
    const uint8_t *p = nullptr;
    size_t n = 0;
    bool open(const char *path) {
        if (path[0] == '/') {
            int fd = ::open(path, O_RDONLY | O_CLOEXEC);
            if (fd < 0) { LOGE("missing file %s", path); return false; }
            struct stat st{};
            if (fstat(fd, &st) == 0 && st.st_size > 0) {
                mapped = mmap(nullptr, (size_t) st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
                if (mapped == MAP_FAILED) mapped = nullptr;
                else { p = (const uint8_t *) mapped; n = (size_t) st.st_size; }
            }
            ::close(fd);
            return p != nullptr;
        }
        if (readFromPak(path, dec)) {
            p = dec.data();
            n = dec.size();
            return true;
        }
        a = AAssetManager_open(gAssets, path, AASSET_MODE_BUFFER);
        if (!a) { LOGE("missing asset %s", path); return false; }
        const uint8_t *buf = (const uint8_t *) AAsset_getBuffer(a);
        size_t len = (size_t) AAsset_getLength(a);
        if (buf && decodeM4X1(path, buf, len, dec)) {
            AAsset_close(a);
            a = nullptr;
            p = dec.data();
            n = dec.size();
        } else {
            p = buf;
            n = len;
        }
        return p != nullptr;
    }
    ~AssetMap() {
        if (a) AAsset_close(a);
        if (mapped) munmap(mapped, n);
    }
};

// maxTex > 0 skips mip levels larger than that (environment thumbnails)
static void jniCheck();
static GLuint textureFromBitmap(jobject bmp, bool mips, bool repeat = false);
static GLuint loadKTX(const char *path, int maxTex) {
    AssetMap am;
    if (!am.open(path) || am.n < 12) return 0;
    if (memcmp(am.p, "\xABKTX 11", 7) != 0) {
        // Custom environments may ship PNG/JPG textures instead of KTX1: decode via Android BitmapFactory
        jstring jp = G.env->NewStringUTF(path);
        jobject bmp = G.env->CallObjectMethod(G.activity, G.mDecodeAsset, jp);
        jniCheck();
        G.env->DeleteLocalRef(jp);
        if (!bmp) return 0;
        GLuint t = textureFromBitmap(bmp, true, true);
        G.env->DeleteLocalRef(bmp);
        return t;
    }
    if (am.n < 64) return 0;
    uint32_t h[13];
    memcpy(h, am.p + 12, sizeof h);
    // h: endianness, glType, glTypeSize, glFormat, glInternalFormat, glBaseInternalFormat, w, h, depth, arrays, faces, mips, kv
    uint32_t glType = h[1], glFormat = h[3], glInternal = h[4], w = h[6], hgt = h[7], levels = std::max<uint32_t>(1, h[11]), kv = h[12];
    bool compressed = glType == 0;
    bool isAstc = (glInternal >= 0x93B0 && glInternal <= 0x93DD);
    if (compressed && isAstc && !G.astcSupported) {
        GLuint fb = 0;
        glGenTextures(1, &fb);
        glBindTexture(GL_TEXTURE_2D, fb);
        uint8_t px[4] = {42, 48, 58, 255};
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        return fb;
    }
    if (G.srgb && glInternal >= 0x93B0 && glInternal <= 0x93BD) glInternal += 0x20;   // ASTC -> sRGB ASTC
    int effMax = maxTex > 0 ? maxTex : G.maxTexSize;
    if (effMax > G.maxTexSize && G.maxTexSize > 0) effMax = G.maxTexSize;
    GLuint tex;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    size_t off = 64 + kv;
    int up = 0;
    for (uint32_t l = 0; l < levels && off + 4 <= am.n; l++) {
        uint32_t sz;
        memcpy(&sz, am.p + off, 4);
        off += 4;
        if (off + sz > am.n) break;
        uint32_t lw = std::max(1u, w >> l), lh = std::max(1u, hgt >> l);
        if (effMax <= 0 || (lw <= (uint32_t) effMax && lh <= (uint32_t) effMax) || l + 1 == levels) {
            if (compressed) glCompressedTexImage2D(GL_TEXTURE_2D, up, glInternal, lw, lh, 0, sz, am.p + off);
            else glTexImage2D(GL_TEXTURE_2D, up, glInternal, lw, lh, 0, glFormat, glType, am.p + off);
            up++;
        }
        off += (sz + 3) & ~3u;
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, std::max(0, up - 1));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, up > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    if (G.aniso) glTexParameterf(GL_TEXTURE_2D, 0x84FE, 4.0f);
    return tex;
}

// ---------------------------------------------------------------- home environments (V40S v2, tools/convert_env2.py)
// Same order as Shell.ENVS.
static const char *ENV_DIRS[] = {"winterlodge", "desert", "bubbles", "ryokan", "dome", "spacestation", "cybercity", "home1", "rift_void", "rift_home", "rift_theater", "steamvr_aurora"};
static const int N_ENVS = (int) (sizeof ENV_DIRS / sizeof ENV_DIRS[0]);
static const int MAX_ENVS = 256;   // built-in + unlimited imported (Shell.MAX_ENVS)
static std::string envDir(int i);   // built-in name, or an imported environment's full path (asks the shell)
static const int MAX_JOINTS = 96;
static GLuint gDummyJoints = 0;
static GLuint gWhiteTex = 0;

template<class T> static T rd(const uint8_t *&p) { T v; memcpy(&v, p, sizeof v); p += sizeof v; return v; }

struct Scene {
    struct Node { int parent, mesh, skin; V3 t; Q4 r; V3 s; };
    struct Prim { GLuint vao = 0, vbo = 0, ibo = 0; int count = 0, material = 0; bool skinned = false; bool isSky = false; float locMinR = 0.f, locMaxR = 0.f, locMinY = 0.f, locMaxY = 0.f; };
    struct Mat { int tex; int blend; float color[4]; };
    struct Skin { std::vector<int> joints; std::vector<M4> ibm; GLuint ubo = 0; };
    struct Chan { int node, path, interp, n, last; float clip; std::vector<float> times, values; };
    struct NavTri { V3 a, b, c, n; float minY, maxY; };
    static constexpr int NAV_GRID = 64;        // 1m cells covering [-32m, +32m] in X and Z
    static constexpr float NAV_HALF = 32.f;
    std::vector<Node> nodes;
    std::vector<int> order;                      // parents before children
    std::vector<std::vector<Prim>> meshes;
    std::vector<Mat> mats;
    std::vector<GLuint> textures;
    std::vector<std::string> texNames;
    std::vector<Skin> skins;
    std::vector<Chan> chans;
    std::vector<V3> T, S;
    std::vector<Q4> R;
    std::vector<M4> world;
    std::vector<NavTri> navFloors, navWalls;
    std::vector<std::vector<int>> floorGrid, wallGrid;
    float radius = 100;
    bool loaded = false;

    bool load(const char *dir, int maxTex);
    void animate(double time);                   // once per frame (both eyes use the result)
    void draw(const M4 &vp, float fade, bool skipSky = false, V3 eye = {0, 1.5f, 0}, int envStyle = 0) const;
    void destroy();
    bool rayFloor(V3 p0, V3 p1, float &bestT, V3 &hitP, V3 &hitN) const;
    bool rayWall(V3 p0, V3 p1, float &bestT, V3 &hitP, V3 &hitN) const;
};

static bool segTriHit(V3 p0, V3 p1, V3 a, V3 b, V3 c, float &tOut, V3 &hitOut) {
    V3 d = sub(p1, p0);
    V3 e1 = sub(b, a), e2 = sub(c, a);
    V3 h = cross(d, e2);
    float det = dot(e1, h);
    if (fabsf(det) < 1e-7f) return false;
    float invDet = 1.f / det;
    V3 s = sub(p0, a);
    float u = invDet * dot(s, h);
    if (u < -1e-4f || u > 1.0001f) return false;
    V3 q = cross(s, e1);
    float v = invDet * dot(d, q);
    if (v < -1e-4f || u + v > 1.0001f) return false;
    float t = invDet * dot(e2, q);
    if (t < 0.f || t > 1.f) return false;
    tOut = t;
    hitOut = add(p0, mul(d, t));
    return true;
}

static inline int navCell(float v) {
    int c = (int) floorf(v + Scene::NAV_HALF);
    return std::max(0, std::min(Scene::NAV_GRID - 1, c));
}

bool Scene::rayFloor(V3 p0, V3 p1, float &bestT, V3 &hitP, V3 &hitN) const {
    if (navFloors.empty() || floorGrid.empty()) return false;
    int x0 = navCell(std::min(p0.x, p1.x)), x1 = navCell(std::max(p0.x, p1.x));
    int z0 = navCell(std::min(p0.z, p1.z)), z1 = navCell(std::max(p0.z, p1.z));
    float yLo = std::min(p0.y, p1.y) - 0.05f, yHi = std::max(p0.y, p1.y) + 0.05f;
    bool hit = false;
    bestT = 2.f;
    for (int gz = z0; gz <= z1; gz++) {
        for (int gx = x0; gx <= x1; gx++) {
            const auto &bucket = floorGrid[gz * NAV_GRID + gx];
            for (int ti : bucket) {
                const NavTri &tr = navFloors[ti];
                if (tr.maxY < yLo || tr.minY > yHi) continue;
                float t; V3 hp;
                if (segTriHit(p0, p1, tr.a, tr.b, tr.c, t, hp) && t < bestT) {
                    bestT = t; hitP = hp; hitN = tr.n; hit = true;
                }
            }
        }
    }
    return hit;
}

bool Scene::rayWall(V3 p0, V3 p1, float &bestT, V3 &hitP, V3 &hitN) const {
    if (navWalls.empty() || wallGrid.empty()) return false;
    int x0 = navCell(std::min(p0.x, p1.x)), x1 = navCell(std::max(p0.x, p1.x));
    int z0 = navCell(std::min(p0.z, p1.z)), z1 = navCell(std::max(p0.z, p1.z));
    float yLo = std::min(p0.y, p1.y) - 0.02f, yHi = std::max(p0.y, p1.y) + 0.02f;
    bool hit = false;
    bestT = 2.f;
    for (int gz = z0; gz <= z1; gz++) {
        for (int gx = x0; gx <= x1; gx++) {
            const auto &bucket = wallGrid[gz * NAV_GRID + gx];
            for (int ti : bucket) {
                const NavTri &tr = navWalls[ti];
                if (tr.maxY < yLo || tr.minY > yHi) continue;
                float t; V3 hp;
                if (segTriHit(p0, p1, tr.a, tr.b, tr.c, t, hp) && t < bestT) {
                    bestT = t;
                    hitP = hp;
                    hitN = dot(tr.n, sub(p0, p1)) >= 0.f ? tr.n : mul(tr.n, -1.f);
                    hit = true;
                }
            }
        }
    }
    return hit;
}

bool Scene::load(const char *dir, int maxTex) {
    if (!dir || !dir[0]) return false;
    std::string base = dir[0] == '/' ? std::string(dir) : std::string("env/") + dir;
    AssetMap am;
    if (!am.open((base + "/scene.bin").c_str()) || am.n < 16 || memcmp(am.p, "V40S", 4)) { LOGE("bad scene %s", dir); return false; }
    const uint8_t *p = am.p + 4, *end = am.p + am.n;
    if (rd<uint32_t>(p) != 2) { LOGE("scene %s: unsupported version", dir); return false; }
    radius = rd<float>(p);
    uint32_t n = rd<uint32_t>(p);
    if (n > 200000 || p + (size_t) n * 56 > end) return false;
    nodes.resize(n);
    for (auto &nd: nodes) {
        nd.parent = rd<int32_t>(p);
        nd.t = {rd<float>(p), rd<float>(p), rd<float>(p)};
        nd.r = {rd<float>(p), rd<float>(p), rd<float>(p), rd<float>(p)};
        nd.s = {rd<float>(p), rd<float>(p), rd<float>(p)};
        nd.mesh = rd<int32_t>(p);
        nd.skin = rd<int32_t>(p);
    }
    struct RawPrimRef { int mesh, prim; const uint8_t *verts; uint32_t nv; const uint8_t *inds; uint32_t ni; };
    std::vector<RawPrimRef> navRaw;
    n = rd<uint32_t>(p);
    meshes.resize(n);
    for (uint32_t mi = 0; mi < n; mi++) {
        auto &m = meshes[mi];
        uint32_t np = rd<uint32_t>(p);
        for (uint32_t k = 0; k < np; k++) {
            if (p + 16 > end) { LOGE("scene %s truncated", dir); return false; }
            Prim pr;
            pr.material = (int) rd<uint32_t>(p);
            uint32_t nv = rd<uint32_t>(p), ni = rd<uint32_t>(p);
            pr.skinned = rd<uint32_t>(p) != 0;
            pr.count = (int) ni;
            GLsizei stride = (pr.skinned ? 13 : 5) * 4;
            if (p + (size_t) nv * stride + (size_t) ni * 4 > end) { LOGE("scene %s truncated", dir); return false; }
            const uint8_t *vPtr = p;
            {
                float mnR = 1e30f, mxR = 0.f, mnY = 1e30f, mxY = -1e30f;
                for (uint32_t v = 0; v < nv; v++) {
                    float vx, vy, vz;
                    memcpy(&vx, p + (size_t) v * stride + 0, 4);
                    memcpy(&vy, p + (size_t) v * stride + 4, 4);
                    memcpy(&vz, p + (size_t) v * stride + 8, 4);
                    float r = sqrtf(vx * vx + vy * vy + vz * vz);
                    if (r < mnR) mnR = r;
                    if (r > mxR) mxR = r;
                    if (vy < mnY) mnY = vy;
                    if (vy > mxY) mxY = vy;
                }
                pr.locMinR = nv ? mnR : 0.f;
                pr.locMaxR = mxR;
                pr.locMinY = nv ? mnY : 0.f;
                pr.locMaxY = nv ? mxY : 0.f;
            }
            glGenVertexArrays(1, &pr.vao);
            glBindVertexArray(pr.vao);
            glGenBuffers(1, &pr.vbo);
            glBindBuffer(GL_ARRAY_BUFFER, pr.vbo);
            glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr) nv * stride, p, GL_STATIC_DRAW);
            p += (size_t) nv * stride;
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (void *) 0);
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride, (void *) 12);
            if (pr.skinned) {
                glEnableVertexAttribArray(2);
                glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, stride, (void *) 20);
                glEnableVertexAttribArray(3);
                glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride, (void *) 36);
            }
            const uint8_t *iPtr = p;
            glGenBuffers(1, &pr.ibo);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, pr.ibo);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr) ni * 4, p, GL_STATIC_DRAW);
            p += (size_t) ni * 4;
            if (!pr.skinned && ni >= 3 && nv > 0) navRaw.push_back({(int) mi, (int) k, vPtr, nv, iPtr, ni});
            m.push_back(pr);
        }
    }
    glBindVertexArray(0);
    n = rd<uint32_t>(p);
    mats.resize(n);
    for (auto &m: mats) {
        m.tex = rd<int32_t>(p);
        m.blend = (int) rd<uint32_t>(p);
        for (float &c: m.color) c = rd<float>(p);
    }
    n = rd<uint32_t>(p);
    for (uint32_t i = 0; i < n && p < end; i++) {
        uint32_t l = rd<uint32_t>(p);
        if (p + l > end) return false;
        std::string name((const char *) p, l);
        p += l;
        texNames.push_back(name);
        textures.push_back(loadKTX((base + "/" + name).c_str(), maxTex));
    }
    n = rd<uint32_t>(p);
    skins.resize(n);
    for (auto &sk: skins) {
        uint32_t nj = rd<uint32_t>(p);
        if (p + (size_t) nj * 68 > end) return false;
        for (uint32_t j = 0; j < nj; j++) {
            int jn = rd<int32_t>(p);
            sk.joints.push_back(jn >= 0 && jn < (int) nodes.size() ? jn : -1);
            M4 m;
            memcpy(m.m, p, 64);
            p += 64;
            sk.ibm.push_back(m);
        }
        glGenBuffers(1, &sk.ubo);
        glBindBuffer(GL_UNIFORM_BUFFER, sk.ubo);
        glBufferData(GL_UNIFORM_BUFFER, MAX_JOINTS * 64, nullptr, GL_DYNAMIC_DRAW);
    }
    glBindBuffer(GL_UNIFORM_BUFFER, 0);
    n = rd<uint32_t>(p);
    chans.resize(n);
    for (auto &c: chans) {
        if (p + 20 > end) { chans.clear(); break; }
        c.node = rd<int32_t>(p);
        c.path = (int) rd<uint32_t>(p);
        c.interp = (int) rd<uint32_t>(p);
        c.clip = rd<float>(p);
        c.n = (int) rd<uint32_t>(p);
        c.last = 0;
        size_t comps = c.path == 1 ? 4 : 3;
        if (c.n < 0 || p + (size_t) c.n * (1 + comps) * 4 > end) { LOGE("scene %s: bad animation", dir); chans.clear(); break; }
        c.times.resize(c.n);
        memcpy(c.times.data(), p, (size_t) c.n * 4);
        p += (size_t) c.n * 4;
        c.values.resize((size_t) c.n * comps);
        memcpy(c.values.data(), p, c.values.size() * 4);
        p += c.values.size() * 4;
        if (c.node < 0 || c.node >= (int) nodes.size()) c.n = 0;
    }
    size_t nn = nodes.size();
    for (auto &nd: nodes) {
        if (nd.parent >= (int) nn) nd.parent = -1;
        if (nd.mesh >= (int) meshes.size()) nd.mesh = -1;
        if (nd.skin >= (int) skins.size()) nd.skin = -1;
    }
    std::vector<char> seen(nn, 0);
    std::vector<int> chain;
    order.clear();
    for (size_t i = 0; i < nn; i++) {
        chain.clear();
        for (int j = (int) i; j >= 0 && !seen[j]; j = nodes[j].parent) { chain.push_back(j); seen[j] = 1; }
        for (int c = (int) chain.size() - 1; c >= 0; c--) order.push_back(chain[c]);
    }
    T.resize(nn); S.resize(nn); R.resize(nn); world.resize(nn);
    loaded = true;
    animate(0);
    // Tag outer enclosing sky-dome shells so Custom Skyboxes (v54-v57) cleanly replace the backdrop without hiding room/cliff geometry
    for (size_t i = 0; i < nodes.size(); i++) {
        int mi = nodes[i].mesh;
        if (mi < 0 || mi >= (int) meshes.size()) continue;
        const M4 &wm = world[i];
        float sx = len(v3(wm.m[0], wm.m[1], wm.m[2]));
        float sy = len(v3(wm.m[4], wm.m[5], wm.m[6]));
        float sz = len(v3(wm.m[8], wm.m[9], wm.m[10]));
        float wsc = std::max(sx, std::max(sy, sz));
        for (Prim &pr : meshes[mi]) {
            float wMinR = pr.locMinR * wsc, wMaxR = pr.locMaxR * wsc;
            float wMaxY = pr.locMaxY * wsc + wm.m[13];
            float spanY = (pr.locMaxY - pr.locMinY) * wsc;
            bool texSky = false;
            if (pr.material >= 0 && pr.material < (int) mats.size()) {
                int ti = mats[pr.material].tex;
                if (ti >= 0 && ti < (int) texNames.size()) {
                    std::string lo = texNames[ti];
                    for (char &ch : lo) ch = (char) tolower((unsigned char) ch);
                    if (lo.find("sky") != std::string::npos || lo.find("aurora") != std::string::npos || lo.find("stars") != std::string::npos) texSky = true;
                }
            }
            if (wMinR > 22.f && wMaxY > 25.f && spanY > 40.f && wMaxR > 1e-3f) {
                if (texSky || ((wMinR / wMaxR) > 0.70f && spanY > 0.65f * wMaxR) || (wMaxR >= radius * 0.48f && spanY > 0.80f * wMaxR)) {
                    pr.isSky = true;
                }
            }
        }
    }
    // Build lightweight XZ spatial grid of static walkable floors & barrier walls for real environment teleportation
    if (maxTex == 0) {
        floorGrid.assign(NAV_GRID * NAV_GRID, {});
        wallGrid.assign(NAV_GRID * NAV_GRID, {});
        auto xformPt = [](const M4 &m, float x, float y, float z) -> V3 {
            return {m.m[0] * x + m.m[4] * y + m.m[8] * z + m.m[12],
                    m.m[1] * x + m.m[5] * y + m.m[9] * z + m.m[13],
                    m.m[2] * x + m.m[6] * y + m.m[10] * z + m.m[14]};
        };
        auto insertGrid = [](std::vector<std::vector<int>> &grid, int ti, float mnX, float mxX, float mnZ, float mxZ) {
            int x0 = navCell(mnX), x1 = navCell(mxX), z0 = navCell(mnZ), z1 = navCell(mxZ);
            if ((x1 - x0 + 1) * (z1 - z0 + 1) > 400) return; // skip huge outer vista planes
            for (int gz = z0; gz <= z1; gz++)
                for (int gx = x0; gx <= x1; gx++)
                    grid[gz * NAV_GRID + gx].push_back(ti);
        };
        for (size_t i = 0; i < nodes.size() && navFloors.size() + navWalls.size() < 200000; i++) {
            int mi = nodes[i].mesh;
            if (mi < 0 || mi >= (int) meshes.size() || nodes[i].skin >= 0) continue;
            const M4 &wm = world[i];
            for (const RawPrimRef &rp : navRaw) {
                if (rp.mesh != mi) continue;
                const Prim &pr = meshes[mi][rp.prim];
                if (pr.isSky) continue;
                // Skip pure alpha-blended decorative overlays (decals/foliage haze/light shafts)
                if (pr.material >= 0 && pr.material < (int) mats.size() && mats[pr.material].blend == 1) continue;
                uint32_t nt = rp.ni / 3;
                for (uint32_t t = 0; t < nt && navFloors.size() + navWalls.size() < 200000; t++) {
                    uint32_t i0, i1, i2;
                    memcpy(&i0, rp.inds + (size_t) t * 12 + 0, 4);
                    memcpy(&i1, rp.inds + (size_t) t * 12 + 4, 4);
                    memcpy(&i2, rp.inds + (size_t) t * 12 + 8, 4);
                    if (i0 >= rp.nv || i1 >= rp.nv || i2 >= rp.nv) continue;
                    float ax, ay, az, bx, by, bz, cx, cy, cz;
                    memcpy(&ax, rp.verts + (size_t) i0 * 20, 4); memcpy(&ay, rp.verts + (size_t) i0 * 20 + 4, 4); memcpy(&az, rp.verts + (size_t) i0 * 20 + 8, 4);
                    memcpy(&bx, rp.verts + (size_t) i1 * 20, 4); memcpy(&by, rp.verts + (size_t) i1 * 20 + 4, 4); memcpy(&bz, rp.verts + (size_t) i1 * 20 + 8, 4);
                    memcpy(&cx, rp.verts + (size_t) i2 * 20, 4); memcpy(&cy, rp.verts + (size_t) i2 * 20 + 4, 4); memcpy(&cz, rp.verts + (size_t) i2 * 20 + 8, 4);
                    V3 a = xformPt(wm, ax, ay, az), b = xformPt(wm, bx, by, bz), c = xformPt(wm, cx, cy, cz);
                    float mnX = std::min(a.x, std::min(b.x, c.x)), mxX = std::max(a.x, std::max(b.x, c.x));
                    float mnZ = std::min(a.z, std::min(b.z, c.z)), mxZ = std::max(a.z, std::max(b.z, c.z));
                    if (mxX < -NAV_HALF || mnX > NAV_HALF || mxZ < -NAV_HALF || mnZ > NAV_HALF) continue;
                    float mnY = std::min(a.y, std::min(b.y, c.y)), mxY = std::max(a.y, std::max(b.y, c.y));
                    V3 cr = cross(sub(b, a), sub(c, a));
                    float cl = len(cr);
                    if (cl < 1e-4f) continue;
                    V3 nrm = mul(cr, 1.f / cl);
                    if (fabsf(nrm.y) > 0.62f) {
                        if (mnY >= -2.5f && mxY <= 3.6f) {
                            if (nrm.y < 0.f) nrm = mul(nrm, -1.f);
                            int ti = (int) navFloors.size();
                            navFloors.push_back({a, b, c, nrm, mnY, mxY});
                            insertGrid(floorGrid, ti, mnX, mxX, mnZ, mxZ);
                        }
                    } else if ((mxY - mnY) >= 0.14f && mxY >= 0.28f && mnY <= 2.4f) {
                        int ti = (int) navWalls.size();
                        navWalls.push_back({a, b, c, nrm, mnY, mxY});
                        insertGrid(wallGrid, ti, mnX, mxX, mnZ, mxZ);
                    }
                }
            }
        }
        LOGI("nav %s: %zu floor tris, %zu wall tris", dir, navFloors.size(), navWalls.size());
    }
    LOGI("environment %s: %zu nodes, %zu meshes, %zu textures, %zu skins, radius %.0f m", dir, nn, meshes.size(), textures.size(), skins.size(), radius);
    return true;
}

void Scene::animate(double time) {
    if (!loaded) return;
    size_t nn = nodes.size();
    for (size_t i = 0; i < nn; i++) { T[i] = nodes[i].t; R[i] = nodes[i].r; S[i] = nodes[i].s; }
    for (auto &c: chans) {
        if (c.n <= 0) continue;
        float t = c.clip > 0 ? (float) fmod(time, (double) c.clip) : 0.f;
        int k = c.last;
        if (k >= c.n || c.times[k] > t) k = 0;
        while (k + 1 < c.n && c.times[k + 1] <= t) k++;
        c.last = k;
        int k2 = std::min(k + 1, c.n - 1);
        float span = c.times[k2] - c.times[k];
        float f = (c.interp == 1 || span <= 0) ? 0.f : std::max(0.f, std::min(1.f, (t - c.times[k]) / span));
        if (c.path == 1) {
            const float *a = &c.values[(size_t) k * 4], *b = &c.values[(size_t) k2 * 4];
            R[c.node] = qnlerp({a[0], a[1], a[2], a[3]}, {b[0], b[1], b[2], b[3]}, f);
        } else {
            const float *a = &c.values[(size_t) k * 3], *b = &c.values[(size_t) k2 * 3];
            V3 v = {a[0] + (b[0] - a[0]) * f, a[1] + (b[1] - a[1]) * f, a[2] + (b[2] - a[2]) * f};
            if (c.path == 0) T[c.node] = v; else S[c.node] = v;
        }
    }
    for (int i: order) {
        M4 local = trs(T[i], R[i], S[i]);
        int par = nodes[i].parent;
        world[i] = par >= 0 ? mmul(world[par], local) : local;
    }
    M4 jm[MAX_JOINTS];
    for (auto &sk: skins) {
        size_t nj = std::min<size_t>(MAX_JOINTS, sk.joints.size());
        for (size_t j = 0; j < nj; j++) jm[j] = sk.joints[j] >= 0 ? mmul(world[sk.joints[j]], sk.ibm[j]) : ident();
        glBindBuffer(GL_UNIFORM_BUFFER, sk.ubo);
        if (nj) glBufferSubData(GL_UNIFORM_BUFFER, 0, (GLsizeiptr) (nj * 64), jm);
    }
    glBindBuffer(GL_UNIFORM_BUFFER, 0);
}

void Scene::draw(const M4 &vp, float fade, bool skipSky, V3 eye, int envStyle) const {
    if (!loaded) return;
    glUseProgram(progEnv);
    glUniformMatrix4fv(uEnvVP, 1, GL_FALSE, vp.m);
    glUniform1f(uEnvFade, fade);
    glUniform3f(uEnvEye, eye.x, eye.y, eye.z);
    glUniform1i(uEnvStyle, envStyle);
    glUniform1i(uEnvSrgb, G.srgb ? 1 : 0);
    glUniform1i(uEnvTex, 0);
    glActiveTexture(GL_TEXTURE0);
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 0) { glDisable(GL_BLEND); glDepthMask(GL_TRUE); }
        else { glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); glDepthMask(GL_FALSE); }
        for (size_t i = 0; i < nodes.size(); i++) {
            int mi = nodes[i].mesh;
            if (mi < 0) continue;
            for (const Prim &pr: meshes[mi]) {
                if (skipSky && pr.isSky) continue;
                if (pr.material < 0 || pr.material >= (int) mats.size()) continue;
                const Mat &mat = mats[pr.material];
                if (mat.color[3] < 0.01f) continue;
                if ((mat.blend == 1) != (pass == 1)) continue;
                int sk = nodes[i].skin;
                bool skinned = pr.skinned && sk >= 0;
                glUniformMatrix4fv(uEnvModel, 1, GL_FALSE, world[i].m);
                glUniform1i(uEnvSkinned, skinned ? 1 : 0);
                glBindBufferBase(GL_UNIFORM_BUFFER, 0, skinned ? skins[sk].ubo : gDummyJoints);
                glUniform4fv(uEnvColor, 1, mat.color);
                glBindTexture(GL_TEXTURE_2D, mat.tex >= 0 && mat.tex < (int) textures.size() ? textures[mat.tex] : gWhiteTex);
                glBindVertexArray(pr.vao);
                if (!pr.skinned) { glVertexAttrib4f(2, 0, 0, 0, 0); glVertexAttrib4f(3, 0, 0, 0, 0); }
                glDrawElements(GL_TRIANGLES, pr.count, GL_UNSIGNED_INT, 0);
            }
        }
    }
    glDepthMask(GL_TRUE);
    glBindVertexArray(0);
}

void Scene::destroy() {
    for (auto &m: meshes)
        for (auto &pr: m) {
            if (pr.vao) glDeleteVertexArrays(1, &pr.vao);
            if (pr.vbo) glDeleteBuffers(1, &pr.vbo);
            if (pr.ibo) glDeleteBuffers(1, &pr.ibo);
        }
    for (GLuint t: textures) if (t) glDeleteTextures(1, &t);
    for (auto &sk: skins) if (sk.ubo) glDeleteBuffers(1, &sk.ubo);
    *this = Scene();
}

static Scene gEnv;
static Scene gEntity01;
static bool gEntity01Tried = false;
static V3 gEntity01Pos = {0.f, 0.f, 0.f};
static float gEntity01Yaw = 0.f;          // the home environment being shown
static int gEnvCur = -1;
static float gEnvFade = 1;  // fades out, swaps and fades back in when the home environment changes

// ---------------------------------------------------------------- programs / geometry
struct SV { float x, y, z, u, v, r, g, b, a; };

static void initGL() {
    progEnv = program(ENV_VS, ENV_FS);
    uEnvVP = glGetUniformLocation(progEnv, "uVP");
    uEnvModel = glGetUniformLocation(progEnv, "uModel");
    uEnvSkinned = glGetUniformLocation(progEnv, "uSkinned");
    uEnvJ = glGetUniformLocation(progEnv, "uJ");
    uEnvTex = glGetUniformLocation(progEnv, "uTex");
    uEnvColor = glGetUniformLocation(progEnv, "uColor");
    uEnvFade = glGetUniformLocation(progEnv, "uFade");
    uEnvEye = glGetUniformLocation(progEnv, "uEnvEye");
    uEnvStyle = glGetUniformLocation(progEnv, "uEnvStyle");
    uEnvSrgb = glGetUniformLocation(progEnv, "uEnvSrgb");
    GLuint jb = glGetUniformBlockIndex(progEnv, "Joints");
    if (jb != GL_INVALID_INDEX) glUniformBlockBinding(progEnv, jb, 0);
    {
        std::vector<M4> id(MAX_JOINTS, ident());
        glGenBuffers(1, &gDummyJoints);
        glBindBuffer(GL_UNIFORM_BUFFER, gDummyJoints);
        glBufferData(GL_UNIFORM_BUFFER, MAX_JOINTS * 64, id.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_UNIFORM_BUFFER, 0);
        uint32_t wp = 0xFFFFFFFFu;
        glGenTextures(1, &gWhiteTex);
        glBindTexture(GL_TEXTURE_2D, gWhiteTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &wp);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    progPanel = program(PANEL_VS, PANEL_FS);
    uPanVP = glGetUniformLocation(progPanel, "uVP");
    uPanModel = glGetUniformLocation(progPanel, "uModel");
    uPanTex = glGetUniformLocation(progPanel, "uTex");
    uPanAlpha = glGetUniformLocation(progPanel, "uAlpha");
    uPanUV = glGetUniformLocation(progPanel, "uUV");
    uPanProxWhite = glGetUniformLocation(progPanel, "uProxWhite");
    progShape = program(SHAPE_VS, SHAPE_FS);
    uShVP = glGetUniformLocation(progShape, "uVP");
    uShModel = glGetUniformLocation(progShape, "uModel");
    uShMode = glGetUniformLocation(progShape, "uMode");
    uShAlpha = glGetUniformLocation(progShape, "uAlpha");
    uShRect = glGetUniformLocation(progShape, "uRect");
    uShHot  = glGetUniformLocation(progShape, "uHot");
    progCtrl = program(CTRL_VS, CTRL_FS);
    uCtVP = glGetUniformLocation(progCtrl, "uVP");
    uCtModel = glGetUniformLocation(progCtrl, "uModel");
    uCtTex = glGetUniformLocation(progCtrl, "uTex");
    uCtEye = glGetUniformLocation(progCtrl, "uEye");
    uCtTint = glGetUniformLocation(progCtrl, "uTint");
    uCtMat = glGetUniformLocation(progCtrl, "uMat");
    uCtAlpha = glGetUniformLocation(progCtrl, "uAlpha");
    uCtPart = glGetUniformLocation(progCtrl, "uPart");
    progBlit = program(BLIT_VS, BLIT_FS);
    uBlScale = glGetUniformLocation(progBlit, "uScale");
    uBlTex = glGetUniformLocation(progBlit, "uTex");
    uBlSrgb = glGetUniformLocation(progBlit, "uSrgb");
    progXr = program(XR_VS, XR_FS);
    guardInit();
    {
        std::string film = std::string("#version 300 es\n#extension GL_OES_EGL_image_external_essl3 : require\n#define LAYER_SAMPLER samplerExternalOES\n"
                                       "#define LAYER_READ vec4(texture(uTex, (uTexMat * vec4(st.x, 1.0 - st.y, 0.0, 1.0)).xy).rgb, 1.0)\n") + LAYER_FS_BODY;
        std::string sheet = std::string("#version 300 es\nprecision highp float;\n#define LAYER_SAMPLER sampler2D\n#define LAYER_READ texture(uTex, st)\n") + LAYER_FS_BODY;
        progLayer[0] = program(PANEL_VS, film.c_str());
        progLayer[1] = program(PANEL_VS, sheet.c_str());
        progSteam[0] = program(STEAM_VS, STEAM_FS);
        progSteam[1] = program(STEAM_VS, STEAM_OWN_FS);
    }
    uXrMat = glGetUniformLocation(progXr, "uTexMat");
    uXrUvBox = glGetUniformLocation(progXr, "uUvBox");
    uXrTex = glGetUniformLocation(progXr, "uTex");
    uXrLin = glGetUniformLocation(progXr, "uLinearize");
    uXrRoom = glGetUniformLocation(progXr, "uRoom");
    uXrRoomTint = glGetUniformLocation(progXr, "uRoomTint");
    progVrBox = program(VRBOX_VS, VRBOX_FS);
    uVbTex = glGetUniformLocation(progVrBox, "uTex");
    uVbAspect = glGetUniformLocation(progVrBox, "uAspect");
    uVbShift = glGetUniformLocation(progVrBox, "uLensShift");
    uVbDistort = glGetUniformLocation(progVrBox, "uDistort");
    uVbLensOpt = glGetUniformLocation(progVrBox, "uLensOpt");
    progSky = program(SKY_VS, SKY_FS);
    uSkyVP = glGetUniformLocation(progSky, "uVP");
    uSkyEye = glGetUniformLocation(progSky, "uEye");
    uSkyMode = glGetUniformLocation(progSky, "uMode");
    uSkyTime = glGetUniformLocation(progSky, "uTime");
    uSkyFade = glGetUniformLocation(progSky, "uFade");
    uSkySrgb = glGetUniformLocation(progSky, "uSrgb");
    uSkyHasTex = glGetUniformLocation(progSky, "uHasTex");
    uSkyTex = glGetUniformLocation(progSky, "uTex");
    glGenTextures(1, &G.gpuLayerTex);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, G.gpuLayerTex);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenTextures(1, &G.steamTex);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, G.steamTex);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenTextures(1, &G.xrExtTex);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, G.xrExtTex);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, 0);
    if (!G.xrMode) {
        glGenTextures(1, &G.phonePtTex);
        glBindTexture(GL_TEXTURE_EXTERNAL_OES, G.phonePtTex);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_EXTERNAL_OES, 0);
        if (G.mPhonePtInit) {
            G.env->CallVoidMethod(G.activity, G.mPhonePtInit, (jint) G.phonePtTex);
            jniCheck();
        }
    }
    glGenTextures(1, &G.xrTagTex);
    glBindTexture(GL_TEXTURE_2D, G.xrTagTex);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 1, 1);
    glBindTexture(GL_TEXTURE_2D, 0);
    glGenFramebuffers(1, &G.xrTagFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, G.xrTagFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, G.xrTagTex, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (G.mWebXrInit) {
        G.env->CallVoidMethod(G.activity, G.mWebXrInit, (jint) G.xrExtTex);
        jniCheck();
    }

    float quad[] = {-.5f, -.5f, 0, 0, 1, .5f, -.5f, 0, 1, 1, .5f, .5f, 0, 1, 0,
                    -.5f, -.5f, 0, 0, 1, .5f, .5f, 0, 1, 0, -.5f, .5f, 0, 0, 0};
    glGenVertexArrays(1, &quadVao);
    glBindVertexArray(quadVao);
    glGenBuffers(1, &quadVbo);
    glBindBuffer(GL_ARRAY_BUFFER, quadVbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 20, (void *) 0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 20, (void *) 12);
    {   // 36-segment true circular-cylinder curved quad matching Quest v41/v44 curved windows
        float cq[CURV_SEG * 6 * 5];
        curvedMesh(cq);
        glGenVertexArrays(1, &curvedVao);
        glBindVertexArray(curvedVao);
        glGenBuffers(1, &curvedVbo);
        glBindBuffer(GL_ARRAY_BUFFER, curvedVbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof cq, cq, GL_DYNAMIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 20, (void *) 0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 20, (void *) 12);
    }

    glGenVertexArrays(1, &dynVao);
    glBindVertexArray(dynVao);
    glGenBuffers(1, &dynVbo);
    glBindBuffer(GL_ARRAY_BUFFER, dynVbo);
    glBufferData(GL_ARRAY_BUFFER, 64 * sizeof(SV), nullptr, GL_DYNAMIC_DRAW);
    for (int i = 0; i < 3; i++) glEnableVertexAttribArray(i);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(SV), (void *) 0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(SV), (void *) 12);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(SV), (void *) 20);

    // Immutable unit cube for Custom Skybox (v54-v57)
    static const float skyCube[] = {
        -1,-1,-1,  1,-1,-1,  1, 1,-1,  -1,-1,-1,  1, 1,-1, -1, 1,-1,
        -1,-1, 1,  1, 1, 1,  1,-1, 1,  -1,-1, 1, -1, 1, 1,  1, 1, 1,
        -1,-1,-1, -1, 1, 1, -1,-1, 1,  -1,-1,-1, -1, 1,-1, -1, 1, 1,
         1,-1,-1,  1,-1, 1,  1, 1, 1,   1,-1,-1,  1, 1, 1,  1, 1,-1,
        -1, 1,-1,  1, 1,-1,  1, 1, 1,  -1, 1,-1,  1, 1, 1, -1, 1, 1,
        -1,-1,-1,  1,-1, 1,  1,-1,-1,  -1,-1,-1, -1,-1, 1,  1,-1, 1
    };
    glGenVertexArrays(1, &skyVao);
    glBindVertexArray(skyVao);
    glGenBuffers(1, &skyVbo);
    glBindBuffer(GL_ARRAY_BUFFER, skyVbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof skyCube, skyCube, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 12, (void *) 0);

    // Dedicated VAO/VBO for v57 Free-Form Teleport arc + landing ring (zero Adreno dynVbo hazard!)
    glGenVertexArrays(1, &tpArcVao);
    glBindVertexArray(tpArcVao);
    glGenBuffers(1, &tpArcVbo);
    glBindBuffer(GL_ARRAY_BUFFER, tpArcVbo);
    glBufferData(GL_ARRAY_BUFFER, 1024 * sizeof(SV), nullptr, GL_DYNAMIC_DRAW);
    for (int i = 0; i < 3; i++) glEnableVertexAttribArray(i);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(SV), (void *) 0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(SV), (void *) 12);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(SV), (void *) 20);
    glBindVertexArray(0);
}

// ---------------------------------------------------------------- JNI bridge
static void jniCheck();
static std::string envDir(int i) {
    if (i >= 0 && i < N_ENVS) return ENV_DIRS[i];
    jstring js = (jstring) G.env->CallObjectMethod(G.activity, G.mEnvPath, (jint) i);
    jniCheck();
    std::string out;
    if (js) {
        const char *c = G.env->GetStringUTFChars(js, nullptr);
        if (c) { out = c; G.env->ReleaseStringUTFChars(js, c); }
        G.env->DeleteLocalRef(js);
    }
    return out;
}

static void jniCheck() {
    if (G.env->ExceptionCheck()) { G.env->ExceptionDescribe(); G.env->ExceptionClear(); }
}


static void initJni() {
    G.app->activity->vm->AttachCurrentThread(&G.env, nullptr);
    G.activity = G.app->activity->clazz;
    jclass c = G.env->GetObjectClass(G.activity);
    G.mPanelSpecs = G.env->GetMethodID(c, "panelSpecs", "()[F");
    G.mFrame = G.env->GetMethodID(c, "frame", "(FF)[F");
    G.mPointer = G.env->GetMethodID(c, "pointer", "(IFFZF)I");
    G.mMenu = G.env->GetMethodID(c, "menuButton", "()V");
    G.mBack = G.env->GetMethodID(c, "backButton", "()V");
    G.mPad = G.env->GetMethodID(c, "padButton", "(I)V");
    G.mSticks = G.env->GetMethodID(c, "padSticks", "(FFFFII)V");
    G.mUploads = G.env->GetMethodID(c, "takeUploads", "([I)I");
    G.mFront = G.env->GetMethodID(c, "frontPixels", "(I)[I");
    G.mOnThumb = G.env->GetMethodID(c, "onEnvThumb", "(I[BII)V");
    G.mInitEnv = G.env->GetMethodID(c, "initialEnv", "()I");
    G.mDebugOpen = G.env->GetMethodID(c, "debugOpen", "(Ljava/lang/String;)V");
    G.mResize = G.env->GetMethodID(c, "resizeWindow", "(III)V");
    G.mFocus = G.env->GetMethodID(c, "focusChanged", "(Z)V");
    G.mEnvPath = G.env->GetMethodID(c, "envPath", "(I)Ljava/lang/String;");
    G.mPtAvail = G.env->GetMethodID(c, "setPassthroughAvailable", "(Z)V");
    G.mDecodeAsset = G.env->GetMethodID(c, "decodeAsset", "(Ljava/lang/String;)Landroid/graphics/Bitmap;");
    G.mOnPhoto = G.env->GetMethodID(c, "onPhoto", "([BII)V");
    G.mOnShareFrame = G.env->GetMethodID(c, "onShareFrame", "([BII)V");
    G.mRecSurface = G.env->GetMethodID(c, "getRecordSurface", "()Landroid/view/Surface;");
    G.mRecReleased = G.env->GetMethodID(c, "onRecordSurfaceReleased", "()V");
    G.mSwap = G.env->GetMethodID(c, "swapWindows", "(II)V");
    G.mSolid = G.env->GetMethodID(c, "solidRects", "()[F");
    G.mSpatial = G.env->GetMethodID(c, "onSpatial", "(FFFFFFFFF)V");
    G.mWebXrInit = G.env->GetMethodID(c, "initWebXrTex", "(I)V");
    G.mWebXrTick = G.env->GetMethodID(c, "onWebXrTick", "(I[F[F)I");
    G.mCtrlBat = G.env->GetMethodID(c, "onControllerBattery", "(II)V");
    G.mMirrorClick = G.env->GetMethodID(c, "onMirrorEvent", "(I)V");
    G.mRefreshRate = G.env->GetMethodID(c, "onRefreshRate", "(F)V");
    G.mDirectTouch = G.env->GetMethodID(c, "setDirectTouch", "(Z)V");
    G.mHasOpenXr = G.env->GetMethodID(c, "hasOpenXrRuntime", "()Z");
    G.mSetPhoneMode = G.env->GetMethodID(c, "setPhoneMode", "(Z)V");
    G.mOnAvatarPortrait = G.env->GetMethodID(c, "onAvatarPortrait", "([III)V");
    G.mPhonePtInit = G.env->GetMethodID(c, "initPhonePtTex", "(I)V");
    G.mPhonePtTick = G.env->GetMethodID(c, "onPhonePtTick", "([F)Z");
    G.mGpuLayer = G.env->GetMethodID(c, "onGpuLayer", "(IZ[F)I");
    jfloatArray gla = G.env->NewFloatArray(32);
    G.gpuLayerArr = (jfloatArray) G.env->NewGlobalRef(gla);
    G.env->DeleteLocalRef(gla);
    G.mSteamLayers = G.env->GetMethodID(c, "onSteamLayers", "(IZ[F)I");
    jfloatArray sla = G.env->NewFloatArray(18 + STEAM_N * STEAM_MAX);
    G.steamArr = (jfloatArray) G.env->NewGlobalRef(sla);
    G.env->DeleteLocalRef(sla);
    jfloatArray xpa = G.env->NewFloatArray(73);
    G.xrPoseArr = (jfloatArray) G.env->NewGlobalRef(xpa);
    G.env->DeleteLocalRef(xpa);
    jfloatArray xma = G.env->NewFloatArray(16);
    G.xrMatArr = (jfloatArray) G.env->NewGlobalRef(xma);
    G.env->DeleteLocalRef(xma);
    jniCheck();
}

static GLuint textureFromBitmap(jobject bmp, bool mips, bool repeat) {
    AndroidBitmapInfo info;
    if (!bmp || AndroidBitmap_getInfo(G.env, bmp, &info) != 0) return 0;
    void *px = nullptr;
    if (AndroidBitmap_lockPixels(G.env, bmp, &px) != 0) return 0;
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    int levels = 1;
    if (mips) for (int m = std::max(info.width, info.height); m > 1; m >>= 1) levels++;
    glTexStorage2D(GL_TEXTURE_2D, levels, G.srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, info.width, info.height);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, info.stride / 4);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, info.width, info.height, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    AndroidBitmap_unlockPixels(G.env, bmp);
    if (mips) glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mips ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    if (repeat && G.aniso) glTexParameterf(GL_TEXTURE_2D, 0x84FE, 4.0f);
    return t;
}

static void initPanels() {
    jfloatArray a = (jfloatArray) G.env->CallObjectMethod(G.activity, G.mPanelSpecs);
    jniCheck();
    if (!a || G.env->GetArrayLength(a) < NP * 4) {
        if (a) G.env->DeleteLocalRef(a);
        return;
    }
    float s[NP * 4];
    G.env->GetFloatArrayRegion(a, 0, NP * 4, s);
    G.env->DeleteLocalRef(a);
    for (int i = 0; i < NP; i++) {
        Panel &p = G.panels[i];
        p.wpx = (int) s[i * 4];
        p.hpx = (int) s[i * 4 + 1];
        p.wm = s[i * 4 + 2];
        p.hm = s[i * 4 + 3];
        p.levels = 1;
        for (int m = std::max(p.wpx, p.hpx); m > 1; m >>= 1) p.levels++;
        glGenTextures(1, &p.tex);
        glBindTexture(GL_TEXTURE_2D, p.tex);
        glTexStorage2D(GL_TEXTURE_2D, p.levels, G.srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, p.wpx, p.hpx);
        {   // Zero-initialize GPU storage so un-uploaded transparent rows (e.g. P_TOAST) never show garbage pixels
            std::vector<uint8_t> zeros((size_t) p.wpx * p.hpx * 4, 0);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, p.wpx, p.hpx, GL_RGBA, GL_UNSIGNED_BYTE, zeros.data());
            glGenerateMipmap(GL_TEXTURE_2D);
        }
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        if (G.aniso) glTexParameterf(GL_TEXTURE_2D, 0x84FE, 4.0f);
        jobject fa = G.env->CallObjectMethod(G.activity, G.mFront, i);
        jniCheck();
        G.front[i] = fa ? G.env->NewGlobalRef(fa) : nullptr;
        if (fa) G.env->DeleteLocalRef(fa);
    }
    jintArray rows = G.env->NewIntArray(NP * 2);
    G.rows = (jintArray) G.env->NewGlobalRef(rows);
    G.env->DeleteLocalRef(rows);
}

static GLuint gStoreHeroTex = 0;
static int gStoreHeroW = 0, gStoreHeroH = 0;
static std::mutex gStoreHeroMtx;
static std::vector<uint32_t> gStoreHeroPending;
static int gStoreHeroPendW = 0, gStoreHeroPendH = 0;
static bool gStoreHeroDirty = false;
static float gStoreHeroAlpha = 0.f;

static void uploadStoreHero() {
    std::vector<uint32_t> px;
    int w = 0, h = 0;
    {
        std::lock_guard<std::mutex> lk(gStoreHeroMtx);
        if (!gStoreHeroDirty) return;
        gStoreHeroDirty = false;
        px.swap(gStoreHeroPending);
        w = gStoreHeroPendW;
        h = gStoreHeroPendH;
    }
    if (px.empty() || w <= 0 || h <= 0) return;
    if (!gStoreHeroTex || w != gStoreHeroW || h != gStoreHeroH) {
        if (gStoreHeroTex) glDeleteTextures(1, &gStoreHeroTex);
        glGenTextures(1, &gStoreHeroTex);
        glBindTexture(GL_TEXTURE_2D, gStoreHeroTex);
        int levels = 1;
        for (int m = std::max(w, h); m > 1; m >>= 1) levels++;
        glTexStorage2D(GL_TEXTURE_2D, levels, G.srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, w, h);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        if (G.aniso) glTexParameterf(GL_TEXTURE_2D, 0x84FE, 4.0f);
        gStoreHeroW = w;
        gStoreHeroH = h;
    } else {
        glBindTexture(GL_TEXTURE_2D, gStoreHeroTex);
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    glGenerateMipmap(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, 0);
}

// The shell draws on its own thread and publishes finished panels into int[] arrays; only the rows that
// changed since the last upload are sent to the GPU.
// Mipmap regeneration on 1920x1280 textures is deferred until a panel stops scrolling/animating (>= 120ms idle)
// so Adreno 650 never stalls the render pipeline during menu scrolling and UI animations.
static void uploadPanels() {
    uploadStoreHero();
    double nowMs = upMs();
    jint mask = G.env->CallIntMethod(G.activity, G.mUploads, G.rows);
    jniCheck();
    if (mask) {
        jint rows[NP * 2];
        G.env->GetIntArrayRegion(G.rows, 0, NP * 2, rows);
        for (int i = 0; i < NP; i++) {
            if (!(mask & (1 << i)) || !G.front[i]) continue;
            Panel &p = G.panels[i];
            int y0 = std::max(0, (int) rows[i * 2]), y1 = std::min(p.hpx - 1, (int) rows[i * 2 + 1]);
            if (y1 < y0) continue;
            bool uploaded = false;
            G.env->MonitorEnter(G.front[i]);
            void *px = G.env->GetPrimitiveArrayCritical((jarray) G.front[i], nullptr);
            if (px) {
                glBindTexture(GL_TEXTURE_2D, p.tex);
                glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
                glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, y0, p.wpx, y1 - y0 + 1, GL_RGBA, GL_UNSIGNED_BYTE,
                                (const uint8_t *) px + (size_t) y0 * p.wpx * 4);
                G.env->ReleasePrimitiveArrayCritical((jarray) G.front[i], px, JNI_ABORT);
                uploaded = true;
            }
            G.env->MonitorExit(G.front[i]);
            if (uploaded) {
                p.lastUploadMs = nowMs;
                if (p.wpx * p.hpx >= 512 * 512) {
                    // Always defer glGenerateMipmap on large panels so opening/closing/scrolling NEVER stutters on frame 1!
                    if (!p.linearOnly) {
                        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                        p.linearOnly = true;
                    }
                    p.mipDirty = true;
                } else {
                    if (p.linearOnly) {
                        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
                        p.linearOnly = false;
                    }
                    glGenerateMipmap(GL_TEXTURE_2D);
                    p.mipDirty = false;
                }
            }
        }
    }
    // Restore crisp trilinear mipmaps once idle (>= 180ms) and NO window open/close animation is moving (max 1 panel/frame!)
    bool anyWindowAnim = false;
    for (int wp : {P_MAIN, P_LEFT, P_RIGHT, P_KEY, P_DOCK, P_CALL}) {
        float a = G.panels[wp].alpha;
        if (a > 0.01f && a < 0.99f) { anyWindowAnim = true; break; }
    }
    if (!anyWindowAnim) {
        for (int i = 0; i < NP; i++) {
            Panel &p = G.panels[i];
            if (p.mipDirty && (nowMs - p.lastUploadMs) >= 180.0) {
                glBindTexture(GL_TEXTURE_2D, p.tex);
                glGenerateMipmap(GL_TEXTURE_2D);
                if (p.linearOnly) {
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
                    p.linearOnly = false;
                }
                p.mipDirty = false;
                break; // at most 1 mipmap generation per frame to keep 90/120 Hz frametimes rock-solid!
            }
        }
    }
}

// Renders a home environment from the spawn point into a small image for the Virtual Environment page.
static void renderThumb(int idx) {
    const int W = 480, H = 300;
    Scene sc;
    bool ok = sc.load(envDir(idx).c_str(), 256);
    std::vector<uint8_t> px((size_t) W * H * 4, 0);
    if (ok) {
        GLuint rb[2], fbo;
        glGenRenderbuffers(2, rb);
        glBindRenderbuffer(GL_RENDERBUFFER, rb[0]);
        glRenderbufferStorage(GL_RENDERBUFFER, G.srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, W, H);
        glBindRenderbuffer(GL_RENDERBUFFER, rb[1]);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, W, H);
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb[0]);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rb[1]);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            glBindRenderbuffer(GL_RENDERBUFFER, rb[1]);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, W, H);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rb[1]);
        }
        glViewport(0, 0, W, H);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDepthMask(GL_TRUE);
        glDisable(GL_CULL_FACE);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        float ax = 50 * 3.14159265f / 180, ay = atanf(tanf(ax) * H / W);
        M4 proj = projFov(-ax, ax, ay, -ay, 0.05f, std::max(600.f, std::min(80000.f, sc.radius * 1.2f)));
        M4 vp = mmul(proj, viewFromPose(v3(0, 1.6f, 0), qaxis(v3(1, 0, 0), -0.06f)));
        sc.draw(vp, 1);
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDeleteFramebuffers(1, &fbo);
        glDeleteRenderbuffers(2, rb);
        std::vector<uint8_t> row((size_t) W * 4);
        for (int y = 0; y < H / 2; y++) {   // GL rows are bottom-up
            uint8_t *a = &px[(size_t) y * W * 4], *b = &px[(size_t) (H - 1 - y) * W * 4];
            memcpy(row.data(), a, row.size()); memcpy(a, b, row.size()); memcpy(b, row.data(), row.size());
        }
        for (size_t i = 3; i < px.size(); i += 4) px[i] = 255;
    }
    sc.destroy();
    jbyteArray arr = nullptr;
    if (ok) {
        arr = G.env->NewByteArray((jsize) px.size());
        G.env->SetByteArrayRegion(arr, 0, (jsize) px.size(), (const jbyte *) px.data());
    }
    G.env->CallVoidMethod(G.activity, G.mOnThumb, idx, arr, W, H);
    jniCheck();
    if (arr) G.env->DeleteLocalRef(arr);
}

// ---------------------------------------------------------------- controller models (all Oculus / Meta Quest controllers)
// 0=Quest 2 (White), 1=Quest 1 (Black), 2=Quest 3 / 3S (Touch Plus), 3=Quest Pro (Touch Pro), 4=Rift CV1 (Touch), 5=Oculus Go, 6=Valve Index (SteamVR)
static constexpr int CTRL_COUNT = 8;
struct CtrlMesh { GLuint vao = 0, vbo = 0, ibo = 0; int count = 0; };
static GLuint ctrlTex[CTRL_COUNT][2] = {{0}};
static V3 ctrlPivot[CTRL_COUNT][2][7];
static CtrlMesh ctrlMesh[CTRL_COUNT][2];
static bool ctrlModelLoaded[CTRL_COUNT] = {false};
static bool ctrlLoaded = false;
// The Q2/Q1 Avatar SDK models sit on the controller's AIM pose (+Y up, -Z front, shifted +3.5cm back).
// The WebXR Input Profiles models (Q3, QPro, CV1, Go) sit natively on the OpenXR GRIP pose.
// `adb shell setprop debug.v40.ctrl "rx ry rz ox oy oz"` (degrees, metres) overrides Q2/Q1 live.
static Q4 gCtrlRot = {0, 0, 0, 1};
static V3 gCtrlOff = {0, 0, 0.035f};
#include "ctrl_grip.h"
/** The frame of the controller models and hand poses in the room. */
static void ctrlFrame(const Hand &hd, int h, V3 &p, Q4 &q) {
    const CtrlGrip *g = hd.gripValid ? ctrlGrip(h, (int) lroundf(G.shell[S_CTRL])) : nullptr;
    if (g) { p = add(hd.gripPos, qrot(hd.gripRot, g->p)); q = qmul(hd.gripRot, g->q); }
    else { p = add(hd.ctrlAimPos, qrot(hd.ctrlAimRot, gCtrlOff)); q = qmul(hd.ctrlAimRot, gCtrlRot); }         // phones, and headsets that don't show their own model
}

static bool loadCtrlMesh(const char *asset, CtrlMesh out[2], V3 piv[2][7]) {
    std::vector<uint8_t> d = readAsset(asset);
    if (d.size() < 12 || memcmp(d.data(), "V40E", 4)) { LOGE("no controller model %s", asset); return false; }
    const uint8_t *p = d.data() + 4;
    for (int h = 0; h < 2; h++) {
        CtrlMesh &m = out[h];
        uint32_t nv = rd<uint32_t>(p), ni = rd<uint32_t>(p);
        m.count = ni;
        glGenVertexArrays(1, &m.vao);
        glBindVertexArray(m.vao);
        glGenBuffers(1, &m.vbo);
        glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
        glBufferData(GL_ARRAY_BUFFER, nv * 36, p, GL_STATIC_DRAW);
        p += nv * 36;
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 36, (void *) 0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 36, (void *) 12);
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 36, (void *) 24);
        glEnableVertexAttribArray(3);
        glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, 36, (void *) 32);
        glGenBuffers(1, &m.ibo);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, ni * 2, p, GL_STATIC_DRAW);
        p += ni * 2;
    }
    glBindVertexArray(0);
    for (int h = 0; h < 2; h++)
        for (int k = 0; k < 7; k++) piv[h][k] = {rd<float>(p), rd<float>(p), rd<float>(p)};
    return true;
}

static GLuint loadCtrlTexAsset(const char *assetPath) {
    jstring path = G.env->NewStringUTF(assetPath);
    jobject bmp = G.env->CallObjectMethod(G.activity, G.mDecodeAsset, path);
    jniCheck();
    GLuint tex = textureFromBitmap(bmp, true);
    if (bmp) G.env->DeleteLocalRef(bmp);
    G.env->DeleteLocalRef(path);
    return tex;
}

// ---- Official Oculus Rift Core 2.0 (1.43) 3D Firmware Mesh Renderer (vrBelt_dash_model, strip, infoPanel, flyoutPanel, keyboardTray)
struct RiftTri { V3 a, b, c; float u0, v0, u1, v1, u2, v2; };
struct RiftMesh { GLuint vao = 0, vbo = 0, ibo = 0; int count = 0; std::vector<RiftTri> tris; };
static GLuint progRiftMesh = 0;
static GLint uRmVP = -1, uRmModel = -1, uRmAlbedo = -1, uRmCombo = -1, uRmReactTex = -1;
static GLint uRmEye = -1, uRmTint = -1, uRmReactUV = -1, uRmUseTex = -1, uRmReactMode = -1, uRmGlow = -1, uRmAlpha = -1, uRmSrgb = -1;
static RiftMesh gRiftBeltDash, gRiftBeltInfo, gRiftBeltStrip, gRiftBeltFlyout, gRiftKbTray, gRiftKbClose;
static GLuint gRiftTexDash = 0, gRiftTexDashCombo = 0, gRiftTexInfo = 0, gRiftTexInfoCombo = 0, gRiftTexStrip = 0;
static GLuint gRiftTexKb = 0, gRiftTexKbCombo = 0;
static bool gRiftMeshesOk = false;
static bool gRiftMeshesTried = false;
static float gRiftFlyoutAnim = 0.f;  // Exact Oculus 1.43 FLYOUT_FADE_DURATION_MS = 100ms
static float gRiftTipAnim = 0.f;     // Exact Oculus 1.43 Tooltip fadeDuration = 50ms
static float gRiftTipU = 0.5f;
static constexpr float RIFT_BELT_MS = 1.24f;

static bool loadRiftMesh(const char *path, RiftMesh &out, bool keepTris = false, bool softenBeltCurve = false) {
    AssetMap am;
    if (!am.open(path) || am.n < 12) return false;
    const uint8_t *p = am.p;
    if (memcmp(p, "RMSH", 4) != 0) return false;
    p += 4;
    uint32_t nv = rd<uint32_t>(p), ni = rd<uint32_t>(p);
    if (nv == 0 || ni == 0 || 12 + (size_t) nv * 32 + (size_t) ni * 2 > am.n) return false;
    std::vector<float> vbuf((size_t) nv * 8);
    memcpy(vbuf.data(), p, (size_t) nv * 32);
    if (softenBeltCurve) {
        // Arc-length-preserving cylindrical curve relaxation: increases belt arc radius from 0.845m to 1.52m
        // so the Rift Core 2.0 belt is sleek and gently curved with ZERO button stretching!
        const float cyOld = -0.8243f, rMidOld = 0.8449f, rExtra = 0.68f;
        const float kAng = rMidOld / (rMidOld + rExtra);
        for (uint32_t i = 0; i < nv; i++) {
            float x = vbuf[i*8 + 0], y = vbuf[i*8 + 1];
            float dy = y - cyOld;
            float r = sqrtf(x * x + dy * dy);
            float th = atan2f(x, dy);
            float thNew = th * kAng;
            float rNew = r + rExtra;
            vbuf[i*8 + 0] = sinf(thNew) * rNew;
            vbuf[i*8 + 1] = cosf(thNew) * rNew - (rMidOld + rExtra) + (rMidOld + cyOld);
            float dTh = thNew - th;
            float nx = vbuf[i*8 + 3], ny = vbuf[i*8 + 4];
            float c = cosf(-dTh), s = sinf(-dTh);
            vbuf[i*8 + 3] = nx * c - ny * s;
            vbuf[i*8 + 4] = nx * s + ny * c;
        }
    }
    glGenVertexArrays(1, &out.vao);
    glGenBuffers(1, &out.vbo);
    glGenBuffers(1, &out.ibo);
    glBindVertexArray(out.vao);
    glBindBuffer(GL_ARRAY_BUFFER, out.vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr) nv * 32, vbuf.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, out.ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr) ni * 2, p + (size_t) nv * 32, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 32, (void *) 0);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 32, (void *) 12);
    glEnableVertexAttribArray(2); glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 32, (void *) 24);
    glBindVertexArray(0);
    out.count = (int) ni;
    out.tris.clear();
    if (keepTris) {
        const float *vf = vbuf.data();
        const uint16_t *ib = (const uint16_t *) (p + (size_t) nv * 32);
        out.tris.reserve(ni / 3);
        for (uint32_t i = 0; i + 2 < ni; i += 3) {
            uint16_t i0 = ib[i], i1 = ib[i + 1], i2 = ib[i + 2];
            if (i0 >= nv || i1 >= nv || i2 >= nv) continue;
            RiftTri tr;
            tr.a = {vf[i0*8+0], vf[i0*8+1], vf[i0*8+2]}; tr.u0 = vf[i0*8+6]; tr.v0 = vf[i0*8+7];
            tr.b = {vf[i1*8+0], vf[i1*8+1], vf[i1*8+2]}; tr.u1 = vf[i1*8+6]; tr.v1 = vf[i1*8+7];
            tr.c = {vf[i2*8+0], vf[i2*8+1], vf[i2*8+2]}; tr.u2 = vf[i2*8+6]; tr.v2 = vf[i2*8+7];
            out.tris.push_back(tr);
        }
    }
    return true;
}

static bool rayRiftMesh(const RiftMesh &m, V3 ro, V3 rd, float &bestT, float &uOut, float &vOut, V3 &nOut) {
    bool hit = false;
    for (const RiftTri &tr : m.tris) {
        V3 e1 = sub(tr.b, tr.a), e2 = sub(tr.c, tr.a);
        V3 h = cross(rd, e2);
        float det = dot(e1, h);
        if (fabsf(det) < 1e-7f) continue;
        float inv = 1.f / det;
        V3 s = sub(ro, tr.a);
        float b1 = inv * dot(s, h);
        if (b1 < -1e-4f || b1 > 1.0001f) continue;
        V3 q = cross(s, e1);
        float b2 = inv * dot(rd, q);
        if (b2 < -1e-4f || b1 + b2 > 1.0001f) continue;
        float t = inv * dot(e2, q);
        if (t > 0.02f && t < bestT) {
            bestT = t;
            float b0 = 1.f - b1 - b2;
            uOut = b0 * tr.u0 + b1 * tr.u1 + b2 * tr.u2;
            vOut = b0 * tr.v0 + b1 * tr.v1 + b2 * tr.v2;
            V3 n = cross(e1, e2);
            float nl = len(n);
            nOut = nl > 1e-6f ? mul(n, 1.f / nl) : v3(0, 0, 1);
            hit = true;
        }
    }
    return hit;
}

static constexpr float RIFT_BELT_SX = 1.00f; // exact uniform 1:1 Oculus 1.43 3D arc (zero elliptical stretching!)
static constexpr float RIFT_BELT_SY = 1.00f;
static constexpr float RIFT_BELT_SZ = 1.00f;

static inline void riftFlyoutPose(V3 beltPos, Q4 beltRot, float beltSc, V3 &outPos, Q4 &outRot) {
    // Undo the belt's -1.22 rad console pitch to obtain a clean upright user-facing frame,
    // then position the Quick Settings flyout upright directly above the right info panel turned gently toward the user!
    Q4 uprightRot = qmul(beltRot, qaxis(v3(1, 0, 0), +1.22f));
    V3 rightAnchor = add(beltPos, qrot(beltRot, v3(+0.41f * beltSc, -0.02f * beltSc, +0.02f * beltSc)));
    outPos = add(rightAnchor, qrot(uprightRot, v3(+0.01f * beltSc, +0.185f * beltSc, -0.02f * beltSc)));
    // belt_flyout.rmsh lies in XZ with front normal +Y -> Rx(+90 deg) stands it cleanly upright facing +Z!
    outRot = qmul(qmul(uprightRot, qaxis(v3(0, 1, 0), -0.22f)), qaxis(v3(1, 0, 0), +1.5707963f));
}

static void loadRift2Meshes() {
    if (gRiftMeshesTried) return;
    gRiftMeshesTried = true;
    if (!progRiftMesh) {
        progRiftMesh = program(RIFT_MESH_VS, RIFT_MESH_FS);
        uRmVP = glGetUniformLocation(progRiftMesh, "uVP");
        uRmModel = glGetUniformLocation(progRiftMesh, "uModel");
        uRmAlbedo = glGetUniformLocation(progRiftMesh, "uAlbedo");
        uRmCombo = glGetUniformLocation(progRiftMesh, "uCombo");
        uRmReactTex = glGetUniformLocation(progRiftMesh, "uReactTex");
        uRmEye = glGetUniformLocation(progRiftMesh, "uEye");
        uRmTint = glGetUniformLocation(progRiftMesh, "uTint");
        uRmReactUV = glGetUniformLocation(progRiftMesh, "uReactUV");
        uRmUseTex = glGetUniformLocation(progRiftMesh, "uUseTex");
        uRmReactMode = glGetUniformLocation(progRiftMesh, "uReactMode");
        uRmGlow = glGetUniformLocation(progRiftMesh, "uGlow");
        uRmAlpha = glGetUniformLocation(progRiftMesh, "uAlpha");
        uRmSrgb = glGetUniformLocation(progRiftMesh, "uSrgb");
    }
    bool okDash = loadRiftMesh("rift2/meshes/belt_dash.rmsh", gRiftBeltDash, false, true);
    loadRiftMesh("rift2/meshes/belt_info.rmsh", gRiftBeltInfo, true, true);
    loadRiftMesh("rift2/meshes/belt_strip.rmsh", gRiftBeltStrip, true, true);
    loadRiftMesh("rift2/meshes/belt_flyout.rmsh", gRiftBeltFlyout, true, false);
    loadRiftMesh("rift2/meshes/kb_tray.rmsh", gRiftKbTray, false);
    loadRiftMesh("rift2/meshes/kb_close.rmsh", gRiftKbClose, false);
    gRiftTexDash = loadCtrlTexAsset("rift2/tex/vrBelt_dash_color.png");
    gRiftTexDashCombo = loadCtrlTexAsset("rift2/tex/vrBelt_dash_combo.png");
    gRiftTexInfo = loadCtrlTexAsset("rift2/tex/vrBelt_infopanel_color.png");
    gRiftTexInfoCombo = loadCtrlTexAsset("rift2/tex/vrBelt_infopanel_combo.png");
    gRiftTexStrip = loadCtrlTexAsset("rift2/tex/vrBelt_stripnscroll_color.png");
    gRiftTexKb = loadCtrlTexAsset("rift2/tex/vrKeyboard_color.png");
    gRiftTexKbCombo = loadCtrlTexAsset("rift2/tex/vrKeyboard_combo.png");
    gRiftMeshesOk = okDash && gRiftBeltStrip.count > 0 && progRiftMesh != 0;
}

static void drawRift2Dock3D(const M4 &vp, V3 eyePos, V3 pos, Q4 rot, float sc, float alpha, GLuint dockTex) {
    if (!gRiftMeshesOk || alpha <= 0.004f) return;
    const float bSc = RIFT_BELT_MS * sc;
    glUseProgram(progRiftMesh);
    glUniformMatrix4fv(uRmVP, 1, GL_FALSE, vp.m);
    glUniform3f(uRmEye, eyePos.x, eyePos.y, eyePos.z);
    glUniform1i(uRmAlbedo, 0);
    glUniform1i(uRmCombo, 1);
    glUniform1i(uRmReactTex, 2);
    glUniform1f(uRmAlpha, alpha);
    glUniform1i(uRmSrgb, G.srgb ? 1 : 0);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, dockTex);

    M4 mBelt = trs(pos, rot, v3(bSc * RIFT_BELT_SX, bSc * RIFT_BELT_SY, bSc * RIFT_BELT_SZ));

    // 1. Main 3D curved Dash Belt housing (vrBelt_dash_model.ogex, sleek slim matte medium-charcoal graphite!)
    if (gRiftBeltDash.count > 0) {
        glUniformMatrix4fv(uRmModel, 1, GL_FALSE, mBelt.m);
        glUniform4f(uRmTint, 0.84f, 0.86f, 0.89f, 1.f);
        glUniform1f(uRmUseTex, gRiftTexDash && gRiftTexDashCombo ? 1.f : 0.f);
        glUniform1f(uRmReactMode, 0.f);
        glUniform1f(uRmGlow, 0.f);
        glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, gRiftTexDash);
        glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, gRiftTexDashCombo);
        glBindVertexArray(gRiftBeltDash.vao);
        glDrawElements(GL_TRIANGLES, gRiftBeltDash.count, GL_UNSIGNED_SHORT, 0);
    }

    // 2. Real 3D Belt Strip (vrBelt_dash_strip.ogex, materialType="SOURCE_WITH_REACT") -> UV-mapped directly to P_DOCK Atlas A (0..1440, 0..120)!
    if (gRiftBeltStrip.count > 0) {
        V3 stripPos = add(pos, qrot(rot, v3(0.f, 0.f, 0.0022f * bSc * RIFT_BELT_SZ)));
        M4 mStrip = trs(stripPos, rot, v3(bSc * RIFT_BELT_SX, bSc * RIFT_BELT_SY, bSc * RIFT_BELT_SZ));
        glUniformMatrix4fv(uRmModel, 1, GL_FALSE, mStrip.m);
        glUniform4f(uRmTint, 0.42f, 0.43f, 0.46f, 1.f);
        glUniform1f(uRmUseTex, gRiftTexStrip && gRiftTexDashCombo ? 1.f : 0.f);
        glUniform1f(uRmReactMode, 1.f);
        glUniform4f(uRmReactUV, 0.f, 0.f, 1.f, 120.f / 420.f);
        glUniform1f(uRmGlow, 0.f);
        glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, gRiftTexStrip);
        glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, gRiftTexDashCombo);
        glBindVertexArray(gRiftBeltStrip.vao);
        glDrawElements(GL_TRIANGLES, gRiftBeltStrip.count, GL_UNSIGNED_SHORT, 0);
    }

    // 3. Real 3D Right Info Panel (vrBelt_dash_infoPanel_model.ogex, materialType="SOURCE_WITH_DIFFUSE_REACT") -> UV-mapped directly to P_DOCK Atlas B (0..300, 120..420)!
    if (gRiftBeltInfo.count > 0) {
        V3 infoPos = add(pos, qrot(rot, v3(0.f, 0.f, 0.0012f * bSc * RIFT_BELT_SZ)));
        M4 mInfo = trs(infoPos, rot, v3(bSc * RIFT_BELT_SX, bSc * RIFT_BELT_SY, bSc * RIFT_BELT_SZ));
        glUniformMatrix4fv(uRmModel, 1, GL_FALSE, mInfo.m);
        glUniform4f(uRmTint, 0.36f, 0.37f, 0.40f, 1.f);
        glUniform1f(uRmUseTex, gRiftTexInfo && gRiftTexInfoCombo ? 1.f : 0.f);
        glUniform1f(uRmReactMode, 1.f);
        glUniform4f(uRmReactUV, 0.f, 120.f / 420.f, 300.f / 1440.f, 300.f / 420.f);
        glUniform1f(uRmGlow, 0.f);
        glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, gRiftTexInfo);
        glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, gRiftTexInfoCombo);
        glBindVertexArray(gRiftBeltInfo.vao);
        glDrawElements(GL_TRIANGLES, gRiftBeltInfo.count, GL_UNSIGNED_SHORT, 0);
    }

    // 4. Real 3D Flyout Panel (vrBelt_dash_flyoutPanel_model.ogex, FLYOUT_FADE_DURATION_MS=100ms) -> UV-mapped directly to P_DOCK Atlas C (310..526, 120..420)!
    if (gRiftBeltFlyout.count > 0 && gRiftFlyoutAnim > 0.01f) {
        V3 fPos; Q4 fRot;
        riftFlyoutPose(pos, rot, bSc, fPos, fRot);
        M4 mFly = trs(fPos, fRot, v3(bSc, bSc, bSc));
        glDisable(GL_CULL_FACE);
        glUniformMatrix4fv(uRmModel, 1, GL_FALSE, mFly.m);
        glUniform4f(uRmTint, 0.22f, 0.23f, 0.26f, 1.f);
        glUniform1f(uRmUseTex, 0.f);
        glUniform1f(uRmReactMode, 1.f);
        glUniform1f(uRmGlow, 0.08f);
        glUniform4f(uRmReactUV, 310.f / 1440.f, 120.f / 420.f, 216.f / 1440.f, 300.f / 420.f);
        glUniform1f(uRmAlpha, alpha * gRiftFlyoutAnim);
        glBindVertexArray(gRiftBeltFlyout.vao);
        glDrawElements(GL_TRIANGLES, gRiftBeltFlyout.count, GL_UNSIGNED_SHORT, 0);
    }

    // 5. Real 3D Floating White Tooltip (Module 3325: fadeDuration=50ms, tilted +45deg above hovered belt button, Atlas D 540..940, 140..250)
    if (gRiftTipAnim > 0.01f) {
        float ang = (gRiftTipU - 0.5f) * (62.f * 3.14159265f / 180.f);
        const float arcCy = -0.8243f, arcR = 0.8449f;
        float tx = sinf(ang) * arcR * RIFT_BELT_SX;
        float ty = (arcCy + cosf(ang) * arcR + 0.088f) * RIFT_BELT_SY;
        float tz = 0.042f;
        V3 tipPos = add(pos, qrot(rot, v3(tx * bSc, ty * bSc, tz * bSc)));
        Q4 tipRot = qmul(qmul(rot, qaxis(v3(0, 0, 1), -ang * 0.65f)), qaxis(v3(1, 0, 0), +0.62f));
        glUseProgram(progPanel);
        glUniformMatrix4fv(uPanVP, 1, GL_FALSE, vp.m);
        glUniform1i(uPanTex, 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, dockTex);
        // Atlas D quad using custom UVs in dynVao (540..940, 140..250)
        float u0 = 540.f / 1440.f, u1 = 940.f / 1440.f, v0 = 140.f / 420.f, v1 = 250.f / 420.f;
        float tw = 0.185f * bSc, th = 0.052f * bSc;
        float verts[6 * 5] = {
            -0.5f, -0.5f, 0, u0, v1,   0.5f, -0.5f, 0, u1, v1,   0.5f,  0.5f, 0, u1, v0,
            -0.5f, -0.5f, 0, u0, v1,   0.5f,  0.5f, 0, u1, v0,  -0.5f,  0.5f, 0, u0, v0
        };
        static GLuint tipVao = 0, tipVbo = 0;
        if (!tipVao) {
            glGenVertexArrays(1, &tipVao);
            glGenBuffers(1, &tipVbo);
            glBindVertexArray(tipVao);
            glBindBuffer(GL_ARRAY_BUFFER, tipVbo);
            glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
            glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 20, (void *) 0);
            glEnableVertexAttribArray(1); glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 20, (void *) 12);
        }
        M4 mTip = trs(tipPos, tipRot, v3(tw, th, 1.f));
        glUniformMatrix4fv(uPanModel, 1, GL_FALSE, mTip.m);
        glUniform2f(uPanUV, 1.f, 1.f);
        glUniform1f(uPanAlpha, alpha * gRiftTipAnim);
        glUniform1f(uPanProxWhite, 0.f);
        glDepthMask(GL_FALSE);
        glBindVertexArray(tipVao);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glDepthMask(GL_TRUE);
    }

    glActiveTexture(GL_TEXTURE0);
    glBindVertexArray(0);
}

static void drawRift2Key3D(const M4 &vp, V3 eyePos, V3 pos, Q4 rot, float sc, float alpha) {
    if (!gRiftMeshesOk || gRiftKbTray.count <= 0 || alpha <= 0.004f) return;
    glUseProgram(progRiftMesh);
    glUniformMatrix4fv(uRmVP, 1, GL_FALSE, vp.m);
    glUniform3f(uRmEye, eyePos.x, eyePos.y, eyePos.z);
    glUniform1i(uRmAlbedo, 0);
    glUniform1i(uRmCombo, 1);
    glUniform1f(uRmUseTex, gRiftTexKb && gRiftTexKbCombo ? 1.f : 0.f);
    glUniform1f(uRmReactMode, 0.f);
    glUniform4f(uRmTint, 0.55f, 0.57f, 0.60f, 1.f);
    glUniform1f(uRmGlow, 0.02f);
    glUniform1f(uRmAlpha, alpha);
    glUniform1i(uRmSrgb, G.srgb ? 1 : 0);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, gRiftTexKb);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, gRiftTexKbCombo);
    V3 kPos = add(pos, qrot(rot, v3(0.f, 0.072f * sc, 0.095f * sc)));
    M4 km = trs(kPos, rot, v3(1.42f * sc, 0.455f * sc, 0.92f * sc));
    glUniformMatrix4fv(uRmModel, 1, GL_FALSE, km.m);
    glBindVertexArray(gRiftKbTray.vao);
    glDrawElements(GL_TRIANGLES, gRiftKbTray.count, GL_UNSIGNED_SHORT, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindVertexArray(0);
}

static bool ctrlModelTried[CTRL_COUNT] = {false};

static bool ensureCtrlModelLoaded(int i) {
    if (i < 0 || i >= CTRL_COUNT) return false;
    if (ctrlModelTried[i]) return ctrlModelLoaded[i];
    ctrlModelTried[i] = true;
    struct CtrlSpec { const char *bin, *texL, *texR; };
    static const CtrlSpec specs[CTRL_COUNT] = {
        {"controllers/controllers.bin",      "controllers/controller_l.png",      "controllers/controller_r.png"},
        {"controllers/controllers_q1.bin",   "controllers/controller_q1.png",     nullptr},
        {"controllers/controllers_q3.bin",   "controllers/controller_q3_l.png",   "controllers/controller_q3_r.png"},
        {"controllers/controllers_qpro.bin", "controllers/controller_qpro_l.png", "controllers/controller_qpro_r.png"},
        {"controllers/controllers_cv1.bin",  "controllers/controller_cv1_l.png",  "controllers/controller_cv1_r.png"},
        {"controllers/controllers_go.bin",   "controllers/controller_go.png",     nullptr},
        {"controllers/controllers_steam.bin","controllers/controller_steam_l.png","controllers/controller_steam_r.png"},
        {"controllers/controllers_frame.bin","controllers/controller_frame_l.png","controllers/controller_frame_r.png"},
    };
    bool okMesh = loadCtrlMesh(specs[i].bin, ctrlMesh[i], ctrlPivot[i]);
    ctrlTex[i][0] = loadCtrlTexAsset(specs[i].texL);
    ctrlTex[i][1] = specs[i].texR ? loadCtrlTexAsset(specs[i].texR) : ctrlTex[i][0];
    ctrlModelLoaded[i] = okMesh && ctrlTex[i][0] && ctrlTex[i][1];
    if (i == 0) ctrlLoaded = ctrlModelLoaded[0];
    return ctrlModelLoaded[i];
}

static void loadControllers() {
    // Load only default Quest 2 fallback at boot; Quest 3/3S, Pro, CV1, Go & SteamVR models lazy-load on first draw
    // so cold startup never stalls the Android 14 / Horizon OS lifecycle thread!
    ensureCtrlModelLoaded(0);
}

static V3 gHandStopOfs[2] = {{0, 0, 0}, {0, 0, 0}};

static void drawControllers(const M4 &vp, V3 eye, float alpha) {
    int want = (int) lroundf(G.shell[S_CTRL]);
    // Shell.currentCtrlModel() already picked the model that belongs to this menu (Steam Frame, Rift CV1, ...)
    if (want < 0 || want >= CTRL_COUNT) want = 0;
    ensureCtrlModelLoaded(want);
    int cm = ctrlModelLoaded[want] ? want : 0;
    if (!ctrlModelLoaded[cm] || alpha <= 0.01f) return;
    glUseProgram(progCtrl);
    glUniformMatrix4fv(uCtVP, 1, GL_FALSE, vp.m);
    glUniform3f(uCtEye, eye.x, eye.y, eye.z);
    // Per-controller realistic matte/satin plastic shading
    if (cm == 0 || cm == 2) { glUniform3f(uCtTint, 1.0f, 0.992f, 0.960f); glUniform2f(uCtMat, 0.16f, 0.12f); } // Q2 / Q3 matte white
    else if (cm == 5)       { glUniform3f(uCtTint, 0.96f, 0.96f, 0.98f);  glUniform2f(uCtMat, 0.14f, 0.10f); } // Oculus Go light grey
    else if (cm == 3)       { glUniform3f(uCtTint, 1.0f, 1.0f, 1.0f);     glUniform2f(uCtMat, 0.08f, 0.08f); } // Quest Pro satin black
    else if (cm == 7)       { glUniform3f(uCtTint, 1.0f, 1.0f, 1.0f);     glUniform2f(uCtMat, 0.10f, 0.05f); } // Steam Frame satin black
    else if (cm == 6)       { glUniform3f(uCtTint, 0.88f, 0.90f, 0.94f);  glUniform2f(uCtMat, 0.05f, 0.05f); } // Valve Index SteamVR matte charcoal
    else                    { glUniform3f(uCtTint, 1.0f, 1.0f, 1.0f);     glUniform2f(uCtMat, 0.04f, 0.04f); } // Q1 / Rift CV1 matte black
    glUniform1i(uCtTex, 0);
    glUniform1f(uCtAlpha, alpha);
    glActiveTexture(GL_TEXTURE0);
    if (alpha < 0.99f) { glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); } else glDisable(GL_BLEND);
    for (int h = 0; h < 2; h++) {
        const Hand &hd = G.hands[h];
        if (!hd.gripValid || !hd.ctrlAimValid) continue;
        // All 6 controller models (Q2, Q1, Q3/3S, QPro, Rift CV1, Oculus Go) are Procrustes-aligned into
        // the exact shared Quest 2 hand-pose frame so every finger lands directly on its real buttons & trigger!
        V3 cPos; Q4 cRot;
        ctrlFrame(hd, h, cPos, cRot);
        M4 m = trs(add(cPos, gHandStopOfs[h]), cRot, v3(1.f, 1.f, 1.f));
        glUniformMatrix4fv(uCtModel, 1, GL_FALSE, m.m);
        glBindTexture(GL_TEXTURE_2D, ctrlTex[cm][h]);
        M4 part[7];
        part[0] = ident();
        for (int k = 1; k <= 3; k++) part[k] = trs(v3(0, -0.0016f * hd.press[k], 0), {0, 0, 0, 1}, v3(1, 1, 1));
        auto about = [&](V3 pv, Q4 r, V3 extra) {
            return mmul(trs(add(pv, extra), {0, 0, 0, 1}, v3(1, 1, 1)), mmul(trs(v3(0, 0, 0), r, v3(1, 1, 1)), trs(mul(pv, -1), {0, 0, 0, 1}, v3(1, 1, 1))));
        };
        const float deg = 3.14159265f / 180;
        Q4 tilt = (cm == 5)
                ? qmul(qaxis(v3(0, 0, 1), -hd.thumbX * 6 * deg), qaxis(v3(1, 0, 0), -hd.thumbY * 6 * deg))
                : qmul(qaxis(v3(0, 0, 1), -hd.thumbX * 20 * deg), qaxis(v3(1, 0, 0), -hd.thumbY * 20 * deg));
        part[4] = about(ctrlPivot[cm][h][4], tilt, v3(0, -0.001f * hd.press[4], 0));
        part[5] = about(ctrlPivot[cm][h][5], qaxis(v3(1, 0, 0), -hd.trigger * (cm == 7 ? 17 : 26) * deg),
                        cm == 7 ? v3(0, 0, 0) : v3(0, 0.0014f * hd.trigger, 0.0024f * hd.trigger));
        float inward = h == 0 ? -1.f : 1.f;
        part[6] = about(ctrlPivot[cm][h][6], qaxis(v3(0, 1, 0), inward * hd.squeeze * 10 * deg), v3(inward * 0.0024f * hd.squeeze, 0, 0));
        glUniformMatrix4fv(uCtPart, 7, GL_FALSE, part[0].m);
        glBindVertexArray(ctrlMesh[cm][h].vao);
        glDrawElements(GL_TRIANGLES, ctrlMesh[cm][h].count, GL_UNSIGNED_SHORT, 0);
    }
    glBindVertexArray(0);
}

#include "hands.h"
static void guardFollow();
#include "mirror_avatar.h"

// ---------------------------------------------------------------- OpenXR setup
static XrPath path(const char *s) { XrPath p; xrStringToPath(G.instance, s, &p); return p; }

static bool initXr() {
    PFN_xrInitializeLoaderKHR initLoader = nullptr;
    xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR", (PFN_xrVoidFunction *) &initLoader);
    if (initLoader) {
        XrLoaderInitInfoAndroidKHR li{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
        li.applicationVM = G.app->activity->vm;
        li.applicationContext = G.app->activity->clazz;
        XrResult lr = initLoader((XrLoaderInitInfoBaseHeaderKHR *) &li);
        jniCheck();
        if (XR_FAILED(lr)) {
            LOGW("OpenXR: xrInitializeLoaderKHR failed (%d)", (int) lr);
            return false;
        }
    }
    uint32_t n = 0;
    XrResult er = xrEnumerateInstanceExtensionProperties(nullptr, 0, &n, nullptr);
    jniCheck();
    if (XR_FAILED(er) || n == 0) {
        LOGW("OpenXR: no runtime/extensions (%d, n=%u)", (int) er, n);
        return false;
    }
    std::vector<XrExtensionProperties> props(n, {XR_TYPE_EXTENSION_PROPERTIES});
    if (XR_FAILED(xrEnumerateInstanceExtensionProperties(nullptr, n, &n, props.data()))) { jniCheck(); return false; }
    jniCheck();
    auto has = [&](const char *e) {
        for (auto &p: props) if (!strcmp(p.extensionName, e)) return true;
        return false;
    };
    if (!has(XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME) || !has(XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME)) {
        LOGW("OpenXR: missing required Android/GLES extensions");
        return false;
    }
    std::vector<const char *> exts = {XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME, XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME};
    if (has(XR_FB_PASSTHROUGH_EXTENSION_NAME)) { exts.push_back(XR_FB_PASSTHROUGH_EXTENSION_NAME); G.extPassthrough = true; }
    if (has(XR_EXT_LOCAL_FLOOR_EXTENSION_NAME)) { exts.push_back(XR_EXT_LOCAL_FLOOR_EXTENSION_NAME); G.extLocalFloor = true; }
    if (has(XR_EXT_HAND_TRACKING_EXTENSION_NAME)) {
        exts.push_back(XR_EXT_HAND_TRACKING_EXTENSION_NAME);
        G.extHandTracking = true;
        if (has(XR_FB_HAND_TRACKING_MESH_EXTENSION_NAME)) { exts.push_back(XR_FB_HAND_TRACKING_MESH_EXTENSION_NAME); G.extHandMesh = true; }
        if (has(XR_FB_HAND_TRACKING_AIM_EXTENSION_NAME)) { exts.push_back(XR_FB_HAND_TRACKING_AIM_EXTENSION_NAME); G.extHandAim = true; }
        if (has(XR_EXT_HAND_TRACKING_DATA_SOURCE_EXTENSION_NAME)) { exts.push_back(XR_EXT_HAND_TRACKING_DATA_SOURCE_EXTENSION_NAME); G.extHandSource = true; }
        LOGW("hands: mesh %d, aim %d, controller-posed hands %d", (int) G.extHandMesh, (int) G.extHandAim, (int) G.extHandSource);
    }
    if (has(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME)) { exts.push_back(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME); G.extRefresh = true; }
    if (has(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME)) { exts.push_back(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME); G.extPerf = true; }
    if (has("XR_META_touch_controller_plus")) { exts.push_back("XR_META_touch_controller_plus"); G.extTouchPlus = true; }
    if (has("XR_FB_touch_controller_pro")) { exts.push_back("XR_FB_touch_controller_pro"); G.extTouchPro = true; }
    if (has("XR_BD_controller_interaction")) { exts.push_back("XR_BD_controller_interaction"); G.extPicoCtrl = true; }
    // Do NOT chain hand-rolled XR_EXT_interaction_profile_battery_state_display on Quest 3/3S Horizon OS v76+
    // (Controllers.java reads controller batteries safely without risking an OpenXR struct mismatch crash).
    G.extBatteryDisplay = false;
    XrInstanceCreateInfoAndroidKHR ai{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
    ai.applicationVM = G.app->activity->vm;
    ai.applicationActivity = G.app->activity->clazz;
    XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
    ci.next = &ai;
    strcpy(ci.applicationInfo.applicationName, "Metulas");
    ci.applicationInfo.applicationVersion = 44;
    strcpy(ci.applicationInfo.engineName, "Metulas");
    ci.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 34);
    ci.enabledExtensionCount = (uint32_t) exts.size();
    ci.enabledExtensionNames = exts.data();
    XrResult ir = xrCreateInstance(&ci, &G.instance);
    if (XR_FAILED(ir)) {
        LOGW("xrCreateInstance with %zu exts failed (%d); retrying with core extensions", exts.size(), (int) ir);
        G.extLocalFloor = G.extHandTracking = G.extHandMesh = G.extHandAim = G.extHandSource = false;
        G.extRefresh = G.extPerf = G.extTouchPlus = G.extTouchPro = G.extBatteryDisplay = G.extPicoCtrl = false;
        exts = {XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME, XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME};
        if (has(XR_FB_PASSTHROUGH_EXTENSION_NAME)) { exts.push_back(XR_FB_PASSTHROUGH_EXTENSION_NAME); G.extPassthrough = true; }
        else G.extPassthrough = false;
        ci.enabledExtensionCount = (uint32_t) exts.size();
        ci.enabledExtensionNames = exts.data();
        ir = xrCreateInstance(&ci, &G.instance);
        if (XR_FAILED(ir) && G.extPassthrough) {
            LOGW("xrCreateInstance with passthrough failed (%d); retrying bare core", (int) ir);
            G.extPassthrough = false;
            exts = {XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME, XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME};
            ci.enabledExtensionCount = (uint32_t) exts.size();
            ci.enabledExtensionNames = exts.data();
            ir = xrCreateInstance(&ci, &G.instance);
        }
        if (XR_FAILED(ir)) { LOGE("xrCreateInstance failed (%d)", (int) ir); return false; }
    }
    XrSystemGetInfo si{XR_TYPE_SYSTEM_GET_INFO};
    si.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrResult sr = XR_ERROR_FORM_FACTOR_UNAVAILABLE;
    for (int attempt = 0; attempt < 6; attempt++) {
        sr = xrGetSystem(G.instance, &si, &G.system);
        if (XR_SUCCEEDED(sr)) break;
        usleep(80000);
    }
    if (XR_FAILED(sr)) { LOGE("xrGetSystem failed (%d)", (int) sr); return false; }
    if (G.extPassthrough) {
        XrSystemPassthroughPropertiesFB pp{XR_TYPE_SYSTEM_PASSTHROUGH_PROPERTIES_FB};
        XrSystemProperties sp{XR_TYPE_SYSTEM_PROPERTIES};
        sp.next = &pp;
        xrGetSystemProperties(G.instance, G.system, &sp);
        if (!pp.supportsPassthrough) G.extPassthrough = false;
    }
    return true;
}

static bool createPhoneWindowSurface(ANativeWindow *win) {
    if (!win || G.display == EGL_NO_DISPLAY || G.context == EGL_NO_CONTEXT) return false;
    EGLint fmt = 0;
    if (eglGetConfigAttrib(G.display, G.config, EGL_NATIVE_VISUAL_ID, &fmt) && fmt != 0) {
        ANativeWindow_setBuffersGeometry(win, 0, 0, fmt);
    }
    EGLSurface s = eglCreateWindowSurface(G.display, G.config, win, nullptr);
    if (s == EGL_NO_SURFACE) {
        LOGW("eglCreateWindowSurface failed: 0x%x", (unsigned) eglGetError());
        return false;
    }
    if (G.surface != EGL_NO_SURFACE) {
        eglMakeCurrent(G.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroySurface(G.display, G.surface);
    }
    G.surface = s;
    G.surfaceIsPbuffer = false;
    eglMakeCurrent(G.display, G.surface, G.surface, G.context);
    eglSwapInterval(G.display, 1);
    eglQuerySurface(G.display, G.surface, EGL_WIDTH, &G.winW);
    eglQuerySurface(G.display, G.surface, EGL_HEIGHT, &G.winH);
    return true;
}

static void destroyEgl() {
    if (G.display != EGL_NO_DISPLAY) {
        eglMakeCurrent(G.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (G.surface != EGL_NO_SURFACE) { eglDestroySurface(G.display, G.surface); G.surface = EGL_NO_SURFACE; }
        if (G.context != EGL_NO_CONTEXT) { eglDestroyContext(G.display, G.context); G.context = EGL_NO_CONTEXT; }
        G.display = EGL_NO_DISPLAY;
    }
    G.config = nullptr;
    G.recordable = false;
    G.surfaceIsPbuffer = false;
    G.fbTexMS = nullptr;
    G.rbStorageMS = nullptr;
    G.msaaSamples = 0;
}

static void initEgl(bool allowRecordable = true) {
    G.display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (G.display == EGL_NO_DISPLAY || !eglInitialize(G.display, nullptr, nullptr)) {
        LOGE("eglInitialize failed");
        return;
    }
    EGLint num = 0;
    G.recordable = false;
    if (G.xrMode) {
        // Quest VR: explicit non-MSAA 8888 config (Adreno 740 / Quest 3S rejects implicit-MSAA configs in xrCreateSession!)
        EGLint rec[] = {EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                        EGL_DEPTH_SIZE, 0, EGL_SAMPLE_BUFFERS, 0, EGL_SAMPLES, 0, EGL_RENDERABLE_TYPE, 0x40,
                        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT | EGL_WINDOW_BIT, 0x3142 /*EGL_RECORDABLE_ANDROID*/, EGL_TRUE, EGL_NONE};
        EGLint basic[] = {EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                          EGL_DEPTH_SIZE, 0, EGL_SAMPLE_BUFFERS, 0, EGL_SAMPLES, 0, EGL_RENDERABLE_TYPE, 0x40,
                          EGL_SURFACE_TYPE, EGL_PBUFFER_BIT | EGL_WINDOW_BIT, EGL_NONE};
        EGLint minimal[] = {EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                            EGL_DEPTH_SIZE, 0, EGL_SAMPLE_BUFFERS, 0, EGL_SAMPLES, 0, EGL_RENDERABLE_TYPE, 4,
                            EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE};
        if (allowRecordable && eglChooseConfig(G.display, rec, &G.config, 1, &num) && num > 0) G.recordable = true;
        else if (!eglChooseConfig(G.display, basic, &G.config, 1, &num) || num <= 0) {
            eglChooseConfig(G.display, minimal, &G.config, 1, &num);
        }
    } else {
        // Phone / Tablet / VR-Box: pick a clean native window ES3 config (never demand EGL_RECORDABLE_ANDROID or PBUFFER on Mali/Exynos/Pixel!)
        EGLint ph24[] = {EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                         EGL_DEPTH_SIZE, 24, EGL_SAMPLE_BUFFERS, 0, EGL_SAMPLES, 0, EGL_RENDERABLE_TYPE, 0x40,
                         EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_NONE};
        EGLint ph16[] = {EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                         EGL_DEPTH_SIZE, 16, EGL_SAMPLE_BUFFERS, 0, EGL_SAMPLES, 0, EGL_RENDERABLE_TYPE, 0x40,
                         EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_NONE};
        EGLint phMin[] = {EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
                          EGL_DEPTH_SIZE, 16, EGL_SAMPLE_BUFFERS, 0, EGL_SAMPLES, 0, EGL_RENDERABLE_TYPE, 4,
                          EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_NONE};
        if (!eglChooseConfig(G.display, ph24, &G.config, 1, &num) || num <= 0) {
            if (!eglChooseConfig(G.display, ph16, &G.config, 1, &num) || num <= 0) {
                eglChooseConfig(G.display, phMin, &G.config, 1, &num);
            }
        }
    }
    if (num <= 0) { LOGE("eglChooseConfig failed"); return; }
    EGLint ctx[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    G.context = eglCreateContext(G.display, G.config, EGL_NO_CONTEXT, ctx);
    if (G.context == EGL_NO_CONTEXT) {
        EGLint ctx2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
        G.context = eglCreateContext(G.display, G.config, EGL_NO_CONTEXT, ctx2);
    }
    if (G.context == EGL_NO_CONTEXT) { LOGE("eglCreateContext failed"); return; }
    G.surfaceIsPbuffer = false;
    if (!G.xrMode && G.app && G.app->window) {
        createPhoneWindowSurface(G.app->window);
    }
    if (G.surface == EGL_NO_SURFACE) {
        EGLint pb[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
        G.surface = eglCreatePbufferSurface(G.display, G.config, pb);
        G.surfaceIsPbuffer = (G.surface != EGL_NO_SURFACE);
        if (G.surface != EGL_NO_SURFACE) {
            eglMakeCurrent(G.display, G.surface, G.surface, G.context);
        }
    }
    if (G.surface == EGL_NO_SURFACE) { LOGE("EGL surface creation failed"); return; }
    const char *ext = (const char *) glGetString(GL_EXTENSIONS);
    G.fbTexMS = nullptr;
    G.rbStorageMS = nullptr;
    G.msaaSamples = 0;
    if (ext && strstr(ext, "GL_EXT_multisampled_render_to_texture")) {
        GLint maxS = 0;
        glGetIntegerv(0x8D57 /* GL_MAX_SAMPLES_EXT */, &maxS);
        while (glGetError() != GL_NO_ERROR) {}
        if (maxS >= 2) {
            G.fbTexMS = (PFNGLFRAMEBUFFERTEXTURE2DMULTISAMPLEEXTPROC) eglGetProcAddress("glFramebufferTexture2DMultisampleEXT");
            G.rbStorageMS = (PFNGLRENDERBUFFERSTORAGEMULTISAMPLEEXTPROC) eglGetProcAddress("glRenderbufferStorageMultisampleEXT");
            if (G.fbTexMS && G.rbStorageMS) G.msaaSamples = std::min(4, (int) maxS);
            else { G.fbTexMS = nullptr; G.rbStorageMS = nullptr; }
        }
    }
    G.presentationTime = (PFNEGLPRESENTATIONTIMEANDROIDPROC) eglGetProcAddress("eglPresentationTimeANDROID");
    G.aniso = ext && strstr(ext, "GL_EXT_texture_filter_anisotropic");
    G.astcSupported = ext && (strstr(ext, "GL_KHR_texture_compression_astc_ldr") != nullptr);
    GLint mts = 4096;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &mts);
    if (mts >= 512) G.maxTexSize = (int) mts;
    LOGI("GL: %s, xr=%d, recordable=%d, msaa=%d, astc=%d, maxTex=%d, win=%dx%d",
         glGetString(GL_RENDERER), (int) G.xrMode, (int) G.recordable, G.msaaSamples, (int) G.astcSupported, G.maxTexSize, G.winW, G.winH);
}

static void initActions() {
    XrActionSetCreateInfo asi{XR_TYPE_ACTION_SET_CREATE_INFO};
    strcpy(asi.actionSetName, "shell");
    strcpy(asi.localizedActionSetName, "Shell");
    XRC(xrCreateActionSet(G.instance, &asi, &G.actionSet));
    G.hands[0].path = path("/user/hand/left");
    G.hands[1].path = path("/user/hand/right");
    XrPath both[2] = {G.hands[0].path, G.hands[1].path};
    auto mk = [&](XrAction *a, const char *name, XrActionType type, bool perHand) {
        XrActionCreateInfo ci{XR_TYPE_ACTION_CREATE_INFO};
        ci.actionType = type;
        strcpy(ci.actionName, name);
        strcpy(ci.localizedActionName, name);
        if (perHand) { ci.countSubactionPaths = 2; ci.subactionPaths = both; }
        XRC(xrCreateAction(G.actionSet, &ci, a));
    };
    mk(&G.aAim, "aim", XR_ACTION_TYPE_POSE_INPUT, true);
    mk(&G.aGrip, "grip", XR_ACTION_TYPE_POSE_INPUT, true);
    mk(&G.aTrigger, "trigger", XR_ACTION_TYPE_FLOAT_INPUT, true);
    mk(&G.aSqueeze, "squeeze", XR_ACTION_TYPE_FLOAT_INPUT, true);
    mk(&G.aThumbY, "thumby", XR_ACTION_TYPE_FLOAT_INPUT, true);
    mk(&G.aThumbX, "thumbx", XR_ACTION_TYPE_FLOAT_INPUT, true);
    mk(&G.aMenu, "menu", XR_ACTION_TYPE_BOOLEAN_INPUT, false);
    mk(&G.aBack, "back", XR_ACTION_TYPE_BOOLEAN_INPUT, false);
    mk(&G.aHaptic, "haptic", XR_ACTION_TYPE_VIBRATION_OUTPUT, true);
    mk(&G.aBtn1, "button1", XR_ACTION_TYPE_BOOLEAN_INPUT, true);
    mk(&G.aBtn2, "button2", XR_ACTION_TYPE_BOOLEAN_INPUT, true);
    mk(&G.aStick, "stick", XR_ACTION_TYPE_BOOLEAN_INPUT, true);
    const char *touchNames[5] = {"touch_button1", "touch_button2", "touch_stick", "touch_trigger", "touch_rest"};
    for (int k = 0; k < 5; k++) mk(&G.aTouch[k], touchNames[k], XR_ACTION_TYPE_BOOLEAN_INPUT, true);
    auto suggest = [&](const char *profile, std::vector<std::pair<XrAction, const char *>> b) {
        std::vector<XrActionSuggestedBinding> sb;
        for (auto &x: b) sb.push_back({x.first, path(x.second)});
        XrInteractionProfileSuggestedBinding s{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
        s.interactionProfile = path(profile);
        s.countSuggestedBindings = (uint32_t) sb.size();
        s.suggestedBindings = sb.data();
        if (XR_FAILED(xrSuggestInteractionProfileBindings(G.instance, &s))) LOGE("bindings for %s failed", profile);
    };
    std::vector<std::pair<XrAction, const char *>> touchBindings = {
            {G.aAim, "/user/hand/left/input/aim/pose"}, {G.aAim, "/user/hand/right/input/aim/pose"},
            {G.aGrip, "/user/hand/left/input/grip/pose"}, {G.aGrip, "/user/hand/right/input/grip/pose"},
            {G.aTrigger, "/user/hand/left/input/trigger/value"}, {G.aTrigger, "/user/hand/right/input/trigger/value"},
            {G.aSqueeze, "/user/hand/left/input/squeeze/value"}, {G.aSqueeze, "/user/hand/right/input/squeeze/value"},
            {G.aThumbY, "/user/hand/left/input/thumbstick/y"}, {G.aThumbY, "/user/hand/right/input/thumbstick/y"},
            {G.aThumbX, "/user/hand/left/input/thumbstick/x"}, {G.aThumbX, "/user/hand/right/input/thumbstick/x"},
            {G.aMenu, "/user/hand/left/input/menu/click"},
            {G.aBack, "/user/hand/right/input/b/click"}, {G.aBack, "/user/hand/left/input/y/click"},
            {G.aBtn1, "/user/hand/right/input/a/click"}, {G.aBtn1, "/user/hand/left/input/x/click"},
            {G.aBtn2, "/user/hand/right/input/b/click"}, {G.aBtn2, "/user/hand/left/input/y/click"},
            {G.aStick, "/user/hand/right/input/thumbstick/click"}, {G.aStick, "/user/hand/left/input/thumbstick/click"},
            {G.aTouch[0], "/user/hand/right/input/a/touch"}, {G.aTouch[0], "/user/hand/left/input/x/touch"},
            {G.aTouch[1], "/user/hand/right/input/b/touch"}, {G.aTouch[1], "/user/hand/left/input/y/touch"},
            {G.aTouch[2], "/user/hand/right/input/thumbstick/touch"}, {G.aTouch[2], "/user/hand/left/input/thumbstick/touch"},
            {G.aTouch[3], "/user/hand/right/input/trigger/touch"}, {G.aTouch[3], "/user/hand/left/input/trigger/touch"},
            {G.aTouch[4], "/user/hand/right/input/thumbrest/touch"}, {G.aTouch[4], "/user/hand/left/input/thumbrest/touch"},
            {G.aHaptic, "/user/hand/left/output/haptic"}, {G.aHaptic, "/user/hand/right/output/haptic"}};
    suggest("/interaction_profiles/oculus/touch_controller", touchBindings);
    if (G.extTouchPlus) suggest("/interaction_profiles/meta/touch_controller_plus", touchBindings);
    if (G.extTouchPro) suggest("/interaction_profiles/facebook/touch_controller_pro", touchBindings);
    // Pico 3 / Pico 4 / Pico Neo 3 OpenXR controller bindings (only when XR_BD_controller_interaction is supported)
    if (G.extPicoCtrl) {
        suggest("/interaction_profiles/bytedance/pico_neo3_controller", touchBindings);
        suggest("/interaction_profiles/bytedance/pico4_controller", touchBindings);
    }
    suggest("/interaction_profiles/khr/simple_controller", {
            {G.aAim, "/user/hand/left/input/aim/pose"}, {G.aAim, "/user/hand/right/input/aim/pose"},
            {G.aGrip, "/user/hand/left/input/grip/pose"}, {G.aGrip, "/user/hand/right/input/grip/pose"},
            {G.aTrigger, "/user/hand/left/input/select/click"}, {G.aTrigger, "/user/hand/right/input/select/click"},
            {G.aMenu, "/user/hand/left/input/menu/click"},
            {G.aHaptic, "/user/hand/left/output/haptic"}, {G.aHaptic, "/user/hand/right/output/haptic"}});
}

static bool initSession() {
    PFN_xrGetOpenGLESGraphicsRequirementsKHR req = nullptr;
    xrGetInstanceProcAddr(G.instance, "xrGetOpenGLESGraphicsRequirementsKHR", (PFN_xrVoidFunction *) &req);
    XrGraphicsRequirementsOpenGLESKHR gr{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
    if (req) req(G.instance, G.system, &gr);
    XrGraphicsBindingOpenGLESAndroidKHR gb{XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR};
    gb.display = G.display;
    gb.config = G.config;
    gb.context = G.context;
    XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};
    sci.next = &gb;
    sci.systemId = G.system;
    XrResult sres = XR_ERROR_RUNTIME_FAILURE;
    for (int att = 0; att < 3; att++) {
        sres = xrCreateSession(G.instance, &sci, &G.session);
        if (XR_SUCCEEDED(sres)) break;
        LOGW("xrCreateSession attempt %d failed (%d); retrying", att + 1, (int) sres);
        usleep(120000);
    }
    if (XR_FAILED(sres)) { LOGE("xrCreateSession failed (%d)", (int) sres); return false; }

    uint32_t n = 0;
    xrEnumerateReferenceSpaces(G.session, 0, &n, nullptr);
    std::vector<XrReferenceSpaceType> spaces(n);
    xrEnumerateReferenceSpaces(G.session, n, &n, spaces.data());
    auto hasSpace = [&](XrReferenceSpaceType t) { return std::find(spaces.begin(), spaces.end(), t) != spaces.end(); };
    XrReferenceSpaceCreateInfo rs{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    rs.poseInReferenceSpace.orientation.w = 1;
    if (G.extLocalFloor && hasSpace(XR_REFERENCE_SPACE_TYPE_LOCAL_FLOOR_EXT)) rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL_FLOOR_EXT;
    else if (hasSpace(XR_REFERENCE_SPACE_TYPE_STAGE)) rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_STAGE;
    else { rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL; rs.poseInReferenceSpace.position.y = -1.6f; }
    XRC(xrCreateReferenceSpace(G.session, &rs, &G.appSpace));
    XrReferenceSpaceCreateInfo vs{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    vs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    vs.poseInReferenceSpace.orientation.w = 1;
    XRC(xrCreateReferenceSpace(G.session, &vs, &G.viewSpace));

    xrEnumerateSwapchainFormats(G.session, 0, &n, nullptr);
    std::vector<int64_t> fmts(n);
    xrEnumerateSwapchainFormats(G.session, n, &n, fmts.data());
    G.colorFormat = fmts.empty() ? GL_RGBA8 : fmts[0];
    for (int64_t f: fmts) if (f == GL_SRGB8_ALPHA8) G.colorFormat = f;
    if (G.colorFormat != GL_SRGB8_ALPHA8) for (int64_t f: fmts) if (f == GL_RGBA8) G.colorFormat = f;
    G.srgb = G.colorFormat == GL_SRGB8_ALPHA8;

    xrEnumerateViewConfigurationViews(G.instance, G.system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &n, nullptr);
    for (auto &v: G.viewCfg) v = {XR_TYPE_VIEW_CONFIGURATION_VIEW};
    uint32_t vcGot = 0;
    if (n >= 2) xrEnumerateViewConfigurationViews(G.instance, G.system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &vcGot, G.viewCfg);
    if (vcGot < 2 || G.viewCfg[0].recommendedImageRectWidth == 0) {
        for (auto &v: G.viewCfg) {
            v.recommendedImageRectWidth = 1832; v.recommendedImageRectHeight = 1920;
            v.maxImageRectWidth = 4096; v.maxImageRectHeight = 4096;
        }
    }
    for (int e = 0; e < 2; e++) {
        auto &eye = G.eyes[e];
        {   // supersample moderately so text stays razor-sharp on Quest 2 while staying locked 90 Hz & safe on Quest 3 / 3S
            uint32_t recW = G.viewCfg[e].recommendedImageRectWidth, recH = G.viewCfg[e].recommendedImageRectHeight;
            const float SS = recW >= 1900 ? 1.05f : (recW >= 1650 ? 1.12f : 1.30f);
            uint32_t mw = G.viewCfg[e].maxImageRectWidth, mh = G.viewCfg[e].maxImageRectHeight;
            uint32_t capW = std::min<uint32_t>(mw ? mw : 4096, 2240);
            uint32_t capH = std::min<uint32_t>(mh ? mh : 4096, 2368);
            // Align to multiples of 16 so Adreno MSAA tile binning never clips/blacks half the viewport on Quest 2/3/3S
            eye.w = std::max<uint32_t>(640, std::min<uint32_t>(capW, (uint32_t) (recW * SS)) & ~15u);
            eye.h = std::max<uint32_t>(640, std::min<uint32_t>(capH, (uint32_t) (recH * SS)) & ~15u);
            if (e == 0) { G.baseEyeW = eye.w; G.baseEyeH = eye.h; }
        }
        XrSwapchainCreateInfo sc{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        sc.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        sc.format = G.colorFormat;
        sc.sampleCount = 1;
        sc.width = eye.w;
        sc.height = eye.h;
        sc.faceCount = 1;
        sc.arraySize = 1;
        sc.mipCount = 1;
        XrResult scr = xrCreateSwapchain(G.session, &sc, &eye.swapchain);
        if (XR_FAILED(scr)) {
            eye.w = std::max<uint32_t>(640, G.viewCfg[e].recommendedImageRectWidth & ~15u);
            eye.h = std::max<uint32_t>(640, G.viewCfg[e].recommendedImageRectHeight & ~15u);
            sc.width = eye.w; sc.height = eye.h;
            scr = xrCreateSwapchain(G.session, &sc, &eye.swapchain);
            if (XR_FAILED(scr)) { LOGE("xrCreateSwapchain eye %d failed (%d)", e, (int) scr); return false; }
        }
        uint32_t ni = 0;
        xrEnumerateSwapchainImages(eye.swapchain, 0, &ni, nullptr);
        if (ni == 0) { LOGE("xrEnumerateSwapchainImages returned 0 for eye %d", e); return false; }
        eye.images.resize(ni, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
        xrEnumerateSwapchainImages(eye.swapchain, ni, &ni, (XrSwapchainImageBaseHeader *) eye.images.data());
        glGenRenderbuffers(1, &eye.depth);
        glBindRenderbuffer(GL_RENDERBUFFER, eye.depth);
        while (glGetError() != GL_NO_ERROR) {}
        if (G.rbStorageMS && G.msaaSamples >= 2) {
            G.rbStorageMS(GL_RENDERBUFFER, G.msaaSamples, GL_DEPTH_COMPONENT24, eye.w, eye.h);
            if (glGetError() != GL_NO_ERROR) {
                LOGW("%dx MSAA depth failed for %ux%u; falling back to 1x depth", G.msaaSamples, eye.w, eye.h);
                G.rbStorageMS = nullptr;
                G.fbTexMS = nullptr;
                G.msaaSamples = 0;
                glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, eye.w, eye.h);
            }
        } else {
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, eye.w, eye.h);
        }
    }

    for (auto &h: G.hands) {
        XrActionSpaceCreateInfo as{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        as.subactionPath = h.path;
        as.poseInActionSpace.orientation.w = 1;
        as.action = G.aAim;
        XRC(xrCreateActionSpace(G.session, &as, &h.aimSpace));
        as.action = G.aGrip;
        XRC(xrCreateActionSpace(G.session, &as, &h.gripSpace));
    }
    XrSessionActionSetsAttachInfo at{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    at.countActionSets = 1;
    at.actionSets = &G.actionSet;
    XRC(xrAttachSessionActionSets(G.session, &at));

    if (G.extPassthrough) {
        auto get = [&](const char *name, PFN_xrVoidFunction *f) { xrGetInstanceProcAddr(G.instance, name, f); };
        get("xrCreatePassthroughFB", (PFN_xrVoidFunction *) &G.xrCreatePassthroughFB);
        get("xrDestroyPassthroughFB", (PFN_xrVoidFunction *) &G.xrDestroyPassthroughFB);
        get("xrPassthroughStartFB", (PFN_xrVoidFunction *) &G.xrPassthroughStartFB);
        get("xrPassthroughPauseFB", (PFN_xrVoidFunction *) &G.xrPassthroughPauseFB);
        get("xrCreatePassthroughLayerFB", (PFN_xrVoidFunction *) &G.xrCreatePassthroughLayerFB);
        get("xrDestroyPassthroughLayerFB", (PFN_xrVoidFunction *) &G.xrDestroyPassthroughLayerFB);
        get("xrPassthroughLayerResumeFB", (PFN_xrVoidFunction *) &G.xrPassthroughLayerResumeFB);
        get("xrPassthroughLayerPauseFB", (PFN_xrVoidFunction *) &G.xrPassthroughLayerPauseFB);
        get("xrPassthroughLayerSetStyleFB", (PFN_xrVoidFunction *) &G.xrPassthroughLayerSetStyleFB);
        XrPassthroughCreateInfoFB pci{XR_TYPE_PASSTHROUGH_CREATE_INFO_FB};
        if (G.xrCreatePassthroughFB && G.xrCreatePassthroughLayerFB && XR_SUCCEEDED(G.xrCreatePassthroughFB(G.session, &pci, &G.passthrough))) {
            XrPassthroughLayerCreateInfoFB lci{XR_TYPE_PASSTHROUGH_LAYER_CREATE_INFO_FB};
            lci.passthrough = G.passthrough;
            lci.purpose = XR_PASSTHROUGH_LAYER_PURPOSE_RECONSTRUCTION_FB;
            if (XR_FAILED(G.xrCreatePassthroughLayerFB(G.session, &lci, &G.ptLayer))) {
                if (G.xrDestroyPassthroughFB && G.passthrough != XR_NULL_HANDLE) G.xrDestroyPassthroughFB(G.passthrough);
                G.passthrough = XR_NULL_HANDLE;
                G.ptLayer = XR_NULL_HANDLE;
                G.extPassthrough = false;
            }
        } else G.extPassthrough = false;
    }
    G.env->CallVoidMethod(G.activity, G.mPtAvail, (jboolean) G.extPassthrough);
    jniCheck();
    if (G.extRefresh) {
        PFN_xrEnumerateDisplayRefreshRatesFB enumRates = nullptr;
        PFN_xrRequestDisplayRefreshRateFB requestRate = nullptr;
        PFN_xrGetDisplayRefreshRateFB getRate = nullptr;
        xrGetInstanceProcAddr(G.instance, "xrEnumerateDisplayRefreshRatesFB", (PFN_xrVoidFunction *) &enumRates);
        xrGetInstanceProcAddr(G.instance, "xrRequestDisplayRefreshRateFB", (PFN_xrVoidFunction *) &requestRate);
        xrGetInstanceProcAddr(G.instance, "xrGetDisplayRefreshRateFB", (PFN_xrVoidFunction *) &getRate);
        G.xrGetRefreshFB = getRate;
        if (enumRates && requestRate) {
            G.xrRequestRefreshFB = requestRate;
            uint32_t nr = 0;
            if (XR_SUCCEEDED(enumRates(G.session, 0, &nr, nullptr)) && nr > 0 && nr < 64) {
                G.availRates.resize(nr);
                enumRates(G.session, nr, &nr, G.availRates.data());
            }
            std::string rs;
            for (float r : G.availRates) {
                char tb[16]; snprintf(tb, sizeof tb, "%.0f ", r); rs += tb;
            }
            LOGI("available display refresh rates: %sHz", rs.c_str());
        }
    }
    if (G.extPerf) {
        PFN_xrPerfSettingsSetPerformanceLevelEXT setLevel = nullptr;
        xrGetInstanceProcAddr(G.instance, "xrPerfSettingsSetPerformanceLevelEXT", (PFN_xrVoidFunction *) &setLevel);
        G.xrSetPerfLevel = setLevel;
    }
    return true;
}

static void applyInitialSessionPerfAndRefresh() {
    if (G.initialPerfApplied || G.session == XR_NULL_HANDLE) return;
    G.initialPerfApplied = true;
    if (G.extRefresh && G.xrRequestRefreshFB && !G.availRates.empty()) {
        float best = 0;
        for (float r : G.availRates) if (r <= 90.5f && r > best) best = r;
        if (best > 0 && XR_SUCCEEDED(G.xrRequestRefreshFB(G.session, best))) {
            G.appliedRefreshHz = best;
            G.liveRefreshHz = best;
            LOGI("initial display refresh rate %.0f Hz", best);
        }
        if (G.xrGetRefreshFB) {
            float cur = 0.f;
            if (XR_SUCCEEDED(G.xrGetRefreshFB(G.session, &cur)) && cur > 30.f) G.liveRefreshHz = cur;
        }
    }
    if (G.extPerf && G.xrSetPerfLevel) {
        G.xrSetPerfLevel(G.session, XR_PERF_SETTINGS_DOMAIN_CPU_EXT, XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT);
        G.xrSetPerfLevel(G.session, XR_PERF_SETTINGS_DOMAIN_GPU_EXT, XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT);
    }
}

// The recording indicator: a red dot drawn once into a small static swapchain (needs the GL programs).
static void initDot() {
        XrSwapchainCreateInfo dc{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        dc.createFlags = XR_SWAPCHAIN_CREATE_STATIC_IMAGE_BIT;
        dc.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        dc.format = G.colorFormat;
        dc.sampleCount = 1;
        dc.width = dc.height = 64;
        dc.faceCount = dc.arraySize = dc.mipCount = 1;
        if (XR_SUCCEEDED(xrCreateSwapchain(G.session, &dc, &G.dotSwapchain))) {
            uint32_t ni = 0;
            xrEnumerateSwapchainImages(G.dotSwapchain, 0, &ni, nullptr);
            std::vector<XrSwapchainImageOpenGLESKHR> imgs(ni, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
            xrEnumerateSwapchainImages(G.dotSwapchain, ni, &ni, (XrSwapchainImageBaseHeader *) imgs.data());
            uint32_t idx = 0;
            XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
            XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
            wi.timeout = XR_INFINITE_DURATION;
            if (ni && XR_SUCCEEDED(xrAcquireSwapchainImage(G.dotSwapchain, &ai, &idx)) && XR_SUCCEEDED(xrWaitSwapchainImage(G.dotSwapchain, &wi))) {
                GLuint fbo;
                glGenFramebuffers(1, &fbo);
                glBindFramebuffer(GL_FRAMEBUFFER, fbo);
                glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, imgs[idx].image, 0);
                glViewport(0, 0, 64, 64);
                glDisable(GL_DEPTH_TEST);
                glClearColor(0, 0, 0, 0);
                glClear(GL_COLOR_BUFFER_BIT);
                glUseProgram(progShape);
                M4 I = ident();
                glUniformMatrix4fv(uShVP, 1, GL_FALSE, I.m);
                glUniformMatrix4fv(uShModel, 1, GL_FALSE, I.m);
                glUniform1f(uShAlpha, 1);
                glUniform1i(uShMode, 3);
                SV q[6] = {{-1, -1, 0, 0, 0, 1.f, .03f, .03f, 1}, {1, -1, 0, 1, 0, 1.f, .03f, .03f, 1}, {1, 1, 0, 1, 1, 1.f, .03f, .03f, 1},
                           {-1, -1, 0, 0, 0, 1.f, .03f, .03f, 1}, {1, 1, 0, 1, 1, 1.f, .03f, .03f, 1}, {-1, 1, 0, 0, 1, 1.f, .03f, .03f, 1}};
                glBindVertexArray(dynVao);
                glBindBuffer(GL_ARRAY_BUFFER, dynVbo);
                glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof q, q);
                glDisable(GL_BLEND);
                glDrawArrays(GL_TRIANGLES, 0, 6);
                glBindVertexArray(0);
                glBindFramebuffer(GL_FRAMEBUFFER, 0);
                glDeleteFramebuffers(1, &fbo);
                glEnable(GL_DEPTH_TEST);
                XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                xrReleaseSwapchainImage(G.dotSwapchain, &ri);
            }
        }
    }

static inline bool isSteamUi();
// Room View look asked for by the shell: Steam Frame multiplies its black and white cameras by a colour
static struct { std::mutex mtx; int rev = 0; float f[8] = {0}; } gRoomView;   // on, r, g, b, picture strength, edges, edge r/g/b taken from the colour

static void applyPassthroughStyle(bool grey) {
    if (!G.extPassthrough || !G.ptLayer || !G.xrPassthroughLayerSetStyleFB) return;
    float rv[8]; int rev;
    { std::lock_guard<std::mutex> lk(gRoomView.mtx); memcpy(rv, gRoomView.f, sizeof rv); rev = gRoomView.rev; }
    const bool room = rv[0] > 0.5f && isSteamUi();
    int want = room ? 16 + rev : grey ? 1 : 0;
    if (G.ptGreyApplied == want) return;
    if (room) {
        XrPassthroughColorMapMonoToRgbaFB map{XR_TYPE_PASSTHROUGH_COLOR_MAP_MONO_TO_RGBA_FB};
        for (int i = 0; i < XR_PASSTHROUGH_COLOR_MAP_MONO_SIZE_FB; i++) {
            const float s = i / 255.f, v = s <= .04045f ? s / 12.92f : powf((s + .055f) / 1.055f, 2.4f);      // the tint counts in linear light
            auto out = [&](float t) { const float l = std::min(1.f, v * t); return l <= .0031308f ? l * 12.92f : 1.055f * powf(l, 1 / 2.4f) - .055f; };
            map.textureColorMap[i] = {out(rv[1]), out(rv[2]), out(rv[3]), 1.f};
        }
        XrPassthroughStyleFB st{XR_TYPE_PASSTHROUGH_STYLE_FB};
        if (rv[0] < 1.5f) st.next = &map;                       // 2 = the cameras' own colours
        st.textureOpacityFactor = std::max(0.f, std::min(1.f, rv[4]));
        const float em = std::max(1.f, std::max(rv[1], std::max(rv[2], rv[3])));
        st.edgeColor = {rv[1] / em, rv[2] / em, rv[3] / em, std::max(0.f, std::min(1.f, rv[5]))};
        if (XR_SUCCEEDED(G.xrPassthroughLayerSetStyleFB(G.ptLayer, &st))) G.ptGreyApplied = want;
        return;
    }
    XrPassthroughBrightnessContrastSaturationFB bcs{XR_TYPE_PASSTHROUGH_BRIGHTNESS_CONTRAST_SATURATION_FB};
    bcs.brightness = 0.0f;
    bcs.contrast = grey ? 1.08f : 1.0f;
    bcs.saturation = grey ? 0.0f : 1.0f; // 0.0 = Quest 2 Greyscale Passthrough, 1.0 = Full Color
    XrPassthroughStyleFB st{XR_TYPE_PASSTHROUGH_STYLE_FB};
    st.next = &bcs;
    st.textureOpacityFactor = 1.0f;
    st.edgeColor = {0.f, 0.f, 0.f, 0.f};
    if (XR_SUCCEEDED(G.xrPassthroughLayerSetStyleFB(G.ptLayer, &st))) {
        G.ptGreyApplied = want;
    }
}

static void setPassthrough(bool on) {
    if (!G.extPassthrough || !G.passthrough || !G.ptLayer) return;
    if (on == G.ptRunning) {
        if (on) applyPassthroughStyle(G.shell[S_PT_GREY] > 0.5f);
        return;
    }
    if (on) {
        // Only mark passthrough running if the runtime actually started it (during sleep->wake SYNCHRONIZED it can transiently fail!)
        XrResult r1 = G.xrPassthroughStartFB(G.passthrough);
        XrResult r2 = G.xrPassthroughLayerResumeFB(G.ptLayer);
        if (XR_SUCCEEDED(r1) && XR_SUCCEEDED(r2)) {
            G.ptRunning = true;
            G.ptGreyApplied = -1;
            applyPassthroughStyle(G.shell[S_PT_GREY] > 0.5f);
        } else {
            LOGW("setPassthrough(true) deferred: r1=%d r2=%d", (int) r1, (int) r2);
            G.ptRunning = false;
        }
    } else {
        G.xrPassthroughLayerPauseFB(G.ptLayer);
        G.xrPassthroughPauseFB(G.passthrough);
        G.ptRunning = false;
        G.ptGreyApplied = -1;
    }
}

static void recreatePassthrough() {
    if (!G.extPassthrough || !G.xrCreatePassthroughFB || !G.xrCreatePassthroughLayerFB) return;
    if (G.passthrough == XR_NULL_HANDLE) {
        XrPassthroughCreateInfoFB pci{XR_TYPE_PASSTHROUGH_CREATE_INFO_FB};
        if (XR_FAILED(G.xrCreatePassthroughFB(G.session, &pci, &G.passthrough))) {
            G.passthrough = XR_NULL_HANDLE;
            return;
        }
    }
    if (G.ptLayer == XR_NULL_HANDLE) {
        XrPassthroughLayerCreateInfoFB lci{XR_TYPE_PASSTHROUGH_LAYER_CREATE_INFO_FB};
        lci.passthrough = G.passthrough;
        lci.purpose = XR_PASSTHROUGH_LAYER_PURPOSE_RECONSTRUCTION_FB;
        if (XR_FAILED(G.xrCreatePassthroughLayerFB(G.session, &lci, &G.ptLayer))) {
            G.ptLayer = XR_NULL_HANDLE;
        }
    }
}

static void recreateEyeSwapchains() {
    if (G.session == XR_NULL_HANDLE) return;
    if (G.display != EGL_NO_DISPLAY && G.context != EGL_NO_CONTEXT && G.surface != EGL_NO_SURFACE) {
        eglMakeCurrent(G.display, G.surface, G.surface, G.context);
    }
    for (int e = 0; e < 2; e++) {
        auto &eye = G.eyes[e];
        for (auto &kv : eye.fbos) {
            if (kv.second) glDeleteFramebuffers(1, &kv.second);
        }
        eye.fbos.clear();
        if (eye.depth) { glDeleteRenderbuffers(1, &eye.depth); eye.depth = 0; }
        if (eye.swapchain != XR_NULL_HANDLE) {
            xrDestroySwapchain(eye.swapchain);
            eye.swapchain = XR_NULL_HANDLE;
        }
        eye.images.clear();
        eye.noMsaa = false;
        if (eye.w <= 0 || eye.h <= 0) continue;
        XrSwapchainCreateInfo sc{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        sc.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        sc.format = G.colorFormat;
        sc.sampleCount = 1;
        sc.width = eye.w;
        sc.height = eye.h;
        sc.faceCount = 1;
        sc.arraySize = 1;
        sc.mipCount = 1;
        XrResult cr = xrCreateSwapchain(G.session, &sc, &eye.swapchain);
        if (XR_SUCCEEDED(cr)) {
            uint32_t ni = 0;
            xrEnumerateSwapchainImages(eye.swapchain, 0, &ni, nullptr);
            eye.images.resize(ni, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
            xrEnumerateSwapchainImages(eye.swapchain, ni, &ni, (XrSwapchainImageBaseHeader *) eye.images.data());
        } else {
            LOGE("recreateEyeSwapchains eye %d failed: %d", e, (int) cr);
        }
        glGenRenderbuffers(1, &eye.depth);
        glBindRenderbuffer(GL_RENDERBUFFER, eye.depth);
        while (glGetError() != GL_NO_ERROR) {}
        if (G.rbStorageMS && G.msaaSamples >= 2) {
            G.rbStorageMS(GL_RENDERBUFFER, G.msaaSamples, GL_DEPTH_COMPONENT24, eye.w, eye.h);
            if (glGetError() != GL_NO_ERROR) {
                LOGW("%dx MSAA depth failed for %ux%u; falling back to 1x depth", G.msaaSamples, eye.w, eye.h);
                G.rbStorageMS = nullptr;
                G.fbTexMS = nullptr;
                G.msaaSamples = 0;
                glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, eye.w, eye.h);
            }
        } else {
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, eye.w, eye.h);
        }
    }
    LOGI("Eye swapchains recreated cleanly after wake");
}

static void resetEyeFbos() {
    for (int e = 0; e < 2; e++) {
        auto &eye = G.eyes[e];
        for (auto &kv : eye.fbos) {
            if (kv.second) glDeleteFramebuffers(1, &kv.second);
        }
        eye.fbos.clear();
        if (eye.depth) { glDeleteRenderbuffers(1, &eye.depth); eye.depth = 0; }
        eye.noMsaa = false;
        if (eye.w > 0 && eye.h > 0) {
            glGenRenderbuffers(1, &eye.depth);
            glBindRenderbuffer(GL_RENDERBUFFER, eye.depth);
            if (G.rbStorageMS && G.msaaSamples >= 2) G.rbStorageMS(GL_RENDERBUFFER, G.msaaSamples, GL_DEPTH_COMPONENT24, eye.w, eye.h);
            else glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, eye.w, eye.h);
        }
    }
}

static void releaseShareGl();

static void releaseEyeSwapchains() {
    for (int e = 0; e < 2; e++) {
        auto &eye = G.eyes[e];
        for (auto &kv : eye.fbos) {
            if (kv.second) glDeleteFramebuffers(1, &kv.second);
        }
        eye.fbos.clear();
        if (eye.depth) { glDeleteRenderbuffers(1, &eye.depth); eye.depth = 0; }
        if (eye.swapchain != XR_NULL_HANDLE) {
            xrDestroySwapchain(eye.swapchain);
            eye.swapchain = XR_NULL_HANDLE;
        }
        eye.images.clear();
    }
    G.needSwapchainRebuild = true;
}

static void pollEvents() {
    XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
    while (xrPollEvent(G.instance, &ev) == XR_SUCCESS) {
        if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
            bool wasFocused = G.state == XR_SESSION_STATE_FOCUSED;
            G.state = ((XrEventDataSessionStateChanged *) &ev)->state;
            LOGI("XR state -> %d", (int) G.state);
            bool focused = G.state == XR_SESSION_STATE_FOCUSED;
            if (focused != wasFocused) { G.env->CallVoidMethod(G.activity, G.mFocus, (jboolean) focused); jniCheck(); }
            if (G.state == XR_SESSION_STATE_READY) {
                if (!G.running) {
                    if (G.display != EGL_NO_DISPLAY && G.context != EGL_NO_CONTEXT && G.surface != EGL_NO_SURFACE) {
                        eglMakeCurrent(G.display, G.surface, G.surface, G.context);
                    }
                    recreatePassthrough();
                    XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
                    bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                    XrResult br = xrBeginSession(G.session, &bi);
                    if (XR_SUCCEEDED(br) || br == XR_ERROR_SESSION_RUNNING) {
                        G.running = true;
                        G.lastTime = 0;
                        gEnvFade = 1.f;
                        G.ptRunning = false;
                        applyInitialSessionPerfAndRefresh();
                        if (G.bootPlaced) G.needRecenter = true;
                    } else {
                        LOGW("xrBeginSession(READY) failed: %d", (int) br);
                    }
                }
            } else if (G.state == XR_SESSION_STATE_SYNCHRONIZED || G.state == XR_SESSION_STATE_VISIBLE || G.state == XR_SESSION_STATE_FOCUSED) {
                if (G.display != EGL_NO_DISPLAY && G.context != EGL_NO_CONTEXT && G.surface != EGL_NO_SURFACE) {
                    eglMakeCurrent(G.display, G.surface, G.surface, G.context);
                }
                gEnvFade = 1.f;
                if (!G.running) {
                    recreatePassthrough();
                    XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
                    bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                    XrResult br = xrBeginSession(G.session, &bi);
                    if (XR_SUCCEEDED(br) || br == XR_ERROR_SESSION_RUNNING) {
                        G.running = true;
                        G.lastTime = 0;
                        G.ptRunning = false;
                        applyInitialSessionPerfAndRefresh();
                        if (G.bootPlaced) G.needRecenter = true;
                    } else {
                        LOGW("xrBeginSession(VIS/FOC) failed: %d", (int) br);
                    }
                }
            } else if (G.state == XR_SESSION_STATE_STOPPING) {
                setPassthrough(false);
                if (G.ptLayer != XR_NULL_HANDLE && G.xrDestroyPassthroughLayerFB) {
                    G.xrDestroyPassthroughLayerFB(G.ptLayer);
                    G.ptLayer = XR_NULL_HANDLE;
                }
                if (G.passthrough != XR_NULL_HANDLE && G.xrDestroyPassthroughFB) {
                    G.xrDestroyPassthroughFB(G.passthrough);
                    G.passthrough = XR_NULL_HANDLE;
                }
                if (G.running) xrEndSession(G.session);
                G.running = false;
                G.ptRunning = false;
                G.lastTime = 0;
                // Release heavy 3D Home environment + eye swapchains + MSAA depth + share PBO VRAM while playing a VR game!
                // Frees ~200-280 MB of GPU memory so games never stutter or OOM; recreateEyeSwapchains() rebuilds cleanly on return.
                gEnv.destroy();
                gEnvCur = -1;
                releaseShareGl();
                releaseEyeSwapchains();
                if (G.display != EGL_NO_DISPLAY && eglGetCurrentContext() == G.context) {
                    glFinish();
                    eglMakeCurrent(G.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
                }
            } else if (G.state == XR_SESSION_STATE_EXITING || G.state == XR_SESSION_STATE_LOSS_PENDING) {
                setPassthrough(false);
                if (G.running) xrEndSession(G.session);
                G.running = false;
                G.ptRunning = false;
                ANativeActivity_finish(G.app->activity);
            }
        } else if (ev.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
            G.needRecenter = true;
            guardFollow();
        } else if (ev.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
            ANativeActivity_finish(G.app->activity);
        }
        ev = {XR_TYPE_EVENT_DATA_BUFFER};
    }
}

// ---------------------------------------------------------------- frame helpers
static Q4 phoneSensorToXr(Q4 s, int displayRot) {
    // Android ROTATION_VECTOR / GAME_ROTATION_VECTOR maps device portrait axes -> world ENU (Z-up).
    // Q_w rotates world ENU -> OpenXR Y-up (+X East->Right, +Y North->-Z Forward, +Z Up->+Y Up).
    // Q_dev rotates screen camera frame -> device natural portrait axes for ROTATION_0/90/180/270.
    static const Q4 Q_W = qaxis(v3(1, 0, 0), -1.5707963f);
    Q4 qDev = {0, 0, 0, 1};
    if (displayRot == 1)      qDev = qaxis(v3(0, 0, 1), -1.5707963f); // ROTATION_90 (standard landscape)
    else if (displayRot == 3) qDev = qaxis(v3(0, 0, 1),  1.5707963f); // ROTATION_270 (reverse landscape)
    else if (displayRot == 2) qDev = qaxis(v3(0, 0, 1),  3.14159265f);// ROTATION_180
    return qmul(Q_W, qmul(s, qDev));
}

static float gPhoneLook = 0.f;      // looks down by itself while Steam's keyboard is open under the window
static Q4 phoneHeadRot() {
    const float pitch = G.phonePitch + gPhoneLook;
    Q4 drag = qmul(qaxis(v3(0, 1, 0), G.phoneYaw), qaxis(v3(1, 0, 0), pitch));
    if (!G.phoneGyroOn || !G.phoneSensorOk) return drag;
    Q4 xrQ = phoneSensorToXr(G.phoneSensorQ, G.phoneDisplayRot);
    Q4 zeroed = qmul(qaxis(v3(0, 1, 0), -G.phoneGyroYaw0 + G.phoneYaw), xrQ);
    if (fabsf(pitch) > 1e-4f) zeroed = qmul(zeroed, qaxis(v3(1, 0, 0), pitch));
    return zeroed;
}

static bool locate(XrSpace s, XrTime t, V3 &p, Q4 &q) {
    if (!G.xrMode) {
        if (s == G.viewSpace) {
            p = {0.f, 1.55f, 0.f};
            q = phoneHeadRot();
            return true;
        }
        return false;
    }
    XrSpaceLocation l{XR_TYPE_SPACE_LOCATION};
    if (XR_FAILED(xrLocateSpace(s, G.appSpace, t, &l))) return false;
    const XrSpaceLocationFlags need = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
    if ((l.locationFlags & need) != need) return false;
    p = {l.pose.position.x, l.pose.position.y, l.pose.position.z};
    q = {l.pose.orientation.x, l.pose.orientation.y, l.pose.orientation.z, l.pose.orientation.w};
    return true;
}

static Q4 dockRot(Q4 qy) { return qmul(qy, qaxis(v3(1, 0, 0), -0.42f)); }
static Q4 keyRot(Q4 qy) { return qmul(qy, qaxis(v3(1, 0, 0), -0.55f)); }

struct Home { V3 pos; Q4 rot; float scale; };
static Home gHome[NP];
static const float NEAR_K = 1.22f;   // Opens both v41 & v57 slightly further away at same physical size for wider FOV & comfort
static const V3 DOCK_OFS = {0, -0.49f, -1.12f * NEAR_K};   // dock relative to the head in the menu frame
/** v50: v57's cursor, laser and window movements on the older layout. */
static inline bool isV50Ui()           { return (((int) lroundf(G.shell[S_MOBILITY])) & 262144) != 0; }
static inline bool isV57Ui()           { return (((int) lroundf(G.shell[S_MOBILITY])) & 16) != 0; }
static inline bool isV17Ui()           { return (((int) lroundf(G.shell[S_MOBILITY])) & 8192) != 0; }
static inline bool isV1Ui()            { return (((int) lroundf(G.shell[S_MOBILITY])) & 16384) != 0; }
static inline bool isHome1Ui()         { return (((int) lroundf(G.shell[S_MOBILITY])) & 32768) != 0; }
static inline bool isRift2Ui()         { return (((int) lroundf(G.shell[S_MOBILITY])) & 65536) != 0; }
static inline bool isSteamUi()         { return (((int) lroundf(G.shell[S_MOBILITY])) & 131072) != 0; }
static inline bool isDirectTouchOn()   { return (((int) lroundf(G.shell[S_MOBILITY])) & 32) != 0; }
static inline bool isFreeTeleportOn()  { return (((int) lroundf(G.shell[S_MOBILITY])) & 64) != 0; }
static inline bool isFastHandOn()      { return (((int) lroundf(G.shell[S_MOBILITY])) & 128) != 0; }
static inline int  skyboxIdxUi()       { return (((int) lroundf(G.shell[S_MOBILITY])) >> 8) & 7; }
static inline bool ptHandOutlineOn()   { return (((int) lroundf(G.shell[S_MOBILITY])) & 2048) != 0; }
static inline int  skyboxGenUi()       { return (((int) lroundf(G.shell[S_MOBILITY])) >> 12) & 1; }
static inline V3 dockOfsUi() {
    if (isRift2Ui()) return v3(0.f, -0.49f, -0.78f * NEAR_K);
    if (isSteamUi()) return v3(0.f, -0.47f, -1.36f * NEAR_K);
    if (isV1Ui()) return v3(0.f, -0.46f, -1.08f * NEAR_K);
    if (!isV57Ui()) return DOCK_OFS;
    bool fv = G.shell[S_FULLVIEW] > 0.5f;
    return fv ? v3(0.f, -0.49f, -1.24f * NEAR_K) : v3(0.f, -0.415f, -0.84f * NEAR_K);
}
static inline float dockPitchUi() {
    if (isRift2Ui()) return -1.22f;
    if (isSteamUi()) return -0.09f;
    if (!isV57Ui()) return -0.36f;
    return (G.shell[S_FULLVIEW] > 0.5f) ? -0.20f : -0.32f;
}
static inline float dockRelScUi() {
    if (isRift2Ui()) return 1.00f;
    if (isSteamUi()) return 0.94f;
    if (isV1Ui()) return 0.78f;
    if (!isV57Ui()) return 0.78f;
    return (G.shell[S_FULLVIEW] > 0.5f) ? 0.94f : 0.72f;
}
static const V3 KEY_OFS = {0, -0.39f, -0.82f * NEAR_K};    // natural v41 keyboard size right above the dock
static const float KEY_REL_SC = 0.78f;
static inline V3 keyOfsUi() {
    if (isRift2Ui()) return v3(0.f, -0.27f, -0.70f * NEAR_K);
    if (isSteamUi()) return v3(0.f, -0.38f, -1.04f * NEAR_K);
    if (isV57Ui() && G.shell[S_FULLVIEW] <= 0.5f) return v3(0.f, -0.35f, -0.74f * NEAR_K);
    return KEY_OFS;
}
static inline float keyRelScUi() {
    if (isRift2Ui()) return 0.74f;
    if (isSteamUi()) return 0.72f;
    if (isV57Ui() && G.shell[S_FULLVIEW] <= 0.5f) return 0.64f;
    return KEY_REL_SC;
}

// Places dock, windows and keyboard around `head` in frame R (yaw + pitch), scaled by `sc`.
static void setPose(Panel &p, const Home &h) { p.pos = h.pos; p.rot = h.rot; p.scale = h.scale; }
static void setTarget(Panel &p, const Home &h) { p.tpos = h.pos; p.trot = h.rot; p.tscale = h.scale; }

static V3 gUiHead = {0, 0, 0};
static V3 gUiEye  = {0, 1.50f, 0};   // true user eye anchor so navigator & ALL windows always orient directly toward the user!
static Q4 gUiRot = {0, 0, 0, 1};
static float gUiSc = 0.58f;
static bool gUiValid = false;

// Computes an eye-facing panel rotation (exact yaw + comfortable pitch toward user's eyes, zero roll)
[[maybe_unused]] static Q4 faceEyeRot(V3 panelPos, V3 eyePos, float extraPitch = 0.f) {
    V3 toE = sub(eyePos, panelPos);
    float xz = hypotf(toE.x, toE.z);
    float yaw = xz > 1e-4f ? atan2f(toE.x, toE.z) : 0.f;
    float pitch = (xz > 1e-4f || fabsf(toE.y) > 1e-4f) ? -atan2f(toE.y, std::max(1e-4f, xz)) : 0.f;
    pitch = std::max(-0.68f, std::min(0.68f, pitch + extraPitch));
    return qmul(qaxis(v3(0, 1, 0), yaw), qaxis(v3(1, 0, 0), pitch));
}

struct CustomPose { bool active; V3 localPos; Q4 localRot; float relScale; };
static CustomPose gCustom[NP] = {};

static void saveCustomPose(int p, const Home &h) {
    if (!gUiValid || p < 0 || p >= NP) return;
    float invSc = 1.f / std::max(0.05f, gUiSc);
    gCustom[p].active = true;
    gCustom[p].localPos = mul(qrot(qconj(gUiRot), sub(h.pos, gUiHead)), invSc);
    gCustom[p].localRot = qmul(qconj(gUiRot), h.rot);
    gCustom[p].relScale = h.scale * invSc;
}

static Home resolveCustom(int p) {
    return {add(gUiHead, qrot(gUiRot, mul(gCustom[p].localPos, gUiSc))),
            qmul(gUiRot, gCustom[p].localRot),
            gCustom[p].relScale * gUiSc};
}

// Uniform visible-card center Y so ALL windows (Quick Settings, App Library, Store, People, Settings, Browser, etc.)
// sit on the exact same clean horizontal level right above the Navigator, regardless of whether a window has a bottom bar.
static float gBrowserScale = 1.f;

static float panelExtraBottomPx(int p) {
    if (G.solid[p][6] <= G.solid[p][4]) return 0.f;
    float gap = G.panels[p].uh - G.solid[p][3];
    if (isV57Ui()) return (gap > 76.f) ? 96.f : 64.f;
    return (gap > 76.f) ? 160.f : 64.f;
}
static bool panelIsBrowser(int p) { return G.solid[p][10] > G.solid[p][8]; }
static bool panelIsStore(const Panel &P) { return P.uw >= 1900.f && fabsf(P.uh - 1080.f) < 4.f; }

static float slotRelScale(int p) {
    const Panel &P = G.panels[p];
    if (panelIsBrowser(p)) return gBrowserScale;
    if (panelIsStore(P)) return 1.05f;
    return 1.f;
}

static float uniformWinY(int p, float curScale, float cardCenterY) {
    const Panel &P = G.panels[p];
    float barPx = panelExtraBottomPx(p);
    float halfBarM = (barPx * 0.5f / (float) std::max(1, P.hpx)) * P.hm * curScale;
    return cardCenterY - halfBarM;
}

/** A setup's screen, like the Quest's own shell places it: 4680 dp to a full turn, 2 dots to a dp, on a cylinder around the head (VRShell: distance 2). */
static bool farScreen() {
    const float d = G.shell[S_FAR];
    Panel &P = G.panels[P_MAIN];
    static float was = 1.28f;
    const bool far = d > .5f && P.uw > 0 && P.wpx > 0;
    const float ang = P.uw / 26.f * 0.01745329f, want = far ? 1.f / ang : 1.28f;
    if (want != was) {
        was = CURV_R_NORM = want; CURV_HALF_ANG = .5f / want;
        float cq[CURV_SEG * 6 * 5];
        curvedMesh(cq);
        glBindBuffer(GL_ARRAY_BUFFER, curvedVbo);
        glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof cq, cq);
    }
    if (!far) return false;
    const float sc = d * ang / (P.wm * P.uw / P.wpx);
    gHome[P_MAIN] = {add(gUiHead, qrot(gUiRot, v3(0, 0, -d))), gUiRot, sc};
    P.baseDist = d / sc;
    setTarget(P, gHome[P_MAIN]);
    setPose(P, gHome[P_MAIN]);
    return true;
}

static void updateWindowHomes(bool instant) {
    if (!gUiValid) return;
    if (farScreen()) return;
    // Special 3-Panel Avatar Editor Triptych: Left Categories Panel | Center 3D Mirror | Right Choices Panel (angled inward!)
    if (lroundf(G.shell[S_MIRROR]) == 2 && G.panels[P_MAIN].alpha < 0.05f && G.panels[P_LEFT].alpha > 0.05f) {
        float edSc = 0.56f;
        float distZ = 1.24f;
        float sideX = 0.67f;
        float yawIn = 0.32f; // ~18.5 degrees inward facing the user, exact Quest Avatar Editor arc
        Home hL = {add(gUiHead, qrot(gUiRot, v3(-sideX, -0.02f, -distZ))), qmul(gUiRot, qaxis(v3(0, 1, 0),  yawIn)), edSc};
        Home hR = {add(gUiHead, qrot(gUiRot, v3( sideX, -0.02f, -distZ))), qmul(gUiRot, qaxis(v3(0, 1, 0), -yawIn)), edSc};
        gHome[P_LEFT] = hL;
        gHome[P_RIGHT] = hR;
        setTarget(G.panels[P_LEFT], hL);
        setTarget(G.panels[P_RIGHT], hR);
        if (instant) { setPose(G.panels[P_LEFT], hL); setPose(G.panels[P_RIGHT], hR); }
        return;
    }
    bool fv = G.shell[S_FULLVIEW] > 0.5f;
    bool v57 = isV57Ui();
    bool v1 = isV1Ui();
    bool r2 = isRift2Ui();
    bool stUi = isSteamUi();
    // v57 Near ("Tablet Mode" Direct Touch, ~0.50m arm's reach) vs Far (spacious curved multitasking arc, ~1.05m); Rift Core 2.0, SteamVR 2.0 & Quest v1 theater arc
    float winWScale = stUi ? 1.04f : r2 ? 1.02f : v1 ? 1.04f : (v57 ? (fv ? 1.14f : 0.68f) : (fv ? 0.96f : 0.84f));
    float winDist = (stUi ? 1.48f : r2 ? 1.48f : v1 ? 1.38f : (v57 ? (fv ? 1.80f : 0.88f) : (fv ? 1.50f : 1.18f))) * NEAR_K;
    float winSc = gUiSc * winWScale;
    float cardCenterY = stUi ? 0.11f : r2 ? -0.01f : v1 ? 0.04f : (v57 ? (fv ? 0.06f : -0.04f) : (fv ? 0.04f : 0.02f));

    // Single shared UI orientation frame (gUiRot) anchored rigidly at user's eye gUiHead so ALL windows & dock orbit smoothly together!
    float mainRel = slotRelScale(P_MAIN);
    float mainCurSc = winWScale * mainRel;
    float mainY = uniformWinY(P_MAIN, mainCurSc, cardCenterY);
    float mainSc = winSc * mainRel;
    float mainX = stUi ? -0.114f : 0.f;
    V3 mainPos = add(gUiHead, qrot(gUiRot, mul(v3(mainX, mainY, -winDist), gUiSc)));
    Q4 baseRot = gUiRot;
    gHome[P_MAIN] = {mainPos, baseRot, winSc};
    if (!gCustom[P_MAIN].active) {
        Home h = {gHome[P_MAIN].pos, gHome[P_MAIN].rot, mainSc};
        setTarget(G.panels[P_MAIN], h);
        if (instant) setPose(G.panels[P_MAIN], h);
    }

    // In v57 Near ("Tablet Mode"), tuck the Universal Menu dock cleanly beneath P_MAIN on the exact same plane
    if (v57 && !fv) {
        const Panel &pm0 = G.panels[P_MAIN];
        float mH = (pm0.uh > 0 && pm0.hpx > 0) ? (pm0.uh / (float) pm0.hpx * pm0.hm * mainSc) : (0.56f * mainSc);
        float dockSc = gUiSc * dockRelScUi();
        V3 dPos = add(mainPos, qrot(baseRot, v3(0.f, -(mH * 0.5f + 0.036f * gUiSc), 0.002f)));
        gHome[P_DOCK] = {dPos, baseRot, dockSc};
        setTarget(G.panels[P_DOCK], gHome[P_DOCK]);
        if (instant) setPose(G.panels[P_DOCK], gHome[P_DOCK]);
    } else {
        V3 dOfs = dockOfsUi();
        V3 dPos = add(gUiHead, qrot(gUiRot, mul(dOfs, gUiSc)));
        // Tilt slightly UP toward user's eyes inside gUiRot (negative X rotation bends +Z toward +Y);
        // Rift Core 2.0 Dash belt lies flatter (~70° back from vertical = 20° console slope) and lower at waist height!
        float dTilt = r2 ? -1.22f : stUi ? -0.09f : (-atan2f(-dOfs.y, std::max(0.1f, -dOfs.z)) * 0.55f);
        Q4 dRot = qmul(baseRot, qaxis(v3(1, 0, 0), dTilt));
        gHome[P_DOCK] = {dPos, dRot, gUiSc * dockRelScUi()};
        setTarget(G.panels[P_DOCK], gHome[P_DOCK]);
        if (instant) setPose(G.panels[P_DOCK], gHome[P_DOCK]);
    }

    // Side windows (P_LEFT, P_RIGHT) and Dock: ALL rigidly anchored to gUiHead inside gUiRot (exact sphere/cylinder around user's eyes!)
    // Zero vertical zag, zero forward/backward lever-arm drift when pitching the nav up or down!
    const Panel &pm = G.panels[P_MAIN];
    float mainW = (pm.uw > 0 && pm.wpx > 0) ? (pm.uw / (float) pm.wpx * pm.wm * mainSc) : (1.28f * winSc);
    float gap = (fv ? 0.085f : 0.11f) * gUiSc;
    float distM = winDist * gUiSc;
    for (int k = 0; k < 2; k++) {
        int sp = k == 0 ? P_LEFT : P_RIGHT;
        const Panel &ps = G.panels[sp];
        float sideRel = slotRelScale(sp);
        float sideCurSc = winWScale * sideRel;
        float sideSc = winSc * sideRel;
        float sideW = (ps.uw > 0 && ps.wpx > 0) ? (ps.uw / (float) ps.wpx * ps.wm * sideSc) : (1.28f * winSc);
        float ang = fv
                ? ((mainW * 0.5f + sideW * 0.5f + gap) / std::max(0.4f, distM))
                : (atanf((mainW * 0.5f + gap) / distM) + atanf((sideW * 0.5f) / distM));
        float a = k == 0 ? ang : -ang;
        float sideY = uniformWinY(sp, sideCurSc, cardCenterY);
        V3 ofsRel = v3(-sinf(a) * distM, sideY * gUiSc, -cosf(a) * distM);
        V3 sPos = add(gUiHead, qrot(gUiRot, ofsRel));
        Q4 sRot = qmul(gUiRot, qaxis(v3(0, 1, 0), a));
        gHome[sp] = {sPos, sRot, winSc};
        Home h = gCustom[sp].active ? resolveCustom(sp) : Home{gHome[sp].pos, gHome[sp].rot, sideSc};
        setTarget(G.panels[sp], h);
        if (instant) setPose(G.panels[sp], h);
    }
}

static inline V3 dockRefOfsUi() {
    bool fv = G.shell[S_FULLVIEW] > 0.5f;
    bool v57 = isV57Ui();
    if (v57 && !fv) {
        float winWScale = 0.68f;
        float winDist = 0.88f * NEAR_K;
        float mainRel = slotRelScale(P_MAIN);
        float mainY = uniformWinY(P_MAIN, winWScale * mainRel, -0.04f);
        const Panel &pm0 = G.panels[P_MAIN];
        float mH_u = (pm0.uh > 0 && pm0.hpx > 0) ? (pm0.uh / (float) pm0.hpx * pm0.hm * winWScale * mainRel) : (0.56f * winWScale * mainRel);
        return v3(0.f, mainY - (mH_u * 0.5f + 0.036f), -winDist + 0.002f);
    }
    return dockOfsUi();
}

static void updateSideSlots(bool instant) { updateWindowHomes(instant); }

static void layoutUi(V3 head, Q4 R, float sc, bool instant) {
    gUiHead = head; gUiEye = head; gUiRot = R; gUiSc = sc; gUiValid = true;
    bool fv = G.shell[S_FULLVIEW] > 0.5f;
    bool v57 = isV57Ui();
    bool v1 = isV1Ui();
    bool r2 = isRift2Ui();
    bool stUi = isSteamUi();
    float winWScale = stUi ? 1.04f : r2 ? 1.02f : v1 ? 1.04f : (v57 ? (fv ? 1.14f : 0.68f) : (fv ? 0.96f : 0.84f));
    // Window sits directly above the smaller navigator (matches v41 close/curved, v1 2019, Rift Core 2.0, SteamVR 2.0, & v57 Near/Far)
    float winDist = (stUi ? 1.48f : r2 ? 1.48f : v1 ? 1.38f : (v57 ? (fv ? 1.80f : 0.88f) : (fv ? 1.50f : 1.18f))) * NEAR_K, winSc = sc * winWScale;
    V3 dOfs = dockRefOfsUi();
    V3 kOfs = keyOfsUi();
    float keySc = sc * keyRelScUi();
    // Reset per-panel base scale relative to gHome on fresh layout unless custom-placed
    for (int wp : {P_MAIN, P_LEFT, P_RIGHT}) {
        if (!gCustom[wp].active && G.panels[wp].tscale > 0.01f && gHome[wp].scale > 0.01f) {
            float rel = G.panels[wp].tscale / gHome[wp].scale;
            G.panels[wp].tscale = winSc * rel;
        } else if (!gCustom[wp].active) {
            G.panels[wp].tscale = winSc;
        }
    }
    {
        V3 kPos = add(head, qrot(R, mul(kOfs, sc)));
        float kTilt = -atan2f(-kOfs.y, std::max(0.1f, -kOfs.z)) * 0.45f - 0.12f;
        gHome[P_KEY] = {kPos, qmul(R, qaxis(v3(1, 0, 0), kTilt)), keySc};
        Home kh = gCustom[P_KEY].active ? resolveCustom(P_KEY) : gHome[P_KEY];
        setTarget(G.panels[P_KEY], kh);
        if (instant) setPose(G.panels[P_KEY], kh);
    }
    updateWindowHomes(instant);
    {
        // Standalone movable v57 Floating Call Pill: sits cleanly BELOW the dock and slightly forward (+0.045m) so it NEVER mixes into another window!
        const Home &dh = gHome[P_DOCK];
        float callSc = sc * (fv ? 0.86f : 0.72f);
        V3 cPos = add(dh.pos, qrot(dh.rot, v3(0.f, -0.115f * sc, 0.045f * sc)));
        gHome[P_CALL] = {cPos, dh.rot, callSc};
        Home ch = gCustom[P_CALL].active ? resolveCustom(P_CALL) : gHome[P_CALL];
        setTarget(G.panels[P_CALL], ch);
        if (instant) setPose(G.panels[P_CALL], ch);
    }
    G.panels[P_MAIN].baseDist = G.panels[P_LEFT].baseDist = G.panels[P_RIGHT].baseDist = winDist / winWScale;
    farScreen();
    G.panels[P_DOCK].baseDist = len(dOfs);
    G.panels[P_KEY].baseDist = len(kOfs) / keyRelScUi();
    G.panels[P_CALL].baseDist = len(dOfs);
}

static bool placeUi(XrTime t, bool bootOnly) {
    V3 hp; Q4 hq;
    if (!locate(G.viewSpace, t, hp, hq)) return false;
    V3 f = qrot(hq, v3(0, 0, -1));
    float pitch = asinf(std::max(-0.9f, std::min(0.9f, f.y)));
    V3 fh = v3(f.x, 0, f.z);
    fh = len(fh) < 1e-3f ? v3(0, 0, -1) : norm(fh);
    Q4 qy = qaxis(v3(0, 1, 0), atan2f(-fh.x, -fh.z));
    if (bootOnly) {
        Home h = {add(hp, mul(fh, 2.2f)), qy, 1};
        setPose(G.panels[P_BOOT], h);
        setTarget(G.panels[P_BOOT], h);
        return true;
    }
    // Orbit the entire workspace cleanly on a sphere centered at your eye hp so nav & ALL windows stay perfectly anchored!
    float rigPitch = std::max(-0.52f, std::min(0.42f, pitch)) - 0.08f;
    Q4 rigRot = qmul(qy, qaxis(v3(1, 0, 0), rigPitch));
    layoutUi(hp, rigRot, 0.58f, true);
    return true;
}

static bool rayPanel(const Panel &p, V3 o, V3 d, float &dist, float &px, float &py, V3 &hit, float *hitYaw = nullptr) {
    // Official Oculus Rift Core 2.0: direct 3D ray-triangle intersection against real vrBelt_dash_strip, infoPanel, and flyoutPanel meshes!
    if (isRift2Ui() && !gRiftMeshesTried) loadRift2Meshes();
    if (isRift2Ui() && &p == &G.panels[P_DOCK] && gRiftMeshesOk) {
        const float bSc = RIFT_BELT_MS * p.scale;
        if (bSc < 1e-4f) return false;
        float invSc = 1.f / bSc;
        Q4 inv = qconj(p.rot);
        V3 roRaw = qrot(inv, sub(o, p.pos));
        V3 rdRaw = qrot(inv, d);
        V3 lo = v3(roRaw.x * invSc / RIFT_BELT_SX, roRaw.y * invSc / RIFT_BELT_SY, roRaw.z * invSc / RIFT_BELT_SZ);
        V3 ld = v3(rdRaw.x * invSc / RIFT_BELT_SX, rdRaw.y * invSc / RIFT_BELT_SY, rdRaw.z * invSc / RIFT_BELT_SZ);
        float bestT = 1e9f, bu = 0.f, bv = 0.f;
        V3 bn = {0, 0, 1};
        int hitPart = 0; // 1=strip (Atlas A), 2=info (Atlas B), 3=flyout (Atlas C)
        {
            float t = bestT, u = 0, v = 0; V3 n{};
            if (rayRiftMesh(gRiftBeltStrip, sub(lo, v3(0, 0, 0.0022f)), ld, t, u, v, n)) {
                bestT = t; bu = u; bv = v; bn = n; hitPart = 1;
            }
        }
        {
            float t = bestT, u = 0, v = 0; V3 n{};
            if (rayRiftMesh(gRiftBeltInfo, sub(lo, v3(0, 0, 0.0012f)), ld, t, u, v, n)) {
                bestT = t; bu = u; bv = v; bn = n; hitPart = 2;
            }
        }
        if (gRiftFlyoutAnim > 0.05f && !gRiftBeltFlyout.tris.empty()) {
            V3 fPos; Q4 fRot;
            riftFlyoutPose(p.pos, p.rot, bSc, fPos, fRot);
            Q4 fInv = qconj(fRot);
            V3 flo = mul(qrot(fInv, sub(o, fPos)), invSc);
            V3 fld = mul(qrot(fInv, d), invSc);
            float t = bestT, u = 0, v = 0; V3 n{};
            if (rayRiftMesh(gRiftBeltFlyout, flo, fld, t, u, v, n)) {
                bestT = t; bu = u; bv = v; bn = n; hitPart = 3;
            }
        }
        if (hitPart == 0) return false;
        dist = bestT;
        hit = add(o, mul(d, dist));
        if (hitYaw) *hitYaw = 0.f;
        float cv = std::max(0.f, std::min(1.f, 1.f - bv));
        float cu = std::max(0.f, std::min(1.f, bu));
        if (hitPart == 1) { px = cu * 1440.f; py = cv * 120.f; }
        else if (hitPart == 2) { px = cu * 300.f; py = 120.f + cv * 300.f; }
        else { px = 310.f + cu * 216.f; py = 120.f + cv * 300.f; }
        return true;
    }
    Q4 inv = qconj(p.rot);
    V3 lo = qrot(inv, sub(o, p.pos)), ld = qrot(inv, d);
    float uw = p.uw > 0 ? p.uw : p.wpx, uh = p.uh > 0 ? p.uh : p.hpx;
    float wm = p.wm * uw / p.wpx * p.scale, hm = p.hm * uh / p.hpx * p.scale;
    bool curved = (G.shell[S_FAR] > .5f && &p == &G.panels[P_MAIN]) || ((G.shell[S_FULLVIEW] > 0.5f || isV1Ui() || isV17Ui() || isHome1Ui() || isSteamUi())
                   && (&p == &G.panels[P_MAIN] || &p == &G.panels[P_LEFT] || &p == &G.panels[P_RIGHT]))
                  || (isRift2Ui() && &p == &G.panels[P_MAIN])
                  || ((isV1Ui() || isV17Ui() || isSteamUi()) && &p == &G.panels[P_DOCK]);
    if (curved && wm > 1e-4f) {
        // Exact analytical ray-cylinder intersection matching curvedVao to sub-millimeter precision!
        const float R = curvUnit() * wm;
        // Cylinder axis at (0, y, +R): (lo.x + ld.x*t)^2 + (lo.z - R + ld.z*t)^2 = R^2
        float oz = lo.z - R;
        float A = ld.x * ld.x + ld.z * ld.z;
        if (A < 1e-7f) return false;
        float B = 2.f * (lo.x * ld.x + oz * ld.z);
        float C = lo.x * lo.x + oz * oz - R * R;
        float disc = B * B - 4.f * A * C;
        if (disc < 0.f) return false;
        float sq = sqrtf(disc);
        // Pick the far root facing the viewer (where hit z < R)
        float t1 = (-B + sq) / (2.f * A);
        float t2 = (-B - sq) / (2.f * A);
        float t = -1.f;
        auto validRoot = [&](float cand) {
            if (cand <= 0.02f) return false;
            float hz = lo.z + ld.z * cand;
            return hz < R;
        };
        if (validRoot(t1) && (!validRoot(t2) || t1 < t2)) t = t1;
        else if (validRoot(t2)) t = t2;
        if (t <= 0.f) return false;
        float x = lo.x + ld.x * t, y = lo.y + ld.y * t, z = lo.z + ld.z * t;
        if (fabsf(y) > hm * 0.5f) return false;
        float th = atan2f(x, R - z);
        if (fabsf(th) > CURV_HALF_ANG) return false;
        float u = 0.5f + th / (2.f * CURV_HALF_ANG);
        if (hitYaw) *hitYaw = -th;
        dist = t;
        px = u * uw;
        py = (0.5f - y / hm) * uh;
        hit = add(o, mul(d, t));
        return true;
    }
    if (ld.z > -1e-4f) return false;
    float t = -lo.z / ld.z;
    if (hitYaw) *hitYaw = 0.f;
    if (t <= 0.f) return false;
    float x = lo.x + ld.x * t, y = lo.y + ld.y * t;
    if (fabsf(x) > wm / 2 || fabsf(y) > hm / 2) return false;
    dist = t;
    px = (x / wm + 0.5f) * uw;
    py = (0.5f - y / hm) * uh;
    hit = add(o, mul(d, t));
    return true;
}

/** A hit on a Steam surface as the shell wants it: 64 and a place on the web page, or a panel and a place on it. */
static int steamPointer(const SteamHit &h, int panel, float &x, float &y) {
    if (h.i < 0) return panel;
    const SteamLayer &l = gSteam.l[h.i];
    const float u = l.s[0] + (l.s[2] - l.s[0]) * h.x, v = l.s[1] + (l.s[3] - l.s[1]) * h.y;
    if (l.own > 0) { const Panel &P = G.panels[l.own - 1]; x = u * P.wpx; y = v * P.hpx; return l.own - 1; }
    x = u * gSteam.w; y = v * gSteam.h;
    return 64;
}

static void haptic(int hand, float amp, int64_t ns) {
    XrHapticVibration v{XR_TYPE_HAPTIC_VIBRATION};
    v.amplitude = amp;
    v.duration = ns;
    v.frequency = XR_FREQUENCY_UNSPECIFIED;
    XrHapticActionInfo hi{XR_TYPE_HAPTIC_ACTION_INFO};
    hi.action = G.aHaptic;
    hi.subactionPath = G.hands[hand].path;
    xrApplyHapticFeedback(G.session, &hi, (XrHapticBaseHeader *) &v);
}

static GLuint fboFor(int e, GLuint tex) {
    auto &eye = G.eyes[e];
    auto it = eye.fbos.find(tex);
    if (it != eye.fbos.end()) return it->second;
    glBindTexture(GL_TEXTURE_2D, tex);   // sampleable for video capture (no mips)
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    GLuint fbo;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    if (!eye.noMsaa && G.fbTexMS && G.msaaSamples >= 2) G.fbTexMS(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0, G.msaaSamples);
    else glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, eye.depth);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        LOGW("Eye %d FBO incomplete; falling back to non-MSAA", e);
        eye.noMsaa = true;
        for (auto &kv : eye.fbos) {
            if (kv.second) glDeleteFramebuffers(1, &kv.second);
        }
        eye.fbos.clear();
        if (eye.depth) { glDeleteRenderbuffers(1, &eye.depth); eye.depth = 0; }
        glGenRenderbuffers(1, &eye.depth);
        glBindRenderbuffer(GL_RENDERBUFFER, eye.depth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, eye.w, eye.h);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, eye.depth);
    }
    eye.fbos[tex] = fbo;
    return fbo;
}

struct Laser { bool show; V3 a, b; bool hit; bool active; Q4 hitRot; float trigger; float dotAlpha; bool directTouch; float dtProx; };

// Free-form v57 Home locomotion state + Direct Touch hand indicator
static V3 gHomeWalk = {0, 0, 0};
static float gTpBlink = 0.f;
// "Dim display after": the picture gets dark while the head and the controllers rest and lights up at the first movement
static std::atomic<float> gDimAfter{0.f};
static float gDim = 0.f;
static void tickDim() {
    static Q4 hq = {0, 0, 0, 1}, aq = {0, 0, 0, 1};
    static double last = 0, prev = 0;
    const Hand &h = G.hands[G.activeHand];
    auto turned = [](const Q4 &a, const Q4 &b) { return fabsf(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w) < .99985f; };      // about two degrees
    const double now = G.envTime;
    if (turned(hq, gHeadNow.q) || (h.aimValid && turned(aq, h.aimRot)) || G.phoneTouching || h.thumbY != 0.f || last == 0) { hq = gHeadNow.q; if (h.aimValid) aq = h.aimRot; last = now; }
    const float after = gDimAfter.load(), to = after > 0.f && now - last > after ? .82f : 0.f, dt = (float) std::min(.1, std::max(0., now - prev));
    prev = now;
    gDim = to > gDim ? std::min(to, gDim + dt * .5f) : std::max(to, gDim - dt * 4.f);
}
static bool gTpAiming = false;
static bool gTpValid = false;
static bool gTpHitWall = false;
static V3 gTpDest = {0, 0, 0};
static float gTpDestEnvY = 0.f;
static V3 gTpNormal = {0, 1, 0};
static V3 gTpArc[32];
static float gTpArcS[32];
static int gTpArcN = 0;
static int gDtHand = -1;
static bool gDtDown = false;
static int gDtLockPanel = -1;
static float gDtLockPx = 0.f, gDtLockPy = 0.f;
static float gDtDownPx = 0.f, gDtDownPy = 0.f;
static bool gDtDragging = false;
static float gDtSmPx = 0.f, gDtSmPy = 0.f;
static int gDtSmPanel = -1;
static float gDtPrevZ = 0.10f;
static float gCurFillAnim = 0.f;
static float gR2LaserLen = 0.42f;
static float gR2CursorHover = 0.f;
static float gR2ClickPulse = 0.f;
static bool  gR2PrevTrig = false;
static double gR2LastAnimT = -1.0;
static bool gBezelHovered = false;
static bool gBezelDragging = false;
static float gBezelAlpha = 0.f;
static float gBezelHotX = 0.f, gBezelHotY = 0.f, gBezelDragGlow = 0.f;
static int gRayLockPanel = -1;
static float gRayLockPx = 0.f, gRayLockPy = 0.f;

static bool computeTabletBezel(V3 &centerOut, Q4 &rotOut, float &outW, float &outH, float &inHalfW, float &inHalfH) {
    if (!isV57Ui() || G.shell[S_FULLVIEW] > 0.5f) return false;
    const Panel &pm = G.panels[P_MAIN];
    const Panel &pd = G.panels[P_DOCK];
    if (pm.alpha <= 0.08f || pd.alpha <= 0.08f || gCustom[P_MAIN].active) return false;
    float fw = pm.uw > 0 ? pm.uw / pm.wpx : 1.f, fh = pm.uh > 0 ? pm.uh / pm.hpx : 1.f;
    float mW = pm.wm * fw * pm.scale;
    float mH = pm.hm * fh * pm.scale;
    // Dock height tucked right beneath P_MAIN inside the proximity-revealed tablet bezel
    float dH = 0.068f * gUiSc;
    float totH = mH + dH + 0.014f * gUiSc;
    float pad = 0.026f;
    rotOut = pm.rot;
    centerOut = add(pm.pos, qrot(pm.rot, v3(0.f, -0.5f * (totH - mH), -0.004f)));
    inHalfW = mW * 0.5f + 0.004f;
    inHalfH = totH * 0.5f + 0.004f;
    outW = (inHalfW + pad) * 2.f;
    outH = (inHalfH + pad) * 2.f;
    return true;
}

static void drawTabletBezel(const M4 &vp, float alpha, bool highlighted) {
    // Only appear in a soft spotlight near your hand/pointer (or full ring while dragging)!
    if (gBezelAlpha <= 0.01f && gBezelDragGlow <= 0.01f) return;
    V3 cen; Q4 rot; float outW, outH, inHW, inHH;
    if (!computeTabletBezel(cen, rot, outW, outH, inHW, inHH)) return;
    float a = alpha * std::min(G.panels[P_MAIN].alpha, G.panels[P_DOCK].alpha);
    if (a <= 0.01f) return;
    glUseProgram(progShape);
    glUniformMatrix4fv(uShVP, 1, GL_FALSE, vp.m);
    M4 m = trs(cen, rot, v3(outW, outH, 1.f));
    glUniformMatrix4fv(uShModel, 1, GL_FALSE, m.m);
    glUniform1i(uShMode, 5);
    glUniform1f(uShAlpha, a);
    glUniform4f(uShRect, outW, outH, inHW, inHH);
    glUniform4f(uShHot, gBezelHotX, gBezelHotY, gBezelAlpha, gBezelDragGlow);
    glBindVertexArray(quadVao);
    if (highlighted) glVertexAttrib4f(2, 0.25f, 0.62f, 1.0f, 0.44f);
    else             glVertexAttrib4f(2, 0.86f, 0.90f, 0.94f, 0.28f);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDepthMask(GL_TRUE);
    glBindVertexArray(0);
}

static void ensureCustomSkyboxTex(int skyIdx, int skyGen) {
    if (skyIdx != 7) return;
    if (gCustomSkyTex != 0 && gCustomSkyGenLoaded == skyGen) return;
    gCustomSkyGenLoaded = skyGen;
    if (gCustomSkyTex != 0) { glDeleteTextures(1, &gCustomSkyTex); gCustomSkyTex = 0; }
    jstring jp = G.env->NewStringUTF("@skybox");
    jobject bmp = G.env->CallObjectMethod(G.activity, G.mDecodeAsset, jp);
    jniCheck();
    G.env->DeleteLocalRef(jp);
    if (bmp) {
        gCustomSkyTex = textureFromBitmap(bmp, true, false);
        G.env->DeleteLocalRef(bmp);
    }
}

static void drawCustomSkybox(const M4 &vp, V3 eyePos, int skyIdx, float fade, double timeSec) {
    if (skyIdx <= 0 || fade <= 0.002f) return;
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glUseProgram(progSky);
    glUniformMatrix4fv(uSkyVP, 1, GL_FALSE, vp.m);
    glUniform3f(uSkyEye, eyePos.x, eyePos.y, eyePos.z);
    glUniform1i(uSkyMode, skyIdx);
    glUniform1f(uSkyTime, (float) timeSec);
    glUniform1f(uSkyFade, fade);
    glUniform1i(uSkySrgb, G.srgb ? 1 : 0);
    bool hasT = (skyIdx == 7 && gCustomSkyTex != 0);
    glUniform1i(uSkyHasTex, hasT ? 1 : 0);
    if (hasT) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, gCustomSkyTex);
        glUniform1i(uSkyTex, 0);
    }
    glBindVertexArray(skyVao);
    glDrawArrays(GL_TRIANGLES, 0, 36);
    glBindVertexArray(0);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
}

// Steam Frame room: what the settings ask for (set from Java), and what is shown now (colours glide to a new choice like SteamVR's do)
static struct FrameEnv {
    std::mutex mtx;
    float want[24] = {0}, col[12] = {0};
    bool have = false;
    double phase = 0, hue = 0;
    float shafts = 1.f;
    GLuint prog = 0, noise = 0, img = 0, imgNew = 0;
    float noiseScale = 1.f;
    std::vector<uint32_t> pix; int pw = 0, ph = 0, row = 0; bool pixNew = false;
} gFrameEnv;

static void hueTurn(float *c, float t) {
    float mx = std::max({c[0], c[1], c[2]}), mn = std::min({c[0], c[1], c[2]}), d = mx - mn, h = 0;
    if (d < 1e-4f) return;
    if (mx == c[0]) h = (c[1] - c[2]) / d; else if (mx == c[1]) h = 2.f + (c[2] - c[0]) / d; else h = 4.f + (c[0] - c[1]) / d;
    h = fmodf(h / 6.f + t + 2.f, 1.f) * 6.f;
    float x = d * (1.f - fabsf(fmodf(h, 2.f) - 1.f));
    const float t6[6][3] = {{d, x, 0}, {x, d, 0}, {0, d, x}, {0, x, d}, {x, 0, d}, {d, 0, x}};
    const float *q = t6[std::max(0, std::min(5, (int) h))];
    for (int i = 0; i < 3; i++) c[i] = q[i] + mn;
}

/** Once per frame (not per eye). */
static void tickFrameEnv(float dt) {
    FrameEnv &E = gFrameEnv;
    std::lock_guard<std::mutex> lk(E.mtx);
    if (E.want[0] < 0.5f) return;
    const float *w = E.want;
    const float k = E.have ? 1.f - expf(-dt * 2.8f) : 1.f;
    for (int i = 0; i < 12; i++) E.col[i] += (w[1 + i] * w[16] - E.col[i]) * k;
    E.shafts += ((w[17] > 0.5f ? 1.f : 0.f) - E.shafts) * (E.have ? 1.f - expf(-dt * 1.8f) : 1.f);
    E.have = true;
    E.phase += dt * 0.001 * w[14];
    E.hue += dt * w[18];
    if (E.pixNew && !E.pix.empty()) {            // a new background picture goes up in strips, so nothing stutters
        if (E.row == 0) {
            if (E.imgNew) glDeleteTextures(1, &E.imgNew);
            glGenTextures(1, &E.imgNew);
            glBindTexture(GL_TEXTURE_2D, E.imgNew);
            glTexStorage2D(GL_TEXTURE_2D, 1, G.srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, E.pw, E.ph);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        int n = std::min(96, E.ph - E.row);
        glBindTexture(GL_TEXTURE_2D, E.imgNew);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, E.row, E.pw, n, GL_RGBA, GL_UNSIGNED_BYTE, E.pix.data() + (size_t) E.row * E.pw);
        E.row += n;
        if (E.row >= E.ph) {
            if (E.img) glDeleteTextures(1, &E.img);
            E.img = E.imgNew; E.imgNew = 0; E.row = 0; E.pixNew = false;
            std::vector<uint32_t>().swap(E.pix);
        }
        glBindTexture(GL_TEXTURE_2D, 0);
    }
}

/** Draws Steam Frame's room behind everything. False when it isn't in use (then the 3D home is drawn). */
static bool drawFrameEnv(const M4 &vp, V3 eye, float fade) {
    FrameEnv &E = gFrameEnv;
    std::lock_guard<std::mutex> lk(E.mtx);
    if (E.want[0] < 0.5f || !E.have) return false;
    const bool image = E.want[0] > 1.5f && E.img != 0;
    if (!E.prog) {
        E.prog = program(AURORA_VS, AURORA_FS);
        std::vector<unsigned char> m(AURORA_NOISE, AURORA_NOISE + 64);
        glGenTextures(1, &E.noise);
        glBindTexture(GL_TEXTURE_2D, E.noise);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexStorage2D(GL_TEXTURE_2D, 7, GL_R8, 64, 1);
        for (int l = 0, n = 64; l < 7; l++, n >>= 1) {
            glTexSubImage2D(GL_TEXTURE_2D, l, 0, 0, n, 1, GL_RED, GL_UNSIGNED_BYTE, m.data());
            if (n == 1) { E.noiseScale = 85.f / std::max(1, (int) m[0]); break; }
            for (int i = 0; i < n / 2; i++) m[i] = (unsigned char) ((m[2 * i] + m[2 * i + 1] + 1) >> 1);
        }
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    const GLuint pr = E.prog;
    glUseProgram(pr);
    static GLuint had = 0;
    static GLint uVP, uEye, uC, uK, uT, uRot, uDome, uMode, uSrgb, uNoise, uImg;
    if (had != pr) {
        had = pr;
        auto u = [&](const char *n) { return glGetUniformLocation(pr, n); };
        uVP = u("uVP"); uEye = u("uEye"); uC = u("uC"); uK = u("uK"); uT = u("uT"); uRot = u("uRot"); uDome = u("uDome");
        uMode = u("uMode"); uSrgb = u("uSrgb"); uNoise = u("uNoise"); uImg = u("uImg");
    }
    const float *w = E.want;
    float c[12];
    memcpy(c, E.col, sizeof c);
    for (int i = 0; i < 4; i++) {
        if (w[18] > 0.0001f) hueTurn(c + i * 3, (float) fmod(E.hue, 1.0));
        for (int j = 0; j < 3; j++) {             // the shader squares its colours
            float v = std::max(0.f, std::min(1.f, c[i * 3 + j]));
            v = v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f);
            c[i * 3 + j] = sqrtf(v);
        }
    }
    float inv = 1.f / std::max(0.0025f, std::min(100.f, 0.67f * std::max(0.01f, w[15]))), rot = w[13] * 0.01745329f;
    glUniformMatrix4fv(uVP, 1, GL_FALSE, vp.m);
    glUniform3f(uEye, eye.x, eye.y, eye.z);
    glUniform3fv(uC, 4, c);
    glUniform4f(uK, inv, inv * 0.25f, w[20], (1.f - E.shafts) * 6.f);
    glUniform4f(uT, (float) E.phase, E.noiseScale, w[19] * fade, 0.f);
    glUniform4f(uRot, cosf(rot), -sinf(rot), sinf(rot), cosf(rot));
    glUniform3f(uDome, w[21], w[22], w[23]);
    glUniform1i(uMode, image ? 2 : 1);
    glUniform1i(uSrgb, G.srgb ? 1 : 0);
    glUniform1i(uNoise, 0);
    glUniform1i(uImg, 1);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, image ? E.img : E.noise);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, E.noise);
    glBindVertexArray(skyVao);
    glDrawArrays(GL_TRIANGLES, 0, 36);
    glBindVertexArray(0);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    return true;
}

static void tickRiftBeltAnims(float dt) {
    // Official Oculus 1.43 Module 3327 (FLYOUT_FADE_DURATION_MS=100ms) & Module 3325 (Tooltip fadeDuration=50ms) animations
    if (isRift2Ui()) {
        bool flyOpen = G.solid[P_DOCK][6] > G.solid[P_DOCK][4];
        float flyTgt = flyOpen ? 1.f : 0.f;
        float flyStep = dt / 0.100f;
        if (gRiftFlyoutAnim < flyTgt) gRiftFlyoutAnim = std::min(flyTgt, gRiftFlyoutAnim + flyStep);
        else gRiftFlyoutAnim = std::max(flyTgt, gRiftFlyoutAnim - flyStep);

        bool tipOpen = G.solid[P_DOCK][10] > G.solid[P_DOCK][8];
        float tipTgt = tipOpen ? 1.f : 0.f;
        float tipStep = dt / 0.050f;
        if (tipOpen) gRiftTipU = std::max(0.06f, std::min(0.94f, G.solid[P_DOCK][8] / 1440.f));
        if (gRiftTipAnim < tipTgt) gRiftTipAnim = std::min(tipTgt, gRiftTipAnim + tipStep);
        else gRiftTipAnim = std::max(tipTgt, gRiftTipAnim - tipStep);
    } else {
        gRiftFlyoutAnim = 0.f;
        gRiftTipAnim = 0.f;
    }
}

static void drawTeleportArc(const M4 &vp, V3 eyePos) {
    if (!gTpAiming || gTpArcN < 2) return;
    SV verts[1024];
    int nv = 0;
    auto pushTri = [&](const SV &a, const SV &b, const SV &c) {
        if (nv + 3 <= 1024) { verts[nv++] = a; verts[nv++] = b; verts[nv++] = c; }
    };
    float cr = gTpValid ? 0.22f : 0.98f;
    float cg = gTpValid ? 0.72f : 0.20f;
    float cb = gTpValid ? 1.00f : 0.20f;
    float totLen = std::max(0.1f, gTpArcS[gTpArcN - 1]);
    float tFlow = (float) fmod(G.envTime * 3.8, 1.0);
    for (int i = 0; i + 1 < gTpArcN; i++) {
        V3 p0 = gTpArc[i], p1 = gTpArc[i + 1];
        V3 d = sub(p1, p0);
        float dl = len(d);
        if (dl < 1e-4f) continue;
        V3 dir = mul(d, 1.f / dl);
        V3 side = cross(dir, sub(eyePos, mul(add(p0, p1), 0.5f)));
        float sl = len(side);
        side = sl > 1e-4f ? mul(side, 1.f / sl) : v3(1, 0, 0);
        float s0m = gTpArcS[i], s1m = gTpArcS[i + 1];
        float f0 = s0m / totLen, f1 = s1m / totLen;
        // Uniform width ribbon (subtle taper right at the hand) — zero distance stretching!
        float w0 = 0.0045f + 0.0048f * std::min(1.f, f0 * 5.f);
        float w1 = 0.0045f + 0.0048f * std::min(1.f, f1 * 5.f);
        // Smooth metric-spaced animated flow pulse so dashes never stretch across long arcs
        float p0v = 0.72f + 0.28f * sinf((s0m * 5.5f - tFlow * 6.2831853f));
        float p1v = 0.72f + 0.28f * sinf((s1m * 5.5f - tFlow * 6.2831853f));
        float a0 = (0.28f + 0.62f * f0) * p0v;
        float a1 = (0.28f + 0.62f * f1) * p1v;
        V3 q0 = sub(p0, mul(side, w0)), q1 = add(p0, mul(side, w0));
        V3 q2 = add(p1, mul(side, w1)), q3 = sub(p1, mul(side, w1));
        SV v0 = {q0.x, q0.y, q0.z, 0, 0, cr, cg, cb, a0}, v1 = {q1.x, q1.y, q1.z, 1, 0, cr, cg, cb, a0};
        SV v2 = {q2.x, q2.y, q2.z, 1, 1, cr, cg, cb, a1}, v3v = {q3.x, q3.y, q3.z, 0, 1, cr, cg, cb, a1};
        pushTri(v0, v1, v2);
        pushTri(v0, v2, v3v);
    }
    // Crisp landing ring oriented to hit surface normal (cyan-blue on valid floor, RED with X when blocked by barrier/void!)
    V3 nrm = len(gTpNormal) > 0.1f ? norm(gTpNormal) : v3(0, 1, 0);
    V3 ref = fabsf(nrm.y) < 0.85f ? v3(0, 1, 0) : v3(0, 0, 1);
    V3 tx = norm(cross(ref, nrm));
    V3 tz = cross(nrm, tx);
    V3 rc = add(gTpDest, mul(nrm, 0.024f));
    const int SEG = 32;
    float rIn = 0.185f, rOut = 0.240f;
    float rCr = gTpValid ? 0.80f : 1.00f, rCg = gTpValid ? 0.95f : 0.42f, rCb = gTpValid ? 1.00f : 0.42f;
    for (int s = 0; s < SEG; s++) {
        float ang0 = (float) s * 6.2831853f / SEG;
        float ang1 = (float) (s + 1) * 6.2831853f / SEG;
        V3 d0 = add(mul(tx, cosf(ang0)), mul(tz, sinf(ang0)));
        V3 d1 = add(mul(tx, cosf(ang1)), mul(tz, sinf(ang1)));
        V3 pi0 = add(rc, mul(d0, rIn)), po0 = add(rc, mul(d0, rOut));
        V3 po1 = add(rc, mul(d1, rOut)), pi1 = add(rc, mul(d1, rIn));
        SV i0 = {pi0.x, pi0.y, pi0.z, 0, 0, cr, cg, cb, 0.92f};
        SV o0 = {po0.x, po0.y, po0.z, 1, 0, rCr, rCg, rCb, 0.92f};
        SV o1 = {po1.x, po1.y, po1.z, 1, 1, rCr, rCg, rCb, 0.92f};
        SV i1 = {pi1.x, pi1.y, pi1.z, 0, 1, cr, cg, cb, 0.92f};
        pushTri(i0, o0, o1);
        pushTri(i0, o1, i1);
    }
    if (!gTpValid) {
        // Red blocked "X" inside the ring so barriers / out-of-bounds areas are unmistakably clear
        float xl = 0.115f, xw = 0.022f;
        for (int k = 0; k < 2; k++) {
            V3 a = k == 0 ? norm(add(tx, tz)) : norm(sub(tx, tz));
            V3 b = k == 0 ? norm(sub(tx, tz)) : mul(norm(add(tx, tz)), -1.f);
            V3 p0 = add(rc, add(mul(a, -xl), mul(b, -xw)));
            V3 p1 = add(rc, add(mul(a,  xl), mul(b, -xw)));
            V3 p2 = add(rc, add(mul(a,  xl), mul(b,  xw)));
            V3 p3 = add(rc, add(mul(a, -xl), mul(b,  xw)));
            SV s0 = {p0.x, p0.y, p0.z, 0, 0, 1.f, 0.24f, 0.24f, 0.92f};
            SV s1 = {p1.x, p1.y, p1.z, 1, 0, 1.f, 0.24f, 0.24f, 0.92f};
            SV s2 = {p2.x, p2.y, p2.z, 1, 1, 1.f, 0.24f, 0.24f, 0.92f};
            SV s3 = {p3.x, p3.y, p3.z, 0, 1, 1.f, 0.24f, 0.24f, 0.92f};
            pushTri(s0, s1, s2);
            pushTri(s0, s2, s3);
        }
    }
    if (nv <= 0) return;
    glUseProgram(progShape);
    glUniformMatrix4fv(uShVP, 1, GL_FALSE, vp.m);
    M4 I = ident();
    glUniformMatrix4fv(uShModel, 1, GL_FALSE, I.m);
    glUniform1i(uShMode, 0);
    glUniform1f(uShAlpha, 1.f);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    glBindVertexArray(tpArcVao);
    glBindBuffer(GL_ARRAY_BUFFER, tpArcVbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr) (nv * sizeof(SV)), verts);
    glDrawArrays(GL_TRIANGLES, 0, nv);
    glDepthMask(GL_TRUE);
    glBindVertexArray(0);
}

static void drawPassthroughEdgeMask() {
    // Masks the outermost 2.6% left & right eye edges to opaque black in Passthrough so faint environment
    // lines beyond the Quest 2 passthrough camera FOV never seep through at the periphery.
    glUseProgram(progShape);
    M4 I = ident();
    glUniformMatrix4fv(uShVP, 1, GL_FALSE, I.m);
    glUniformMatrix4fv(uShModel, 1, GL_FALSE, I.m);
    glUniform1i(uShMode, 0);
    glUniform1f(uShAlpha, 1.f);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    const float w = 0.052f; // 2.6% of NDC [-1..1] width, smoothly feathered inward
    SV v[12] = {
        {-1.f, -1.f, 0, 0, 0, 0, 0, 0, 1.f}, {-1.f + w, -1.f, 0, 0, 0, 0, 0, 0, 0.f}, {-1.f + w, 1.f, 0, 0, 0, 0, 0, 0, 0.f},
        {-1.f, -1.f, 0, 0, 0, 0, 0, 0, 1.f}, {-1.f + w,  1.f, 0, 0, 0, 0, 0, 0, 0.f}, {-1.f,     1.f, 0, 0, 0, 0, 0, 0, 1.f},
        { 1.f - w, -1.f, 0, 0, 0, 0, 0, 0, 0.f}, {1.f, -1.f, 0, 0, 0, 0, 0, 0, 1.f}, {1.f, 1.f, 0, 0, 0, 0, 0, 0, 1.f},
        { 1.f - w, -1.f, 0, 0, 0, 0, 0, 0, 0.f}, {1.f,  1.f, 0, 0, 0, 0, 0, 0, 1.f}, {1.f - w, 1.f, 0, 0, 0, 0, 0, 0, 0.f},
    };
    glBindVertexArray(dynVao);
    glBindBuffer(GL_ARRAY_BUFFER, dynVbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof v, v);
    glDrawArrays(GL_TRIANGLES, 0, 12);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glBindVertexArray(0);
}

static void drawLaser(const M4 &vp, V3 eyePos, const Laser &laser) {
    if (!laser.show) return;
    bool r2Ui = isRift2Ui();
    if (r2Ui) {
        // Frame-rate independent Oculus 1.43 Dash laser & cursor animations (advances once per frame across both stereo eyes)
        double nowT = G.envTime;
        float dtA = (gR2LastAnimT < 0.0) ? 0.016f : (float) std::max(0.0, std::min(0.06, nowT - gR2LastAnimT));
        if (dtA > 0.0005f) {
            gR2LastAnimT = nowT;
            V3 dHit = sub(laser.b, laser.a);
            float tgtLen = laser.hit ? std::max(0.08f, len(dHit)) : 0.44f;
            float lRate = laser.hit ? 22.f : 12.f;
            gR2LaserLen += (tgtLen - gR2LaserLen) * (1.f - expf(-dtA * lRate));
            float tgtHov = (laser.hit && laser.dotAlpha > 0.05f) ? 1.f : 0.f;
            gR2CursorHover += (tgtHov - gR2CursorHover) * (1.f - expf(-dtA * (tgtHov > gR2CursorHover ? 20.f : 16.f)));
            bool trigNow = laser.active || laser.trigger > 0.55f;
            if (trigNow && !gR2PrevTrig && laser.hit) gR2ClickPulse = 0.01f;
            gR2PrevTrig = trigNow;
            if (gR2ClickPulse > 0.f) {
                gR2ClickPulse += dtA / 0.24f;
                if (gR2ClickPulse >= 1.f) gR2ClickPulse = 0.f;
            }
        }
    }
    glUseProgram(progShape);
    glUniformMatrix4fv(uShVP, 1, GL_FALSE, vp.m);
    glUniform1f(uShAlpha, 1);
    glUniform1i(uShMode, 0);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glBindVertexArray(dynVao);
    glBindBuffer(GL_ARRAY_BUFFER, dynVbo);
    glDepthMask(GL_FALSE);
    if (!laser.directTouch) {
        V3 diff = sub(laser.b, laser.a);
        float hitDist = len(diff);
        V3 d = hitDist > 1e-4f ? mul(diff, 1.f / hitDist) : v3(0, 0, -1);
        V3 side = norm(cross(d, sub(eyePos, laser.a)));
        bool v57Beam = isV57Ui();
        bool h1Beam  = isHome1Ui();
        bool stBeam  = isSteamUi();
        bool r2Beam  = r2Ui;
        if (r2Beam) {
            // Exact Oculus 1.43 laser.glfx: UIDrawLaserHead (parabolic glowing origin) + UIDrawLaserTail (3-stop gradient extending to hit cursor)
            float press = std::max(0.f, std::min(1.f, laser.active ? 1.f : laser.trigger));
            float curLen = laser.hit ? std::min(hitDist, std::max(0.06f, gR2LaserLen)) : std::max(0.10f, gR2LaserLen);
            float headLen = std::min(0.018f, curLen * 0.25f);
            float wBase = (0.0020f + 0.0006f * press);
            float wTip  = (0.0014f + 0.0005f * press);
            V3 hA = add(laser.a, mul(d, -0.004f));
            V3 hB = add(hA, mul(d, headLen));
            V3 tB = add(laser.a, mul(d, curLen));
            // 3-stop official Oculus Dash laser colors: luminous white-cyan tip -> electric Oculus Blue mid -> smooth tail fade
            float tipR = 0.84f + 0.16f * press, tipG = 0.96f + 0.04f * press, tipB = 1.00f, tipA = 0.96f;
            float midR = 0.14f + 0.26f * press, midG = 0.68f + 0.22f * press, midB = 1.00f, midA = 0.82f + 0.14f * press;
            float endR = 0.04f + 0.14f * press, endG = 0.50f + 0.22f * press, endB = 1.00f, endA = laser.hit ? (0.58f + 0.28f * press) : 0.0f;
            M4 I = ident();
            glUniformMatrix4fv(uShModel, 1, GL_FALSE, I.m);
            // Pass 1: UIDrawLaserHead (parabolic rounded origin tip)
            V3 hp0 = sub(hA, mul(side, wBase)), hp1 = add(hA, mul(side, wBase));
            V3 hp2 = add(hB, mul(side, wBase)), hp3 = sub(hB, mul(side, wBase));
            SV hv[6] = {
                {hp0.x, hp0.y, hp0.z, 0.f, 0.f, tipR, tipG, tipB, tipA},
                {hp1.x, hp1.y, hp1.z, 0.f, 1.f, tipR, tipG, tipB, tipA},
                {hp2.x, hp2.y, hp2.z, 1.f, 1.f, tipR, tipG, tipB, tipA},
                {hp0.x, hp0.y, hp0.z, 0.f, 0.f, tipR, tipG, tipB, tipA},
                {hp2.x, hp2.y, hp2.z, 1.f, 1.f, tipR, tipG, tipB, tipA},
                {hp3.x, hp3.y, hp3.z, 1.f, 0.f, tipR, tipG, tipB, tipA}
            };
            glUniform1i(uShMode, 6);
            glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof hv, hv);
            glDrawArrays(GL_TRIANGLES, 0, 6);
            // Pass 2: UIDrawLaserTail (3-stop gradient u_tipColor -> u_midColor -> u_endColor)
            V3 tp0 = sub(hB, mul(side, wBase)), tp1 = add(hB, mul(side, wBase));
            V3 tp2 = add(tB, mul(side, wTip)),  tp3 = sub(tB, mul(side, wTip));
            SV tv[6] = {
                {tp0.x, tp0.y, tp0.z, 0.f, 0.f, tipR, tipG, tipB, tipA},
                {tp1.x, tp1.y, tp1.z, 0.f, 1.f, tipR, tipG, tipB, tipA},
                {tp2.x, tp2.y, tp2.z, 1.f, 1.f, tipR, tipG, tipB, tipA},
                {tp0.x, tp0.y, tp0.z, 0.f, 0.f, tipR, tipG, tipB, tipA},
                {tp2.x, tp2.y, tp2.z, 1.f, 1.f, tipR, tipG, tipB, tipA},
                {tp3.x, tp3.y, tp3.z, 1.f, 0.f, tipR, tipG, tipB, tipA}
            };
            glUniform4f(uShRect, midR, midG, midB, midA);
            glUniform4f(uShHot,  endR, endG, endB, endA);
            glUniform1i(uShMode, 7);
            glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof tv, tv);
            glDrawArrays(GL_TRIANGLES, 0, 6);
        } else {
            // SteamVR 2.x: crisp sky-blue laser beam (#47B6E6) matching screenshot; Home 1.0: glowing cyan; v57: crisp white; v44/v17/v1: slim controller beam
            float maxBeam = stBeam
                    ? (laser.hit ? hitDist : 1.15f)
                    : h1Beam
                    ? (laser.hit ? hitDist : 1.15f)
                    : v57Beam
                    ? (laser.hit ? std::min(hitDist, 0.34f) : 0.26f)
                    : (laser.hit ? std::min(hitDist, 0.36f) : 0.28f);
            V3 rayA = add(laser.a, mul(d, stBeam ? 0.004f : -0.008f));
            V3 rayB = add(laser.a, mul(d, std::max(0.03f, maxBeam)));
            float w0 = stBeam ? 0.00055f : h1Beam ? 0.0018f : (v57Beam ? 0.0020f : 0.00095f);
            float w1 = stBeam ? 0.00068f : h1Beam ? 0.0024f : (v57Beam ? 0.0027f : 0.0015f);
            V3 p0 = sub(rayA, mul(side, w0)), p1 = add(rayA, mul(side, w0));
            V3 p2 = add(rayB, mul(side, w1)), p3 = sub(rayB, mul(side, w1));
            float lr = stBeam ? (laser.active ? 0.52f : 0.27f) : h1Beam ? (laser.active ? 0.55f : 0.20f) : (laser.active ? (v57Beam ? 0.85f : 0.19f) : 1.0f);
            float lg = stBeam ? (laser.active ? 0.88f : 0.72f) : h1Beam ? (laser.active ? 0.88f : 0.65f) : (laser.active ? (v57Beam ? 0.93f : 0.49f) : 1.0f);
            float lb = stBeam ? (laser.active ? 1.00f : 0.91f) : h1Beam ? 1.00f : (laser.active ? (v57Beam ? 1.00f : 0.95f) : 1.0f);
            float aStart = stBeam ? 0.94f : h1Beam ? 0.92f : (v57Beam ? 0.78f : 0.62f);
            float aEnd   = stBeam ? (laser.hit ? 0.98f : 0.0f) : h1Beam ? (laser.hit ? 0.55f : 0.0f) : 0.0f;
            SV a0 = {p0.x, p0.y, p0.z, 0, 0, lr, lg, lb, aStart}, a1 = {p1.x, p1.y, p1.z, 0, 0, lr, lg, lb, aStart};
            SV a2 = {p2.x, p2.y, p2.z, 0, 0, lr, lg, lb, aEnd},   a3 = {p3.x, p3.y, p3.z, 0, 0, lr, lg, lb, aEnd};
            SV v[6] = {a0, a1, a2, a0, a2, a3};
            glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof v, v);
            M4 I = ident();
            glUniformMatrix4fv(uShModel, 1, GL_FALSE, I.m);
            glDrawArrays(GL_TRIANGLES, 0, 6);
        }
    }
    if (laser.dotAlpha > 0.01f) {
        // Authentic cursor: Rift Core 2.0 dot+ring+ripple (cursor.glfx), SteamVR 2.0 luminous cyan dot, Quest v57 thin hollow white ring, or classic white dot
        bool r2Cur  = r2Ui;
        bool stCur  = !r2Cur && isSteamUi();
        bool v57Cur = !r2Cur && !stCur && (isV57Ui() || laser.directTouch);
        float trigFill = laser.directTouch
                ? (laser.active ? 1.0f : std::max(0.f, (laser.dtProx - 0.35f) * 0.65f))
                : std::max(0.f, std::min(1.f, laser.active ? 1.f : laser.trigger));
        float eyeDist = std::max(0.55f, std::min(4.5f, len(sub(laser.b, eyePos))));
        float r = laser.directTouch
                ? (0.0076f - 0.0034f * std::max(0.f, std::min(1.f, laser.dtProx)))
                : (r2Cur ? (0.0078f * eyeDist) : stCur ? (0.0036f * eyeDist * (1.0f - 0.14f * trigFill)) : ((v57Cur ? 0.0078f : 0.0034f) * eyeDist * (v57Cur ? (1.0f - 0.16f * trigFill) : (1.0f - 0.17f * trigFill))));
        float dr = stCur ? (laser.active ? 0.75f : 0.32f) : 1.f;
        float dg = stCur ? (laser.active ? 0.96f : 0.80f) : 1.f;
        float db = 1.f;
        SV c[6] = {{-r, -r, 0, 0, 0, dr, dg, db, 1}, {r, -r, 0, 1, 0, dr, dg, db, 1}, {r, r, 0, 1, 1, dr, dg, db, 1},
                   {-r, -r, 0, 0, 0, dr, dg, db, 1}, {r, r, 0, 1, 1, dr, dg, db, 1}, {-r, r, 0, 0, 1, dr, dg, db, 1}};
        glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof c, c);
        M4 m = trs(add(laser.b, qrot(laser.hitRot, v3(0, 0, 0.0025f))), laser.hitRot, v3(1, 1, 1));
        glUniformMatrix4fv(uShModel, 1, GL_FALSE, m.m);
        glUniform1f(uShAlpha, laser.dotAlpha);
        glUniform4f(uShRect, trigFill, stCur ? 3.f : (r2Cur ? 2.f : (v57Cur ? 1.f : 0.f)), r2Cur ? gR2CursorHover : 0.f, r2Cur ? gR2ClickPulse : 0.f);
        glUniform1i(uShMode, 1);
        glDisable(GL_DEPTH_TEST);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glEnable(GL_DEPTH_TEST);
    }
    glDepthMask(GL_TRUE);
    glBindVertexArray(0);
}

// warm "night display" tint over the shell's view (uses immutable quadVao so Adreno tiled GPUs never race dynVbo!)
static void drawNightTint() {
    glUseProgram(progShape);
    M4 I = ident();
    M4 S2 = trs(v3(0, 0, 0), {0, 0, 0, 1}, v3(2, 2, 1));
    glUniformMatrix4fv(uShVP, 1, GL_FALSE, I.m);
    glUniformMatrix4fv(uShModel, 1, GL_FALSE, S2.m);
    glUniform1f(uShAlpha, 1.f);
    glUniform1i(uShMode, 2);
    glBindVertexArray(quadVao);
    glVertexAttrib4f(2, 1.0f, 0.84f, 0.64f, 1.0f);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_DST_COLOR, GL_ZERO, GL_ZERO, GL_ONE);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glBindVertexArray(0);
}

// Accessibility > Vision > Color Correction overlay (1=Deuteranomaly, 2=Protanomaly, 3=Tritanomaly, 4=High-Contrast Tint)
static void drawColorFilter(int mode) {
    if (mode <= 0 || mode > 4) return;
    float r = 1.f, g = 1.f, b = 1.f;
    if (mode == 1) { r = 1.00f; g = 0.88f; b = 0.96f; }       // Deuteranomaly red-green separation shift
    else if (mode == 2) { r = 0.92f; g = 1.00f; b = 0.96f; }  // Protanomaly red-green separation shift
    else if (mode == 3) { r = 1.00f; g = 0.96f; b = 0.80f; }  // Tritanomaly blue-yellow separation shift
    else if (mode == 4) { r = 0.86f; g = 0.86f; b = 0.86f; }  // Low-glare / dimmed contrast tint
    glUseProgram(progShape);
    M4 I = ident();
    M4 S2 = trs(v3(0, 0, 0), {0, 0, 0, 1}, v3(2, 2, 1));
    glUniformMatrix4fv(uShVP, 1, GL_FALSE, I.m);
    glUniformMatrix4fv(uShModel, 1, GL_FALSE, S2.m);
    glUniform1f(uShAlpha, 1.f);
    glUniform1i(uShMode, 2);
    glBindVertexArray(quadVao);
    glVertexAttrib4f(2, r, g, b, 1.0f);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_DST_COLOR, GL_ZERO, GL_ZERO, GL_ONE);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glBindVertexArray(0);
}

// Zero-Swim Center-1:1 Peripheral-Stretch FOV Warp (keeps center 1:1 with head rotation so ZERO VOR swimming,
// while smoothly stretching/packing extra FOV into the edges & corners with ZERO black square!)
struct HomeFovWarpState {
    GLuint prog = 0;
    bool progFailed = false;
    GLint uTex = -1, uRealTan = -1, uGameTan = -1, uSubRect = -1, uWarpX = -1, uWarpY = -1;
    GLuint fbo[2] = {0, 0}, tex[2] = {0, 0}, depth[2] = {0, 0};
    int w[2] = {0, 0}, h[2] = {0, 0};
    bool srgb[2] = {false, false};
};
static HomeFovWarpState gHomeFov;

/** How much the middle of the picture takes part in a field of view of s (1 = as it is). In a game on a screen all of it shrinks; in VR the middle
 *  then turns at another speed than your head, which makes people sick. Half of the change is as much as new glasses do. The edges take the rest. */
static inline float homeFovMiddle(float a0, float s) { return 0.5f * (std::min(1.28f, std::max(0.25f, atanf(tanf(a0) * s))) / a0 - 1.f); }
static inline float evalHomeFovAngle(float a, float a0, float k, float p, float c) {
    float u = fabsf(a) / a0;
    return a * (1.0f + c + k * powf(std::max(u, 1e-6f), p - 1.0f));
}

static void computeHomeFovAxis(float a0, float s, float maxP, float c, float &outK, float &outP) {
    float b0 = std::min(1.28f, std::max(0.25f, atanf(tanf(a0) * s)));
    float k = b0 / a0 - 1.f - c;
    float p = (k < -1e-4f) ? std::min(maxP, (0.85f + c) / (-k)) : maxP;
    outK = k; outP = std::max(1.05f, p);
}

static inline float scaleRectilinearFov(float a, float s) {
    return std::max(-1.32f, std::min(1.32f, atanf(tanf(a) * s)));
}

static bool ensureHomeFovWarp(int e, int w, int h) {
    if (gHomeFov.progFailed) return false;
    if (!gHomeFov.prog) {
        const char *vs = R"(#version 300 es
layout(location=0) in vec3 aPos;
layout(location=1) in vec2 aUV;
out vec2 vUV;
void main() {
    gl_Position = vec4(aPos.xy * 2.0, 0.0, 1.0);
    vUV = vec2(aUV.x, 1.0 - aUV.y);
})";
        const char *fs = R"(#version 300 es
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
        GLuint p = program(vs, fs);
        GLint ok = 0;
        if (p) glGetProgramiv(p, GL_LINK_STATUS, &ok);
        if (!p || !ok) {
            if (p) glDeleteProgram(p);
            gHomeFov.progFailed = true;
            LOGE("HomeFovWarp shader program failed to link!");
            return false;
        }
        gHomeFov.prog     = p;
        gHomeFov.uTex     = glGetUniformLocation(gHomeFov.prog, "uTex");
        gHomeFov.uRealTan = glGetUniformLocation(gHomeFov.prog, "uRealTan");
        gHomeFov.uGameTan = glGetUniformLocation(gHomeFov.prog, "uGameTan");
        gHomeFov.uSubRect = glGetUniformLocation(gHomeFov.prog, "uSubRect");
        gHomeFov.uWarpX   = glGetUniformLocation(gHomeFov.prog, "uWarpX");
        gHomeFov.uWarpY   = glGetUniformLocation(gHomeFov.prog, "uWarpY");
    }
    if (gHomeFov.fbo[e] && gHomeFov.w[e] == w && gHomeFov.h[e] == h && gHomeFov.srgb[e] == G.srgb) return true;
    if (gHomeFov.fbo[e])   { glDeleteFramebuffers(1, &gHomeFov.fbo[e]); gHomeFov.fbo[e] = 0; }
    if (gHomeFov.tex[e])   { glDeleteTextures(1, &gHomeFov.tex[e]); gHomeFov.tex[e] = 0; }
    if (gHomeFov.depth[e]) { glDeleteRenderbuffers(1, &gHomeFov.depth[e]); gHomeFov.depth[e] = 0; }
    glGenTextures(1, &gHomeFov.tex[e]);
    glBindTexture(GL_TEXTURE_2D, gHomeFov.tex[e]);
    glTexImage2D(GL_TEXTURE_2D, 0, G.srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    glGenRenderbuffers(1, &gHomeFov.depth[e]);
    glBindRenderbuffer(GL_RENDERBUFFER, gHomeFov.depth[e]);
    const bool ms = !G.eyes[e].noMsaa && G.fbTexMS && G.rbStorageMS && G.msaaSamples >= 2;       // smooth edges, as without the bending
    if (ms) G.rbStorageMS(GL_RENDERBUFFER, G.msaaSamples, GL_DEPTH_COMPONENT24, w, h);
    else glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);
    glGenFramebuffers(1, &gHomeFov.fbo[e]);
    glBindFramebuffer(GL_FRAMEBUFFER, gHomeFov.fbo[e]);
    if (ms) G.fbTexMS(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gHomeFov.tex[e], 0, G.msaaSamples);
    else glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gHomeFov.tex[e], 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, gHomeFov.depth[e]);
    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (st != GL_FRAMEBUFFER_COMPLETE) {
        LOGE("HomeFovWarp FBO %d incomplete: 0x%x", e, (unsigned) st);
        glDeleteFramebuffers(1, &gHomeFov.fbo[e]); gHomeFov.fbo[e] = 0;
        glDeleteTextures(1, &gHomeFov.tex[e]); gHomeFov.tex[e] = 0;
        glDeleteRenderbuffers(1, &gHomeFov.depth[e]); gHomeFov.depth[e] = 0;
        return false;
    }
    gHomeFov.w[e] = w; gHomeFov.h[e] = h; gHomeFov.srgb[e] = G.srgb;
    return true;
}

// Quest-style full-screen black transition fade (uses static quadVao — zero dynVbo hazard on Adreno GPUs!)
static void drawFovMask(float fovScale) {
    if (fovScale >= 0.995f) return;
    float rOut = std::max(0.46f, std::min(1.02f, fovScale));
    float rIn  = std::max(0.38f, rOut - 0.06f);
    glUseProgram(progShape);
    M4 I = ident();
    M4 S2 = trs(v3(0, 0, 0), {0, 0, 0, 1}, v3(2, 2, 1));
    glUniformMatrix4fv(uShVP, 1, GL_FALSE, I.m);
    glUniformMatrix4fv(uShModel, 1, GL_FALSE, S2.m);
    glUniform1f(uShAlpha, 1.f);
    glUniform1i(uShMode, 8);
    glUniform4f(uShRect, rIn, rOut, 0.f, 0.f);
    glBindVertexArray(quadVao);
    glVertexAttrib4f(2, 0.f, 0.f, 0.f, 1.f);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glBindVertexArray(0);
}

static void drawBlackFade(float a) {
    if (a <= 0.003f) return;
    glUseProgram(progShape);
    M4 I = ident();
    M4 S2 = trs(v3(0, 0, 0), {0, 0, 0, 1}, v3(2, 2, 1));
    glUniformMatrix4fv(uShVP, 1, GL_FALSE, I.m);
    glUniformMatrix4fv(uShModel, 1, GL_FALSE, S2.m);
    glUniform1f(uShAlpha, std::min(1.f, a));
    glUniform1i(uShMode, 0);
    glBindVertexArray(quadVao);
    glVertexAttrib4f(2, 0.f, 0.f, 0.f, 1.f);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    if (a >= 0.995f) {
        glDisable(GL_BLEND);
    } else {
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    }
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glBindVertexArray(0);
}

/** Once per frame: gives the page the head and the hands, takes its newest picture and where its surfaces are. */
static void tickSteam() {
    gSteam.on = false;
    const int had = gSteam.n;
    gSteam.n = 0;
    if (!isSteamUi() || G.shell[S_VOID] > 1.5f || !G.mSteamLayers || !G.steamArr || !G.steamTex) { gSteam.laser = gPhoneLook = gDim = 0.f; return; }
    float f[18 + STEAM_N * STEAM_MAX];
    int k = 0;
    auto put = [&](V3 p, Q4 q) { f[k++] = p.x; f[k++] = p.y; f[k++] = p.z; f[k++] = q.w; f[k++] = q.x; f[k++] = q.y; f[k++] = q.z; };
    put(gHeadNow.p, gHeadNow.q);
    tickDim();
    // a finger that lets go has no pointer any more: keep its last one until the page knows, or a window it carried would jump
    static V3 fp; static Q4 fq; static double fUntil = 0;
    if (G.phoneTouching && G.phoneOnSteam) { const Hand &h = G.hands[G.activeHand]; fp = h.aimPos; fq = h.aimRot; fUntil = G.envTime + .35; }
    const bool late = !G.phoneTouching && G.envTime < fUntil;
    V3 hp[2], rp[2]; Q4 hq[2], rq[2];
    bool finger = false;
    for (int i = 0; i < 2; i++) {
        const Hand &h = G.hands[i];
        const Q4 &g = h.gripRot;
        const bool grip = h.gripValid && g.x * g.x + g.y * g.y + g.z * g.z + g.w * g.w > .5f, ok = grip || h.aimValid;      // the phone's controllers have no grip
        hp[i] = grip ? h.gripPos : ok ? h.aimPos : add(gHeadNow.p, qrot(gHeadNow.q, v3(i ? .22f : -.22f, -.35f, -.35f)));
        hq[i] = grip ? h.gripRot : ok ? h.aimRot : gHeadNow.q;
        // a finger on a phone is no hand: what is docked to a hand then hangs beside the view
        if (!grip && (!h.aimValid || (h.aimPos.x == gHeadNow.p.x && h.aimPos.y == gHeadNow.p.y && h.aimPos.z == gHeadNow.p.z))) { finger |= i == G.activeHand; hp[i] = add(gHeadNow.p, qrot(gHeadNow.q, v3(i ? .24f : -.24f, -.22f, -.6f))); hq[i] = qmul(gHeadNow.q, qaxis(v3(1, 0, 0), .8f)); }
        put(hp[i], hq[i]);
    }
    for (int i = 0; i < 2; i++) {
        const Hand &h = G.hands[i];
        rp[i] = hp[i]; rq[i] = hq[i];
        if (i == G.activeHand && late) { rp[i] = fp; rq[i] = fq; }
        else if (h.aimValid) { rp[i] = h.aimPos; rq[i] = h.aimRot; }
        put(rp[i], rq[i]);
    }
    f[k++] = (float) (G.activeHand + 2);
    f[k++] = G.hands[G.activeHand].thumbY;
    f[k++] = finger ? 1.f : 0.f;
    G.env->SetFloatArrayRegion(G.steamArr, 0, k, f);
    glActiveTexture(GL_TEXTURE0);
    int n = G.env->CallIntMethod(G.activity, G.mSteamLayers, (jint) G.steamTex, (jboolean) G.srgb, G.steamArr);
    if (G.env->ExceptionCheck()) { jniCheck(); return; }
    if (n < 0) return;
    gSteam.on = true;
    n = std::min(n, STEAM_MAX);
    G.env->GetFloatArrayRegion(G.steamArr, 0, 18 + STEAM_N * n, f);
    memcpy(gSteam.mat, f, sizeof gSteam.mat);
    gSteam.w = f[16]; gSteam.h = f[17];
    steamPlace(f + 18, n, gHeadNow.p, gHeadNow.q, hp, hq, rp, rq);
    {
        Panel &P = G.panels[P_RIGHT];
        V3 p; Q4 q; float w;
        if (G.shell[S_RIGHT] > .003f && P.uw > 0 && P.uh > 0 && !gCustom[P_RIGHT].active && steamBeside((P.uh / (float) P.hpx * P.hm) / (P.uw / (float) P.wpx * P.wm), p, q, w)) {
            gHome[P_RIGHT] = {p, q, w / (P.uw / (float) P.wpx * P.wm)};
            setTarget(P, gHome[P_RIGHT]);
            if (P.alpha < .05f) setPose(P, gHome[P_RIGHT]);
        }
    }
    if (!G.xrMode) {
        bool kb = false;
        for (int i = 0; i < n; i++) kb |= gSteam.l[i].id == 8999999;
        const float to = kb && !G.vrBoxMode ? -.36f : 0.f;
        gPhoneLook += (to - gPhoneLook) * .14f;
        if (fabsf(to - gPhoneLook) < .002f) gPhoneLook = to;
    }
    const Hand &h = G.hands[G.activeHand];
    steamLaser(h.aimValid, h.aimPos, qrot(h.aimRot, v3(0, 0, -1)), G.envTime, had > 0);
}

static void drawSteam(const M4 &vp) {
    static GLuint vao = 0;
    if (!vao) glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glDepthMask(GL_FALSE);
    glDisable(GL_DEPTH_TEST);                               // sorted already; surfaces cut through each other on the Frame too
    int cur = -1;
    static GLint U[2][8];
    static bool got = false;
    if (!got) {
        got = true;
        const char *names[8] = {"uVP", "uModel", "uBox", "uSrc", "uCurve", "uTint", "uTexMat", "uLinearize"};
        for (int p = 0; p < 2; p++) for (int j = 0; j < 8; j++) U[p][j] = glGetUniformLocation(progSteam[p], names[j]);
    }
    for (int i = 0; i < gSteam.n; i++) {
        const SteamLayer &l = gSteam.l[i];
        const float a = l.a * (l.laser ? gSteam.laser : 1.f);
        if (a <= 0.003f) continue;
        if (l.own > 0 && gLayer.kind == 1 && gLayer.f[30] > .5f && (int) lroundf(gLayer.f[16]) == l.own - 1 && l.s[2] > l.s[0] && l.s[3] > l.s[1]) {
            // a film under one of Metulas' own windows (the PC's screen): the same curve, on its part of the window
            const float *f = gLayer.f;
            const float fx0 = (f[17] - l.s[0]) / (l.s[2] - l.s[0]), fx1 = (f[19] - l.s[0]) / (l.s[2] - l.s[0]), fy0 = (f[18] - l.s[1]) / (l.s[3] - l.s[1]), fy1 = (f[20] - l.s[1]) / (l.s[3] - l.s[1]);
            const GLint *q = U[0];
            glUseProgram(progSteam[0]);
            glUniformMatrix4fv(q[0], 1, GL_FALSE, vp.m);
            glUniform1i(glGetUniformLocation(progSteam[0], "uTex"), 0);
            glUniformMatrix4fv(q[6], 1, GL_FALSE, f);
            glUniform1i(q[7], G.srgb ? 1 : 0);
            glBindTexture(GL_TEXTURE_EXTERNAL_OES, G.gpuLayerTex);
            glUniformMatrix4fv(q[1], 1, GL_FALSE, l.w.m);
            glUniform4f(q[2], l.x0 + (l.x1 - l.x0) * fx0, l.x0 + (l.x1 - l.x0) * fx1, l.y1 + (l.y0 - l.y1) * fy1, l.y1 + (l.y0 - l.y1) * fy0);     // left, right, bottom, top
            glUniform4f(q[3], 0.f, 0.f, 1.f, 1.f);
            glUniform2f(q[4], l.R, l.pitch);
            glUniform4f(q[5], l.tint[0], l.tint[1], l.tint[2], a);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, (STEAM_SEG + 1) * 2);
            glBindTexture(GL_TEXTURE_EXTERNAL_OES, 0);
            cur = -1;
        }
        const int p = l.own > 0 ? 1 : 0;
        const GLint *u = U[p];
        if (cur != p) {
            cur = p;
            glUseProgram(progSteam[p]);
            glUniformMatrix4fv(u[0], 1, GL_FALSE, vp.m);
            glUniform1i(glGetUniformLocation(progSteam[p], "uTex"), 0);
            if (p == 0) {
                glUniformMatrix4fv(u[6], 1, GL_FALSE, gSteam.mat);
                glUniform1i(u[7], G.srgb ? 1 : 0);
                glBindTexture(GL_TEXTURE_EXTERNAL_OES, G.steamTex);
            }
        }
        if (p) glBindTexture(GL_TEXTURE_2D, G.panels[l.own - 1].tex);
        glUniformMatrix4fv(u[1], 1, GL_FALSE, l.w.m);
        glUniform4f(u[2], l.x0, l.x1, l.y0, l.y1);
        glUniform4fv(u[3], 1, l.s);
        glUniform2f(u[4], l.R, l.pitch);
        glUniform4f(u[5], l.tint[0], l.tint[1], l.tint[2], a);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, (STEAM_SEG + 1) * 2);
    }
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, 0);
    glUseProgram(progPanel);
    glBindVertexArray(quadVao);
}

/** Once per frame, before the eyes are drawn: takes the newest film picture. */
static void tickGpuLayer() {
    tickSteam();
    gLayer.kind = 0;
    if (!G.mGpuLayer || !G.gpuLayerArr || !G.gpuLayerTex) return;
    glActiveTexture(GL_TEXTURE0);
    gLayer.kind = G.env->CallIntMethod(G.activity, G.mGpuLayer, (jint) G.gpuLayerTex, (jboolean) G.srgb, G.gpuLayerArr);
    if (G.env->ExceptionCheck()) { jniCheck(); gLayer.kind = 0; return; }
    if (gLayer.kind != 0) G.env->GetFloatArrayRegion(G.gpuLayerArr, 0, 32, gLayer.f);
}

/** The film on its panel: same place, same curve, same fade as the panel itself. */
static void drawGpuLayer(const M4 &vp, const M4 &model, float fw, float fh, float alpha, bool curved) {
    const float *f = gLayer.f;
    const bool sheet = gLayer.kind == 2;
    const GLuint pr = progLayer[sheet ? 1 : 0];
    glUseProgram(pr);
    auto u = [&](const char *n) { return glGetUniformLocation(pr, n); };
    glUniformMatrix4fv(u("uVP"), 1, GL_FALSE, vp.m);
    glUniformMatrix4fv(u("uModel"), 1, GL_FALSE, model.m);
    glUniform2f(u("uUV"), fw, fh);
    glUniform1i(u("uTex"), 0);
    if (!sheet) glUniformMatrix4fv(u("uTexMat"), 1, GL_FALSE, f);
    glUniform4f(u("uRect"), f[17], f[18], f[19], f[20]);
    if (sheet) glUniform4f(u("uCell"), f[24], f[25], f[26], f[27]); else glUniform4f(u("uCell"), 0.f, 0.f, 1.f, 1.f);
    glUniform2f(u("uPx"), f[28], f[29]);
    glUniform1f(u("uRadius"), f[22]);
    glUniform1f(u("uAlpha"), f[21] * alpha);
    glUniform1i(u("uLinearize"), (!sheet && G.srgb) ? 1 : 0);
    glBindTexture(sheet ? GL_TEXTURE_2D : GL_TEXTURE_EXTERNAL_OES, sheet ? (GLuint) lroundf(f[23]) : G.gpuLayerTex);
    glBindVertexArray(curved ? curvedVao : quadVao);
    glDrawArrays(GL_TRIANGLES, 0, curved ? CURV_SEG * 6 : 6);
    if (!sheet) glBindTexture(GL_TEXTURE_EXTERNAL_OES, 0);
    glUseProgram(progPanel);
}

static void drawPanels(const M4 &vp, V3 eyePos) {
    int order[NP] = {0, 1, 2, 3, 4, 5, 6, 7};
    float dist[NP];
    for (int i = 0; i < NP; i++) dist[i] = len(sub(G.panels[i].pos, eyePos));
    std::sort(order, order + NP, [&](int a, int b) { return dist[a] > dist[b]; });
    glUseProgram(progPanel);
    glUniformMatrix4fv(uPanVP, 1, GL_FALSE, vp.m);
    glUniform1i(uPanTex, 0);
    glActiveTexture(GL_TEXTURE0);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glBindVertexArray(quadVao);
    if (gSteam.n) drawSteam(vp);
    for (int k = 0; k < NP; k++) {
        Panel &p = G.panels[order[k]];
        if (p.alpha <= 0.003f || steamHides(order[k])) continue;
        bool window = order[k] == P_MAIN || order[k] == P_LEFT || order[k] == P_RIGHT;
        bool dockP  = order[k] == P_DOCK;
        bool keyP   = order[k] == P_KEY;
        bool toastP = order[k] == P_TOAST || order[k] == P_CALL;
        float inv = 1.f - p.alpha;
        float inv2 = inv * inv;
        float e = 1.f - inv2 * inv;        // cubic ease-out (VrShell OCUI curve)
        float eWin = 1.f - inv2 * inv2;    // crisp quartic ease-out for windows & keyboard
        bool v57Anim = isV57Ui() || isV50Ui();
        bool r2Anim  = isRift2Ui();
        bool stAnim  = isSteamUi();
        bool h1Anim  = isHome1Ui();
        // Exact SteamVR 2.x (--loading-fade-time 0.3s crisp depth glide) / Oculus 1.43 (Module 2926 horizontal toast expand) / Home 1.0 / Quest v57 spring settle
        float springW = v57Anim ? (0.015f * sinf(e * 3.14159265f) * e) : 0.f;
        float springD = v57Anim ? (0.010f * sinf(e * 3.14159265f) * e) : 0.f;
        float s = window ? (v57Anim ? (0.89f + 0.11f * e + springW) : (r2Anim || stAnim) ? (0.94f + 0.06f * e) : (0.92f + 0.08f * eWin))
                : keyP   ? (v57Anim ? (0.91f + 0.09f * e + springD) : (0.93f + 0.07f * eWin))
                : dockP  ? ((r2Anim || stAnim) ? (0.93f + 0.07f * e) : v57Anim ? (0.91f + 0.09f * e + springD) : (0.94f + 0.06f * e))
                : toastP ? (r2Anim ? 1.0f : h1Anim ? (0.90f + 0.10f * e) : (0.94f + 0.06f * e))
                : 0.95f + 0.05f * e;
        V3 pos = window ? add(p.pos, qrot(p.rot, v3(0, (v57Anim ? -0.048f : stAnim ? -0.024f : r2Anim ? -0.030f : -0.14f) * (1.f - e) * p.scale, (v57Anim ? -0.052f : stAnim ? -0.09f : r2Anim ? -0.18f : -0.065f) * (1.f - e) * p.scale)))
               : keyP   ? add(p.pos, qrot(p.rot, v3(0, -0.050f * (1.f - eWin) * p.scale, -0.042f * (1.f - eWin) * p.scale)))
               : dockP  ? add(p.pos, qrot(p.rot, v3(0, (r2Anim ? -0.085f : stAnim ? -0.042f : -0.032f) * (1.f - e) * p.scale, (r2Anim ? -0.14f : stAnim ? -0.065f : v57Anim ? -0.028f : -0.020f) * (1.f - e) * p.scale)))
               : toastP ? add(p.pos, qrot(p.rot, v3(0, (r2Anim || h1Anim) ? 0.f : (stAnim ? -0.034f : -0.025f) * (1.f - e) * p.scale, stAnim ? -0.022f * (1.f - e) * p.scale : 0.f)))
               : p.pos;
        float fw = p.uw > 0 ? p.uw / p.wpx : 1.f, fh = p.uh > 0 ? p.uh / p.hpx : 1.f;
        float halfW = p.wm * fw * s * p.scale * 0.5f, halfH = p.hm * fh * s * p.scale * 0.5f;
        // Real Quest head-proximity feedback (disabled on SteamVR 2.0 so curved Steam panels never wash white!)
        float prox = 1.f;
        float proxWhite = 0.f;
        if (order[k] != P_BOOT && !stAnim) {
            V3 le = qrot(qconj(p.rot), sub(eyePos, pos));
            float cx = std::max(-halfW, std::min(halfW, le.x));
            float cy = std::max(-halfH, std::min(halfH, le.y));
            float dx = le.x - cx, dy = le.y - cy, dz = le.z;
            float dClose = sqrtf(dx * dx + dy * dy + dz * dz);
            bool nearDt = (isV57Ui() && G.shell[S_FULLVIEW] <= 0.5f) || r2Anim;
            float tP = nearDt ? std::max(0.f, std::min(1.f, (dClose - 0.06f) / 0.14f))
                              : std::max(0.f, std::min(1.f, (dClose - 0.14f) / 0.28f));
            float easeP = tP * tP * (3.f - 2.f * tP);
            float nearAmt = 1.f - easeP;
            prox = 1.f - 0.48f * nearAmt;      // fades out only a bit (stays >= 52% visible)
            proxWhite = 0.62f * nearAmt;       // softly washes white as you lean in too close
        }
        float outAlpha = ((window || keyP) ? eWin : (dockP || toastP) ? e : p.alpha) * prox;
        if (outAlpha <= 0.003f) continue;
        bool useCurve = (order[k] == P_MAIN && G.shell[S_FAR] > .5f) || (window && (G.shell[S_FULLVIEW] > 0.5f || isV1Ui() || isV17Ui() || isHome1Ui() || isSteamUi()))
                        || (order[k] == P_MAIN && isRift2Ui())
                        || (dockP && (isV1Ui() || isV17Ui() || isSteamUi()));
        // Official Oculus Rift Core 2.0: render P_DOCK EXCLUSIVELY on the real 3D firmware meshes (vrBelt_dash_model, strip, infoPanel, flyoutPanel) — ZERO flat quad!
        if (r2Anim && dockP) {
            if (!gRiftMeshesTried) loadRift2Meshes();
            if (gRiftMeshesOk) {
                drawRift2Dock3D(vp, eyePos, pos, p.rot, s * p.scale, outAlpha, p.tex);
                glUseProgram(progPanel);
                glUniformMatrix4fv(uPanVP, 1, GL_FALSE, vp.m);
                glUniform1i(uPanTex, 0);
                glActiveTexture(GL_TEXTURE0);
                glEnable(GL_BLEND);
                glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
                continue;
            }
        }
        if (r2Anim && keyP) {
            drawRift2Key3D(vp, eyePos, pos, p.rot, s * p.scale, outAlpha);
            glUseProgram(progPanel);
            glUniformMatrix4fv(uPanVP, 1, GL_FALSE, vp.m);
            glUniform1i(uPanTex, 0);
            glActiveTexture(GL_TEXTURE0);
            glEnable(GL_BLEND);
            glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        }
        // 3D Store Game Detail Hero Backdrop: renders OUTSIDE and BEHIND the full-size Store window!
        if (order[k] == P_MAIN && gStoreHeroTex != 0 && gStoreHeroAlpha > 0.005f) {
            float heroW = p.wm * fw * s * p.scale * 1.48f;
            float heroH = p.hm * fh * s * p.scale * 1.38f;
            V3 heroPos = add(pos, qrot(p.rot, v3(0.f, 0.075f * s * p.scale, -0.145f * p.scale)));
            M4 hm = trs(heroPos, p.rot, v3(heroW, heroH, useCurve ? heroW : 1.f));
            glUniformMatrix4fv(uPanModel, 1, GL_FALSE, hm.m);
            glUniform2f(uPanUV, 1.f, 1.f);
            glUniform1f(uPanAlpha, outAlpha * gStoreHeroAlpha);
            glUniform1f(uPanProxWhite, proxWhite * 0.5f);
            glBindTexture(GL_TEXTURE_2D, gStoreHeroTex);
            glBindVertexArray(useCurve ? curvedVao : quadVao);
            glDrawArrays(GL_TRIANGLES, 0, useCurve ? CURV_SEG * 6 : 6);
        }
        float drawW = p.wm * fw * s * p.scale, drawH = p.hm * fh * s * p.scale;
        M4 m = trs(pos, p.rot, v3(drawW, drawH, useCurve ? drawW : 1.f));
        glUniformMatrix4fv(uPanModel, 1, GL_FALSE, m.m);
        glUniform2f(uPanUV, fw, fh);
        glUniform1f(uPanAlpha, outAlpha);
        glUniform1f(uPanProxWhite, proxWhite);
        const bool layerHere = gLayer.kind != 0 && (int) lroundf(gLayer.f[16]) == order[k], layerUnder = layerHere && gLayer.f[30] > .5f;
        if (layerUnder) drawGpuLayer(vp, m, fw, fh, outAlpha, useCurve);     // a film with a small window in front of it
        glBindTexture(GL_TEXTURE_2D, p.tex);
        {
            int vf = (int) lroundf(G.shell[S_VIDEO_FLAGS]);
            bool advSs = (vf == 0) || ((vf & 1) != 0);
            int oq = (vf >> 1) & 3; // 0=AUTO(HIGH), 1=HIGH, 2=MEDIUM, 3=LOW
            GLenum minF = (oq == 3) ? GL_NEAREST_MIPMAP_NEAREST : (oq == 2 || !advSs) ? GL_LINEAR : GL_LINEAR_MIPMAP_LINEAR;
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, p.linearOnly ? GL_LINEAR : minF);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, (!p.linearOnly && oq == 3) ? 1 : 0);
            static float maxAniso = -1.f;
            if (maxAniso < 0.f) {
                const char *exts = (const char *) glGetString(GL_EXTENSIONS);
                if (exts && strstr(exts, "GL_EXT_texture_filter_anisotropic")) {
                    glGetFloatv(0x84FF /* GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT */, &maxAniso);
                } else maxAniso = 0.f;
            }
            if (maxAniso >= 2.f) {
                float an = (advSs && oq <= 1) ? std::min(8.f, maxAniso) : 1.f;
                glTexParameterf(GL_TEXTURE_2D, 0x84FE /* GL_TEXTURE_MAX_ANISOTROPY_EXT */, an);
            }
        }
        glBindVertexArray(useCurve ? curvedVao : quadVao);
        glDrawArrays(GL_TRIANGLES, 0, useCurve ? CURV_SEG * 6 : 6);
        if (layerHere && !layerUnder) drawGpuLayer(vp, m, fw, fh, outAlpha, useCurve);
    }
    glBindVertexArray(0);
}

static void drawSwapPreview(const M4 &vp, int q, const Home &h) {
    const Panel &p = G.panels[q];
    glUseProgram(progShape);
    glUniformMatrix4fv(uShVP, 1, GL_FALSE, vp.m);
    M4 m = trs(add(h.pos, qrot(h.rot, v3(0, 0, 0.01f))), h.rot, v3(p.wm * h.scale, p.hm * h.scale, 1));
    glUniformMatrix4fv(uShModel, 1, GL_FALSE, m.m);
    glUniform1i(uShMode, 0);
    glUniform1f(uShAlpha, 1);
    SV c[6] = {{-.5f, -.5f, 0, 0, 0, .01f, .01f, .015f, .52f}, {.5f, -.5f, 0, 0, 0, .01f, .01f, .015f, .52f}, {.5f, .5f, 0, 0, 0, .01f, .01f, .015f, .52f},
               {-.5f, -.5f, 0, 0, 0, .01f, .01f, .015f, .52f}, {.5f, .5f, 0, 0, 0, .01f, .01f, .015f, .52f}, {-.5f, .5f, 0, 0, 0, .01f, .01f, .015f, .52f}};
    glBindVertexArray(dynVao);
    glBindBuffer(GL_ARRAY_BUFFER, dynVbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof c, c);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDepthMask(GL_TRUE);
    glBindVertexArray(0);
}

// corner resize state (see the drag code): the window grows / shrinks from this fixed top corner
// after a window was moved into an empty slot: until the shell reports the new slot open, keep that window shown
// and the emptied one hidden (the textures are swapped immediately, the shell's open flags a few frames later)
static int gHoldShow = -1, gHoldHide = -1;
static float gHoldAlpha = 1;
static double gHoldUntil = 0;
static int slotStateOf(int p) { return p == P_MAIN ? S_MAIN : p == P_LEFT ? S_LEFT : S_RIGHT; }

static int gResizePanel = -1, gResizeSide = 1;
static V3 gResizeAnchor{};
static double gResizeSettle = 0;   // keep anchoring the last resized window until its final size has arrived

static void placeFromAnchor(Panel &P) {
    float k = P.wm / P.wpx * P.scale;
    P.pos = P.tpos = add(gResizeAnchor, qrot(P.rot, v3(gResizeSide * P.uw * k * 0.5f, -P.uh * k * 0.5f, 0)));
}

static void applyUsed(int p, float w, float h) {
    Panel &P = G.panels[p];
    if (w <= 0 || h <= 0) return;
    if (p == gResizePanel && G.envTime < gResizeSettle) {
        if (fabsf(w - P.uw) >= 0.5f || fabsf(h - P.uh) >= 0.5f) { P.uw = w; P.uh = h; placeFromAnchor(P); }
        return;
    }
    if (P.uw <= 0) { P.uw = w; P.uh = h; if (p == P_MAIN || p == P_LEFT || p == P_RIGHT) updateWindowHomes(true); return; }
    if (fabsf(w - P.uw) < 0.5f && fabsf(h - P.uh) < 0.5f) return;
    P.uw = w;
    P.uh = h;
    if (p == P_MAIN || p == P_LEFT || p == P_RIGHT) updateWindowHomes(false);
}

// A soft, blurred card where a dragged window will land (a free slot, the slot it swaps into, or back home).
static void drawPlaceholder(const M4 &vp, const Home &h, float wM, float hM) {
    float qw = wM + 0.16f, qh = hM + 0.16f;
    glUseProgram(progShape);
    glUniformMatrix4fv(uShVP, 1, GL_FALSE, vp.m);
    V3 back = qrot(h.rot, v3(0, 0, -0.03f));
    M4 m = trs(add(h.pos, back), h.rot, v3(qw, qh, 1));
    glUniformMatrix4fv(uShModel, 1, GL_FALSE, m.m);
    glUniform1i(uShMode, 4);
    glUniform1f(uShAlpha, 1);
    glUniform4f(uShRect, qw, qh, wM * 0.5f, hM * 0.5f);
    SV c[6] = {{-.5f, -.5f, 0, 0, 0, .01f, .01f, .015f, .56f}, {.5f, -.5f, 0, 1, 0, .01f, .01f, .015f, .56f}, {.5f, .5f, 0, 1, 1, .01f, .01f, .015f, .56f},
               {-.5f, -.5f, 0, 0, 0, .01f, .01f, .015f, .56f}, {.5f, .5f, 0, 1, 1, .01f, .01f, .015f, .56f}, {-.5f, .5f, 0, 0, 1, .01f, .01f, .015f, .56f}};
    glBindVertexArray(dynVao);
    glBindBuffer(GL_ARRAY_BUFFER, dynVbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof c, c);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDepthMask(GL_TRUE);
    glBindVertexArray(0);
}

// ---------------------------------------------------------------- capture (Share: photo / video of the shell's view)
static void capturePhoto(int w, int h) {
    std::vector<uint8_t> px((size_t) w * h * 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    jbyteArray arr = G.env->NewByteArray((jsize) px.size());
    G.env->SetByteArrayRegion(arr, 0, (jsize) px.size(), (const jbyte *) px.data());
    G.env->CallVoidMethod(G.activity, G.mOnPhoto, arr, w, h);
    jniCheck();
    G.env->DeleteLocalRef(arr);
}

// 640x360 16:9 GL screen-share capture for Party calls (up to ~40 fps, async PBO readback so the eye render never stalls)
static GLuint gShareFbo = 0, gShareTex = 0, gSharePbo[2] = {0, 0};
static int gSharePboIdx = 0;
static bool gSharePrimed = false;
static jbyteArray gShareArr = nullptr;
static void releaseShareGl() {
    if (gShareFbo) { glDeleteFramebuffers(1, &gShareFbo); gShareFbo = 0; }
    if (gShareTex) { glDeleteTextures(1, &gShareTex); gShareTex = 0; }
    if (gSharePbo[0] || gSharePbo[1]) { glDeleteBuffers(2, gSharePbo); gSharePbo[0] = gSharePbo[1] = 0; }
    gSharePrimed = false;
}
static void captureShareFrame(GLuint eyeTex, int ew, int eh) {
    static double lastShareMs = 0;
    double now = upMs();
    if (now - lastShareMs < 23.0 || !G.mOnShareFrame || !eyeTex || ew <= 0 || eh <= 0) return;
    lastShareMs = now;
    const int sw = 640, sh = 360;
    const GLsizeiptr bytes = (GLsizeiptr) sw * sh * 4;
    if (!gShareFbo) {
        glGenTextures(1, &gShareTex);
        glBindTexture(GL_TEXTURE_2D, gShareTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, sw, sh, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glGenFramebuffers(1, &gShareFbo);
        glBindFramebuffer(GL_FRAMEBUFFER, gShareFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gShareTex, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glDeleteFramebuffers(1, &gShareFbo); gShareFbo = 0;
            glDeleteTextures(1, &gShareTex); gShareTex = 0;
            return;
        }
        glGenBuffers(2, gSharePbo);
        for (int i = 0; i < 2; i++) {
            glBindBuffer(GL_PIXEL_PACK_BUFFER, gSharePbo[i]);
            glBufferData(GL_PIXEL_PACK_BUFFER, bytes, nullptr, GL_STREAM_READ);
        }
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        gSharePrimed = false;
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, gShareFbo);
    glViewport(0, 0, sw, sh);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glUseProgram(progBlit);
    float oa = (float) sw / (float) sh, ea = (float) ew / std::max(1, eh), su = 1.f, sv = 1.f;
    if (oa >= ea) sv = ea / oa; else su = oa / ea;
    glUniform2f(uBlScale, su, sv);
    glUniform1i(uBlTex, 0);
    glUniform1i(uBlSrgb, G.srgb ? 1 : 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, eyeTex);
    glBindVertexArray(quadVao);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_2D, 0);
    // start the async readback of this frame into one PBO, then pick up the previous frame from the other one
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    int cur = gSharePboIdx, prev = cur ^ 1;
    glBindBuffer(GL_PIXEL_PACK_BUFFER, gSharePbo[cur]);
    glReadPixels(0, 0, sw, sh, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    if (gSharePrimed) {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, gSharePbo[prev]);
        void *src = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, bytes, GL_MAP_READ_BIT);
        if (src) {
            if (!gShareArr) {
                jbyteArray a = G.env->NewByteArray((jsize) bytes);
                if (a) { gShareArr = (jbyteArray) G.env->NewGlobalRef(a); G.env->DeleteLocalRef(a); }
            }
            if (gShareArr) {
                G.env->SetByteArrayRegion(gShareArr, 0, (jsize) bytes, (const jbyte *) src);
                glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
                G.env->CallVoidMethod(G.activity, G.mOnShareFrame, gShareArr, sw, sh);
                jniCheck();
            } else glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
        }
    }
    gSharePrimed = true;
    gSharePboIdx = prev;
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glEnable(GL_DEPTH_TEST);
}
static void updateRecording(bool want) {
    if (want && G.recSurface == EGL_NO_SURFACE && G.recordable) {
        jobject surf = G.env->CallObjectMethod(G.activity, G.mRecSurface);
        jniCheck();
        if (!surf) return;
        G.recWindow = ANativeWindow_fromSurface(G.env, surf);
        G.env->DeleteLocalRef(surf);
        G.recSurface = eglCreateWindowSurface(G.display, G.config, G.recWindow, nullptr);
        if (G.recSurface == EGL_NO_SURFACE) {
            LOGE("encoder surface failed 0x%x", eglGetError());
            ANativeWindow_release(G.recWindow);
            G.recWindow = nullptr;
            G.env->CallVoidMethod(G.activity, G.mRecReleased);
            jniCheck();
            return;
        }
        eglQuerySurface(G.display, G.recSurface, EGL_WIDTH, &G.recW);
        eglQuerySurface(G.display, G.recSurface, EGL_HEIGHT, &G.recH);
        G.recFrame = 0;
        LOGI("recording %dx%d", G.recW, G.recH);
    } else if (!want && G.recSurface != EGL_NO_SURFACE) {
        eglDestroySurface(G.display, G.recSurface);
        G.recSurface = EGL_NO_SURFACE;
        ANativeWindow_release(G.recWindow);
        G.recWindow = nullptr;
        G.env->CallVoidMethod(G.activity, G.mRecReleased);
        jniCheck();
    }
}

static void recordFrame(GLuint eyeTex, int ew, int eh, XrTime t) {
    static XrTime lastRec = 0;
    if (G.recSurface == EGL_NO_SURFACE) return;
    float fps = G.shell[S_RECFPS] > 1 ? G.shell[S_RECFPS] : 36.f;   // Settings â€º Camera â€º Frame Rate
    if (lastRec && t - lastRec < (XrTime) (1e9 / fps) - 3000000) return;
    lastRec = t;
    G.recFrame++;
    eglMakeCurrent(G.display, G.recSurface, G.recSurface, G.context);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, G.recW, G.recH);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glUseProgram(progBlit);
    {   // crop the eye image to the video's aspect ratio (Settings â€º Camera â€º Aspect Ratio)
        float oa = (float) G.recW / std::max(1, G.recH), ea = (float) ew / std::max(1, eh), su = 1, sv = 1;
        if (oa >= ea) sv = ea / oa; else su = oa / ea;
        glUniform2f(uBlScale, su, sv);
    }
    glUniform1i(uBlTex, 0);
    glUniform1i(uBlSrgb, G.srgb ? 1 : 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, eyeTex);
    glBindVertexArray(quadVao);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindVertexArray(0);
    if (G.presentationTime) G.presentationTime(G.display, G.recSurface, (EGLnsecsANDROID) t);
    eglSwapBuffers(G.display, G.recSurface);
    eglMakeCurrent(G.display, G.surface, G.surface, G.context);
    glEnable(GL_DEPTH_TEST);
}

// ---------------------------------------------------------------- frame
#include "guard.h"
#include "still.h"

static void renderFrame() {
    // Re-ensure EGL context is current before GL calls (critical after VR headset sleep/wake!)
    if (G.display != EGL_NO_DISPLAY && G.context != EGL_NO_CONTEXT && G.surface != EGL_NO_SURFACE
            && eglGetCurrentContext() != G.context) {
        eglMakeCurrent(G.display, G.surface, G.surface, G.context);
    }
    if (G.needSwapchainRebuild && G.session != XR_NULL_HANDLE) {
        G.needSwapchainRebuild = false;
        gHomeFov.w[0] = gHomeFov.w[1] = 0;
        recreateEyeSwapchains();
    }
    XrFrameWaitInfo wi{XR_TYPE_FRAME_WAIT_INFO};
    XrFrameState fs{XR_TYPE_FRAME_STATE};
    XrResult rWait = xrWaitFrame(G.session, &wi, &fs);
    if (rWait == XR_ERROR_SESSION_LOST || rWait == XR_ERROR_INSTANCE_LOST) {
        G.running = false;
        ANativeActivity_finish(G.app->activity);
        return;
    }
    if (rWait == XR_ERROR_SESSION_NOT_RUNNING) {
        G.running = false;
        return;
    }
    if (XR_FAILED(rWait)) return;
    XrFrameBeginInfo bi{XR_TYPE_FRAME_BEGIN_INFO};
    XrResult rBeg = xrBeginFrame(G.session, &bi);
    if (rBeg == XR_ERROR_SESSION_LOST || rBeg == XR_ERROR_INSTANCE_LOST) {
        G.running = false;
        ANativeActivity_finish(G.app->activity);
        return;
    }
    if (XR_FAILED(rBeg)) return;
    XrTime t = fs.predictedDisplayTime;
    float dt = G.lastTime ? (float) ((t - G.lastTime) * 1e-9) : 0.011f;
    if (dt < 0 || dt > 0.1f) dt = 0.011f;
    G.lastTime = t;
    G.envTime += dt;

    static int calibTick = 0;
    if (calibTick++ % 36 == 0) {
        char v[PROP_VALUE_MAX] = {0};
        float rx, ry, rz, ox, oy, oz;
        // `adb shell setprop debug.metulas.open "browser|settings:0:4|keyboard|guardian|video|quick"` opens a page
        static std::string lastOpen;
        char ov[PROP_VALUE_MAX] = {0};
        if (__system_property_get("debug.metulas.open", ov) > 0 && lastOpen != ov) {
            bool first = lastOpen.empty() && calibTick == 1;
            lastOpen = ov;
            if (!first) {
                jstring js = G.env->NewStringUTF(ov);
                G.env->CallVoidMethod(G.activity, G.mDebugOpen, js);
                jniCheck();
                G.env->DeleteLocalRef(js);
            }
        }
        if (__system_property_get("debug.v40.ctrl", v) > 0 && sscanf(v, "%f %f %f %f %f %f", &rx, &ry, &rz, &ox, &oy, &oz) == 6) {
            const float d = 3.14159265f / 180;
            gCtrlRot = qmul(qmul(qaxis(v3(0, 1, 0), ry * d), qaxis(v3(1, 0, 0), rx * d)), qaxis(v3(0, 0, 1), rz * d));
            gCtrlOff = v3(ox, oy, oz);
        }
    }

    // ---- input: controllers, then tracked hands take over (like the real OS)
    bool focused = G.state == XR_SESSION_STATE_FOCUSED;
    bool menuPressed = false, backPressed = false;
    if (focused) {
        XrActiveActionSet aas{G.actionSet, XR_NULL_PATH};
        XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
        sync.countActiveActionSets = 1;
        sync.activeActionSets = &aas;
        xrSyncActions(G.session, &sync);
        for (int i = 0; i < 2; i++) {
            Hand &h = G.hands[i];
            h.aimValid = locate(h.aimSpace, t, h.aimPos, h.aimRot);
            h.gripValid = locate(h.gripSpace, t, h.gripPos, h.gripRot);
            h.ctrlAimValid = h.aimValid;
            h.ctrlAimPos = h.aimPos;
            h.ctrlAimRot = h.aimRot;
            XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
            gi.subactionPath = h.path;
            auto f = [&](XrAction a) {
                XrActionStateFloat st{XR_TYPE_ACTION_STATE_FLOAT};
                gi.action = a;
                xrGetActionStateFloat(G.session, &gi, &st);
                return st.isActive ? st.currentState : 0.f;
            };
            float prev = h.trigger;
            h.trigger = f(G.aTrigger);
            h.squeeze = f(G.aSqueeze);
            h.thumbY = f(G.aThumbY);
            h.thumbX = f(G.aThumbX);
            auto bl = [&](XrAction a) {
                XrActionStateBoolean st{XR_TYPE_ACTION_STATE_BOOLEAN};
                gi.action = a;
                xrGetActionStateBoolean(G.session, &gi, &st);
                return st.isActive && st.currentState ? 1.f : 0.f;
            };
            h.press[1] = bl(G.aBtn1);
            h.press[2] = bl(G.aBtn2);
            h.press[4] = bl(G.aStick);
            for (int k = 0; k < 5; k++) h.touch[k] = bl(G.aTouch[k]);
            h.press[5] = h.trigger;
            h.press[6] = h.squeeze;
            if (h.trigger > 0.6f && prev <= 0.6f && h.aimValid) G.activeHand = i;
        }
        auto pressed = [&](XrAction a) {
            XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
            XrActionStateBoolean b{XR_TYPE_ACTION_STATE_BOOLEAN};
            gi.action = a;
            xrGetActionStateBoolean(G.session, &gi, &b);
            return b.isActive && b.changedSinceLastSync && b.currentState;
        };
        {
            XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
            XrActionStateBoolean b{XR_TYPE_ACTION_STATE_BOOLEAN};
            gi.action = G.aMenu;
            xrGetActionStateBoolean(G.session, &gi, &b);
            G.hands[0].press[3] = b.isActive && b.currentState ? 1.f : 0.f;
        }
        if (G.extBatteryDisplay && G.envTime >= G.nextBatPoll && G.mCtrlBat) {
            G.nextBatPoll = G.envTime + 2.0;
            struct XrBatteryStateDisplayEXTCompat {
                XrStructureType type;
                void *next;
                uint64_t stateFlags;
                float batteryLevel;
            };
            int curBat[2] = {-1, -1};
            for (int i = 0; i < 2; i++) {
                XrBatteryStateDisplayEXTCompat bsd{};
                bsd.type = (XrStructureType) 1000836000; // XR_TYPE_BATTERY_STATE_DISPLAY_EXT
                XrInteractionProfileState ips{XR_TYPE_INTERACTION_PROFILE_STATE};
                ips.next = &bsd;
                const bool known = XR_SUCCEEDED(xrGetCurrentInteractionProfile(G.session, G.hands[i].path, &ips));
                if (known && ips.interactionProfile != XR_NULL_PATH) {
                    char prof[XR_MAX_PATH_LENGTH] = ""; uint32_t n = 0;
                    if (XR_SUCCEEDED(xrPathToString(G.instance, ips.interactionProfile, sizeof(prof), &n, prof)) && strstr(prof, "/touch_")) gCtrlOther = strstr(prof, "_pro") != nullptr;
                }
                if (known && (bsd.stateFlags & 1ULL) && bsd.batteryLevel >= 0.f && bsd.batteryLevel <= 1.f) {
                    curBat[i] = std::max(0, std::min(100, (int) lroundf(bsd.batteryLevel * 100.f)));
                }
            }
            if (curBat[0] != G.openXrBat[0] || curBat[1] != G.openXrBat[1]) {
                G.openXrBat[0] = curBat[0];
                G.openXrBat[1] = curBat[1];
                G.env->CallVoidMethod(G.activity, G.mCtrlBat, curBat[0], curBat[1]);
                jniCheck();
            }
        }
        int mobFlags = (int) lroundf(G.shell[S_MOBILITY]);
        bool swapSticks = (mobFlags & 1) != 0;
        bool swapMenuBtn = (mobFlags & 2) != 0;
        int domHand = (mobFlags >> 2) & 3; // 0=Auto, 1=Right, 2=Left
        if (swapSticks) {
            std::swap(G.hands[0].thumbX, G.hands[1].thumbX);
            std::swap(G.hands[0].thumbY, G.hands[1].thumbY);
        }
        menuPressed = pressed(G.aMenu);
        backPressed = pressed(G.aBack);
        // X and Y of the left controller have their own meaning in Steam's windows; everywhere else Y goes back as before
        static bool xWas = false, yWas = false;
        const bool xNow = G.hands[0].press[1] > .5f, yNow = G.hands[0].press[2] > .5f;
        if (G.shell[S_WEBXR] < .5f) {
            if (xNow && !xWas) { G.env->CallVoidMethod(G.activity, G.mPad, 3); jniCheck(); }
            if (yNow && !yWas && backPressed) { backPressed = false; G.env->CallVoidMethod(G.activity, G.mPad, 4); jniCheck(); }
        }
        xWas = xNow; yWas = yNow;
        {   // the sticks and A walk through an open menu (StickNav)
            static bool said = false;
            const Hand &l = G.hands[0], &r = G.hands[1];
            const int b = (r.press[1] > .5f ? 1 : 0) | (xNow ? 2 : 0);
            const bool some = (mobFlags & 524288) && G.shell[S_WEBXR] < .5f && (b || fabsf(l.thumbX) > .1f || fabsf(l.thumbY) > .1f || fabsf(r.thumbX) > .1f || fabsf(r.thumbY) > .1f);
            if (some) G.env->CallVoidMethod(G.activity, G.mSticks, l.thumbX, l.thumbY, r.thumbX, r.thumbY, b, G.activeHand);
            else if (said) G.env->CallVoidMethod(G.activity, G.mSticks, 0.f, 0.f, 0.f, 0.f, 0, G.activeHand);
            jniCheck();
            said = some;
        }
        if (swapMenuBtn) std::swap(menuPressed, backPressed);
        static bool handMenuWas = false;
        bool handMenu = false;
        if (G.shell[S_WEBXR] < 0.5f) {
            updateHands(t, G.extHandAim);
            tickHandTeardrops(dt);
            for (int i = 0; i < 2; i++) {
                TrackedHand &th = HT[i];
                if (!th.active || th.fromController || G.shell[S_HANDS] < 0.5f) continue;
                Hand &h = G.hands[i];
                h.gripValid = false;
                h.aimValid = th.aimValid;
                h.aimPos = th.aimPos;
                h.aimRot = th.aimRot;
                float prev = h.trigger;
                h.trigger = th.pinching ? 1.f : 0.f;
                h.thumbY = 0;
                if (h.trigger > 0.6f && prev <= 0.6f && h.aimValid) G.activeHand = i;
                if (th.menuPressed) handMenu = true;
            }
            if (handMenu && !handMenuWas) {
                if (swapMenuBtn) backPressed = true; else menuPressed = true;
            }
            handMenuWas = handMenu;
        }
        if (domHand == 1 && G.hands[1].aimValid) G.activeHand = 1;
        else if (domHand == 2 && G.hands[0].aimValid) G.activeHand = 0;
        if (!G.hands[G.activeHand].aimValid && G.hands[1 - G.activeHand].aimValid) G.activeHand = 1 - G.activeHand;
    } else {
        for (auto &h: G.hands) { h.aimValid = h.gripValid = false; h.trigger = h.squeeze = 0; }
        for (auto &th: HT) th.active = false;
    }
    if (menuPressed) { G.env->CallVoidMethod(G.activity, G.mMenu); jniCheck(); }
    if (backPressed) { G.env->CallVoidMethod(G.activity, G.mBack); jniCheck(); }

    updateControllerHands(dt);

    // ---- shell state from Java
    float headYaw = 0;
    {
        V3 hp; Q4 hq;
        static int spTick = 0;
        if (locate(G.viewSpace, t, hp, hq)) {
            V3 f = qrot(hq, v3(0, 0, -1));
            headYaw = atan2f(-f.x, -f.z);
            if (++spTick >= 3 && G.mSpatial) {
                spTick = 0;
                Q4 invH = qconj(hq);
                V3 rm = qrot(invH, sub(G.panels[P_MAIN].pos, hp));
                V3 rl = qrot(invH, sub(G.panels[P_LEFT].pos, hp));
                V3 rr = qrot(invH, sub(G.panels[P_RIGHT].pos, hp));
                G.env->CallVoidMethod(G.activity, G.mSpatial, rm.x, rm.y, rm.z, rl.x, rl.y, rl.z, rr.x, rr.y, rr.z);
                jniCheck();
            }
        }
    }
    jfloatArray st = (jfloatArray) G.env->CallObjectMethod(G.activity, G.mFrame, dt, headYaw);
    jniCheck();
    if (st) {
        jsize nCopy = std::min<jsize>(S_COUNT, G.env->GetArrayLength(st));
        if (nCopy > 0) G.env->GetFloatArrayRegion(st, 0, nCopy, G.shell);
        for (int i = nCopy; i < S_COUNT; i++) G.shell[i] = 0.f;
        G.env->DeleteLocalRef(st);
    }
    jfloatArray so = (jfloatArray) G.env->CallObjectMethod(G.activity, G.mSolid);
    jniCheck();
    if (so) {
        if (G.env->GetArrayLength(so) >= NP * 18) {
            float tmp[NP * 18];
            G.env->GetFloatArrayRegion(so, 0, NP * 18, tmp);
            static float prevExtra[NP] = {-1, -1, -1, -1, -1, -1, -1, -1};
            static bool prevBr[NP] = {};
            bool metaChanged = false;
            memcpy(&G.solid[0][0], tmp, sizeof(float) * NP * 16);
            for (int p = 0; p < NP; p++) {
                applyUsed(p, tmp[NP * 16 + p * 2], tmp[NP * 16 + p * 2 + 1]);
                if (p == P_MAIN || p == P_LEFT || p == P_RIGHT) {
                    float ex = panelExtraBottomPx(p);
                    bool br = panelIsBrowser(p);
                    if (ex != prevExtra[p] || br != prevBr[p]) { prevExtra[p] = ex; prevBr[p] = br; metaChanged = true; }
                }
            }
            if (metaChanged) updateWindowHomes(false);
        }
        G.env->DeleteLocalRef(so);
    }
    float envAlpha = G.shell[S_ENV];
    int envMode = guardOut() ? 2 : (int) G.shell[S_MODE];       // outside the boundary the cameras show the room
    // Smooth panel alpha directly on the native 90/120 Hz OpenXR render thread so opening/closing windows NEVER stutters!
    G.panels[P_BOOT].alpha = G.shell[S_BOOT];
    auto smoothAlpha = [&](int pi, float tgt, float rate) {
        float &a = G.panels[pi].alpha;
        if (fabsf(tgt - a) < 0.003f) a = tgt;
        else a += (tgt - a) * (1.f - expf(-dt * rate));
    };
    smoothAlpha(P_DOCK,  G.shell[S_DOCK],  22.f);
    smoothAlpha(P_MAIN,  G.shell[S_MAIN],  20.f);
    smoothAlpha(P_KEY,   G.shell[S_KEY],   24.f);
    smoothAlpha(P_LEFT,  G.shell[S_LEFT],  20.f);
    smoothAlpha(P_RIGHT, G.shell[S_RIGHT], 20.f);
    smoothAlpha(P_TOAST, G.shell[S_TOAST], 22.f);
    smoothAlpha(P_CALL,  G.shell[S_CALL],  22.f);
    {   // Float OS-authentic notification toast cleanly above active window or dock (centered over curved main screen on SteamVR)
        int anchor = G.panels[P_MAIN].alpha > 0.05f ? P_MAIN
                   : G.panels[P_LEFT].alpha > 0.05f ? P_LEFT
                   : G.panels[P_RIGHT].alpha > 0.05f ? P_RIGHT : P_DOCK;
        const Panel &A = G.panels[anchor];
        float fh = A.uh > 0 ? A.uh / A.hpx : 1.f;
        float xOfs = (isSteamUi() && anchor == P_MAIN) ? 0.114f : 0.f;
        float yUp = anchor == P_DOCK ? 0.17f : (A.hm * fh * 0.5f + (isSteamUi() ? 0.095f : 0.085f));
        Home th = {add(A.pos, qrot(A.rot, v3(xOfs * A.scale, yUp * A.scale, 0.03f))), A.rot, A.scale};
        setPose(G.panels[P_TOAST], th);
        setTarget(G.panels[P_TOAST], th);
    }
    if (gHoldShow >= 0) {
        if (G.shell[slotStateOf(gHoldShow)] > 0.5f * gHoldAlpha || upMs() > gHoldUntil) gHoldShow = gHoldHide = -1;
        else { G.panels[gHoldShow].alpha = gHoldAlpha; G.panels[gHoldHide].alpha = 0; }
    }
    bool laserOn = G.shell[S_LASER] > 0.5f && focused;
    if (G.shell[S_BOOT] > 0.001f || !G.bootPlaced) {   // the boot logo stays centered right in front of your eyes (including height offset)
        V3 hp; Q4 hq;
        if (locate(G.viewSpace, t, hp, hq)) {
            hp.y += G.shell[S_HEIGHT];
            Home h = {add(hp, qrot(hq, v3(0, 0, -2.0f))), hq, 1};
            setPose(G.panels[P_BOOT], h);
            setTarget(G.panels[P_BOOT], h);
            G.bootPlaced = true;
        }
    }
    static float seenRecenter = 0, seenPhoto = 0, seenFull = -1;
    static int seenAvTrip = 0, seenUiMode = -1;
    int curUiMode = (isV57Ui() ? 1 : 0) | (isV17Ui() ? 2 : 0) | (isV1Ui() ? 4 : 0) | (isHome1Ui() ? 8 : 0) | (isRift2Ui() ? 16 : 0) | (isSteamUi() ? 32 : 0);
    if (seenUiMode >= 0 && curUiMode != seenUiMode && gUiValid) layoutUi(gUiHead, gUiRot, gUiSc, false);
    seenUiMode = curUiMode;
    bool fullChanged = seenFull >= 0 && G.shell[S_FULLVIEW] != seenFull;
    if (fullChanged) {
        for (int i = 0; i < NP; i++) gCustom[i].active = false;
        if (gUiValid) layoutUi(gUiHead, gUiRot, gUiSc, false);
    }
    bool recenterReq = G.shell[S_RECENTER] != seenRecenter || (fullChanged && !gUiValid);
    if (recenterReq) {
        // Always face the user's current look direction when re-opening the Metulas menu or recentering!
        for (int i = 0; i < NP; i++) gCustom[i].active = false;
        gHomeWalk = {0, 0, 0};
    }
    bool photo = G.shell[S_PHOTO] != seenPhoto;
    seenFull = G.shell[S_FULLVIEW];
    seenRecenter = G.shell[S_RECENTER];
    seenPhoto = G.shell[S_PHOTO];
    if (recenterReq || G.needRecenter) G.needRecenter = !placeUi(t, false);
    {   // Clear stale custom offsets when a window slot closes/re-opens, and recenter if the user walked/turned far away while all windows were closed!
        static bool prevOpen[3] = {false, false, false};
        const int slotsArr[3] = {P_MAIN, P_LEFT, P_RIGHT};
        bool anyWasOpen = prevOpen[0] || prevOpen[1] || prevOpen[2];
        bool anyNowOpen = (G.shell[S_MAIN] > 0.5f) || (G.shell[S_LEFT] > 0.5f) || (G.shell[S_RIGHT] > 0.5f);
        if (!anyWasOpen && anyNowOpen && gUiValid) {
            V3 curHp; Q4 curHq;
            if (locate(G.viewSpace, t, curHp, curHq)) {
                V3 lookF = qrot(curHq, v3(0, 0, -1));
                V3 uiF = qrot(gUiRot, v3(0, 0, -1));
                float dPos = len(sub(curHp, gUiHead));
                float align = dot(norm(v3(lookF.x, 0, lookF.z)), norm(v3(uiF.x, 0, uiF.z)));
                if (dPos > 0.75f || align < 0.45f) {
                    for (int i = 0; i < NP; i++) gCustom[i].active = false;
                    placeUi(t, false);
                }
            }
        }
        for (int i = 0; i < 3; i++) {
            int sp = slotsArr[i];
            bool nowOpen = G.shell[slotStateOf(sp)] > 0.5f;
            if (nowOpen && !prevOpen[i]) {
                gCustom[sp].active = false;
                updateWindowHomes(false);
                if (G.panels[sp].alpha < 0.05f) setPose(G.panels[sp], {gHome[sp].pos, gHome[sp].rot, gHome[sp].scale * slotRelScale(sp)});
            } else if (!nowOpen && prevOpen[i]) {
                gCustom[sp].active = false;
            }
            prevOpen[i] = nowOpen;
        }
    }
    int avTrip = (lroundf(G.shell[S_MIRROR]) == 2 && G.panels[P_MAIN].alpha < 0.05f && G.panels[P_LEFT].alpha > 0.05f) ? 1 : 0;
    if (avTrip != seenAvTrip) { seenAvTrip = avTrip; updateWindowHomes(false); }
    static float seenFar = 0;
    if (G.shell[S_FAR] != seenFar) { seenFar = G.shell[S_FAR]; gCustom[P_MAIN].active = false; updateWindowHomes(true); }

    {   // window size requests from the shell
        static float seenScaleSeq = 0;
        if (G.shell[S_SCALESEQ] != seenScaleSeq) {
            seenScaleSeq = G.shell[S_SCALESEQ];
            int sp = (int) G.shell[S_SCALEP];
            if (sp >= 0 && sp < NP && G.shell[S_SCALEV] > 0.1f) {
                if (panelIsBrowser(sp)) gBrowserScale = G.shell[S_SCALEV];
                if (sp == P_MAIN || sp == P_LEFT || sp == P_RIGHT) updateSideSlots(false);
                else G.panels[sp].tscale = gHome[sp].scale * G.shell[S_SCALEV];
            }
        }
    }

    // home environment: only load/draw when in Home mode (envMode == 0), freeing GPU RAM during in-game menu
    static int gEnvFailedId = -1;
    int wantEnv = (int) G.shell[S_ENVID];
    if (envMode == 0 && wantEnv >= 0 && wantEnv < MAX_ENVS && (wantEnv != gEnvCur || (!gEnv.loaded && wantEnv != gEnvFailedId))) {
        if (gEnv.loaded && gEnvCur >= 0 && gEnvFade > 0.001f && envAlpha > 0.01f) gEnvFade = std::max(0.f, gEnvFade - dt / 0.25f);
        else {
            gEnv.destroy();
            gEnvCur = wantEnv;
            gEnvFailedId = -1;
            if (!gEnv.load(envDir(wantEnv).c_str(), 0)) {
                LOGE("environment %d failed to load; falling back to default", wantEnv);
                if (wantEnv != 1 && gEnv.load(ENV_DIRS[1], 0)) {
                    gEnvFailedId = -1;
                } else {
                    gEnvFailedId = wantEnv;
                }
            }
            G.envTime = 0;
            gEnvFade = 0;
            gHomeWalk = {0, 0, 0};
        }
    } else gEnvFade = std::min(1.f, gEnvFade + dt / 0.35f);
    if (envMode != 0 || !isFreeTeleportOn()) gHomeWalk = {0, 0, 0};
    int curSkyIdx = (envMode == 0 && isV57Ui()) ? skyboxIdxUi() : 0;
    if (curSkyIdx == 7) ensureCustomSkyboxTex(curSkyIdx, skyboxGenUi());
    // thumbnails for the Virtual Environment page (rendered once, cached by the shell)
    {
        static int thumbWait = 0;
        static int lastThumbReq = -1;
        static int thumbFailCount[MAX_ENVS] = {0};
        int tr = (int) G.shell[S_THUMB];
        if (tr >= 0 && tr < MAX_ENVS && thumbFailCount[tr] < 2) {
            if (tr != lastThumbReq) { lastThumbReq = tr; thumbWait = 0; }
            if (++thumbWait > 14) { thumbWait = 0; thumbFailCount[tr]++; renderThumb(tr); }
        } else {
            lastThumbReq = -1;
            thumbWait = 0;
        }
    }
    if (G.extRefresh && G.xrRequestRefreshFB && focused && G.shell[S_REFRESH_HZ] > 30.f) {
        float wantHz = G.shell[S_REFRESH_HZ];
        double nowR = upMs();
        if (fabsf(wantHz - G.appliedRefreshHz) > 1.f && (nowR - G.lastRefreshTryMs) > 500.0) {
            G.lastRefreshTryMs = nowR;
            float pick = 0.f, bestDiff = 1e9f;
            for (float r : G.availRates) {
                float diff = fabsf(r - wantHz);
                if (diff < bestDiff) { bestDiff = diff; pick = r; }
            }
            if (pick <= 0.f) pick = wantHz;
            XrResult rr = G.xrRequestRefreshFB(G.session, pick);
            if (XR_SUCCEEDED(rr)) {
                G.appliedRefreshHz = wantHz;
                if (G.xrSetPerfLevel) {
                    XrPerfSettingsLevelEXT lvl = (pick >= 100.f)
                            ? XR_PERF_SETTINGS_LEVEL_BOOST_EXT : XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT;
                    G.xrSetPerfLevel(G.session, XR_PERF_SETTINGS_DOMAIN_CPU_EXT, lvl);
                    G.xrSetPerfLevel(G.session, XR_PERF_SETTINGS_DOMAIN_GPU_EXT, lvl);
                }
                float live = pick;
                if (G.xrGetRefreshFB && XR_SUCCEEDED(G.xrGetRefreshFB(G.session, &live)) && live > 30.f) {
                    G.liveRefreshHz = live;
                } else {
                    G.liveRefreshHz = pick;
                }
                if (G.mRefreshRate) { G.env->CallVoidMethod(G.activity, G.mRefreshRate, (jfloat) G.liveRefreshHz); jniCheck(); }
                LOGI("switched display refresh rate to %.0f Hz (live=%.0f Hz, requested=%.0f Hz)", pick, G.liveRefreshHz, wantHz);
            } else {
                LOGW("xrRequestDisplayRefreshRateFB(%.0f) returned %d, will retry", pick, (int) rr);
            }
        }
    }
    setPassthrough(envMode == 2);
    updateRecording(G.shell[S_REC] > 0.5f);
    int mirrorMode = (envMode == 0 && envAlpha > 0.5f && G.shell[S_WEBXR] < 0.5f) ? (int) lroundf(G.shell[S_MIRROR]) : 0;
    int mirrorModeAv = mirrorMode;   // avatar body is drawn whenever the avatar is on
    if (mirrorMode == 1 && (((int) lroundf(G.shell[S_AV_MORPH3])) & 32)) mirrorMode = 0;   // Settings: Home Mirror hidden
    V3 mirHeadP{0, 1.55f, 0}; Q4 mirHeadQ{0, 0, 0, 1};
    bool mirHeadOk = locate(G.viewSpace, t, mirHeadP, mirHeadQ);
    if (mirrorMode > 0 && mirHeadOk) updateMirrorPose(dt, mirrorMode, mirHeadP, mirHeadQ, gUiValid, gUiHead, gUiRot);
    else if (mirrorMode == 0) gMirrorDragging = false;

    // ---- pointer + Direct Touch ("Tablet Mode") + grab-bar dragging + interactive Home Mirror
    Laser laser{false, {}, {}, false, false, {0, 0, 0, 1}, 0.f, 0.f, false, 0.f};
    static int gCurLastPanel = -2;
    static V3 gCurSmPos = {0, 0, -1};
    static Q4 gCurSmRot = {0, 0, 0, 1};
    static float gCurAlpha = 0.f;
    Hand &ah = G.hands[G.activeHand];
    int hitPanel = -1;
    SteamHit stHit;
    int hitMirrorKind = 0; // 0=none, 1=mirror glass, 2=white grab pill bar
    float hx = 0, hy = 0;
    float mirHitDist = 1.5f;
    V3 mirHitPos{};
    bool mirrorLaserOk = mirrorMode > 0 && focused;
    bool fastHand = isFastHandOn() && HT[G.activeHand].active && !HT[G.activeHand].fromController;
    if ((laserOn || mirrorLaserOk) && ah.aimValid) {
        V3 o = ah.aimPos, d = qrot(ah.aimRot, v3(0, 0, -1));
        float best = 1e9f, bestYaw = 0;
        V3 hitPos{};
        if (laserOn && !gMirrorDragging) {
            for (int p: {P_CALL, P_MAIN, P_DOCK, P_KEY, P_LEFT, P_RIGHT}) {
                float dd, px, py, hyaw = 0;
                V3 hp;
                const float *sr = G.solid[p];
                auto in = [&](const float *r) { return r[2] > r[0] && px >= r[0] && px <= r[2] && py >= r[1] && py <= r[3]; };
                if (G.panels[p].alpha > 0.25f && !steamHides(p) && rayPanel(G.panels[p], o, d, dd, px, py, hp, &hyaw) && (in(sr) || in(sr + 4) || in(sr + 8) || in(sr + 12)) && dd < best) {
                    best = dd; hitPanel = p; hx = px; hy = py; hitPos = hp; bestYaw = hyaw;
                }
            }
        }
        if (laserOn && !gMirrorDragging) {
            stHit = steamPointAt(steamIn(), o, d, ah.trigger > 0.6f);
            if (stHit.i >= 0 && stHit.t < best) { best = stHit.t; hitPanel = -1; hitPos = stHit.p; } else stHit.i = -1;
        }
        if (mirrorLaserOk) {
            float mDist = 0;
            V3 mHit{};
            int mk = rayMirror(o, d, mDist, mHit);
            if (mk > 0 && (gMirrorDragging || mDist < best)) {
                best = mDist; hitPanel = -1; stHit.i = -1; hitMirrorKind = mk; hitPos = mHit;
                mirHitDist = mDist; mirHitPos = mHit;
            }
        }
        if (laserOn || hitMirrorKind > 0 || gMirrorDragging) {
            float rawFill = (HT[G.activeHand].active && !HT[G.activeHand].fromController)
                    ? std::max(ah.trigger, HT[G.activeHand].pinchStrength)
                    : ah.trigger;
            float tgtFill = std::max(0.f, std::min(1.f, (rawFill - 0.03f) / 0.57f));
            float fRate = (tgtFill > gCurFillAnim) ? 28.f : 22.f;
            gCurFillAnim += (tgtFill - gCurFillAnim) * (1.f - expf(-dt * fRate));
            laser.show = true;
            laser.a = o;
            laser.hit = hitPanel >= 0 || stHit.i >= 0 || hitMirrorKind > 0 || gMirrorDragging;
            laser.active = ah.trigger > 0.6f;
            laser.trigger = gCurFillAnim;
            V3 rawB = gMirrorDragging ? add(o, mul(d, gMirrorDragDist)) : (laser.hit ? hitPos : add(o, mul(d, 0.30f)));
            Q4 rawRot = stHit.i >= 0 ? stHit.rot : hitPanel >= 0 ? qmul(G.panels[hitPanel].rot, qaxis(v3(0, 1, 0), bestYaw))
                      : (hitMirrorKind > 0 || gMirrorDragging) ? gMirrorRot : gCurSmRot;
            int curId = gMirrorDragging ? -3 : (hitMirrorKind > 0 ? -4 : stHit.i >= 0 ? 1000 + gSteam.l[stHit.i].id : hitPanel);
            if (laser.hit) {
                if (curId != gCurLastPanel || gCurAlpha < 0.05f) {
                    gCurSmPos = rawB;
                    gCurSmRot = rawRot;
                } else {
                    // Hand Tracking 2.2 Fast Motion Mode cuts pointer lag dramatically during fast hand movements
                    float sk = 1.f - expf(-dt * (fastHand ? 92.f : 48.f));
                    gCurSmPos = add(gCurSmPos, mul(sub(rawB, gCurSmPos), sk));
                    gCurSmRot = qnlerp(gCurSmRot, rawRot, sk);
                }
                gCurLastPanel = curId;
                gCurAlpha = std::min(1.f, gCurAlpha + dt * 15.f);
                laser.b = gCurSmPos;
                laser.hitRot = gCurSmRot;
            } else {
                gCurAlpha = std::max(0.f, gCurAlpha - dt * 16.f);
                laser.b = gCurAlpha > 0.01f ? gCurSmPos : rawB;
                laser.hitRot = gCurSmRot;
                if (gCurAlpha <= 0.01f) gCurLastPanel = -2;
            }
            laser.dotAlpha = gCurAlpha;
        }
    } else {
        gCurAlpha = 0.f;
        gCurLastPanel = -2;
    }

    // Ray trigger/pinch anti-slip lock: stabilize pointer coordinate during click pull so wrist/finger recoil never slips off buttons!
    if (hitPanel >= 0 && ah.trigger > 0.25f) {
        if (gRayLockPanel != hitPanel) {
            gRayLockPanel = hitPanel;
            gRayLockPx = hx;
            gRayLockPy = hy;
        } else {
            float rdx = hx - gRayLockPx, rdy = hy - gRayLockPy;
            if (hypotf(rdx, rdy) <= 36.f) {
                hx = gRayLockPx;
                hy = gRayLockPy;
            } else {
                gRayLockPx = hx;
                gRayLockPy = hy;
            }
        }
    } else {
        gRayLockPanel = -1;
    }

    // ---- v57 Direct Touch ("Tablet Mode") for BOTH bare tracked hands AND controller hands,
    //      plus physical surface stop so hands NEVER poke through windows!
    gDtHand = -1;
    bool dtActive = false;
    V3 dtTipPos = {};
    for (int hi = 0; hi < 2; hi++) {
        gHandStopOfs[hi] = {0, 0, 0};
        gHandClipPlane[hi][0] = gHandClipPlane[hi][1] = gHandClipPlane[hi][2] = gHandClipPlane[hi][3] = 0.f;
    }
    if (isDirectTouchOn() && laserOn && !gMirrorDragging) {
        float bestAbsZ = 1e9f;
        int bestHand = -1, bestPanel = -1;
        float bestPx = 0.f, bestPy = 0.f, bestSignedZ = 0.f;
        V3 bestSurfWorld = {};
        Q4 bestSurfRot = {0, 0, 0, 1};
        static const int CHECK_JOINTS[5] = {
            XR_HAND_JOINT_INDEX_TIP_EXT, XR_HAND_JOINT_INDEX_DISTAL_EXT,
            XR_HAND_JOINT_MIDDLE_TIP_EXT, XR_HAND_JOINT_RING_TIP_EXT, XR_HAND_JOINT_THUMB_TIP_EXT
        };
        for (int hi = 0; hi < 2; hi++) {
            const TrackedHand &th = HT[hi];
            bool bareHand = th.active && !th.fromController && G.shell[S_HANDS] > 0.5f;
            bool ctrlHand = !bareHand && G.hands[hi].gripValid && G.hands[hi].ctrlAimValid;
            if (!bareHand && !ctrlHand) continue;

            V3 tip = bareHand ? th.jointPos[XR_HAND_JOINT_INDEX_TIP_EXT]
                    : (gCtrlHandInit[hi] ? ctrlHandJointWorld(hi, XR_HAND_JOINT_INDEX_TIP_EXT) : G.hands[hi].ctrlAimPos);

            float maxPen = 0.f;
            V3 penNormal = {0, 0, 0};
            V3 penPlanePt = {0, 0, 0};

            for (int p : {P_CALL, P_KEY, P_DOCK, P_MAIN, P_LEFT, P_RIGHT}) {
                const Panel &P = G.panels[p];
                if (P.alpha <= 0.25f) continue;
                float uw = P.uw > 0 ? P.uw : P.wpx, uh = P.uh > 0 ? P.uh : P.hpx;
                float wm = P.wm * uw / P.wpx * P.scale, hm = P.hm * uh / P.hpx * P.scale;
                if (wm < 1e-4f || hm < 1e-4f) continue;
                bool curved = (p == P_MAIN && G.shell[S_FAR] > .5f) || ((G.shell[S_FULLVIEW] > 0.5f || isRift2Ui() || isSteamUi()) && (p == P_MAIN || p == P_LEFT || p == P_RIGHT || (isSteamUi() && p == P_DOCK)));
                const float R = curvUnit() * wm;
                Q4 invRot = qconj(P.rot);

                // 1) Physical surface stop check across finger joints so hands NEVER pass through windows!
                // (Skip flat-quad stop check on Rift 3D belt mesh — the 3D belt has its own exact mesh raycast below
                // so a flat quad never lifts the visual hand several cm above the buttons!)
                if (!(isRift2Ui() && p == P_DOCK && gRiftMeshesOk)) {
                    int nChk = bareHand ? 5 : (gCtrlHandInit[hi] ? 3 : 1);
                    for (int ci = 0; ci < nChk; ci++) {
                        V3 jp = bareHand ? th.jointPos[CHECK_JOINTS[ci]]
                                : (gCtrlHandInit[hi] ? ctrlHandJointWorld(hi, CHECK_JOINTS[ci]) : G.hands[hi].ctrlAimPos);
                        V3 lp = qrot(invRot, sub(jp, P.pos));
                        float u, v, sZ, hyaw = 0.f;
                        V3 surfLoc;
                        if (curved) {
                            float ang = atan2f(lp.x, std::max(0.05f, R - lp.z));
                            u = 0.5f + ang / (2.f * CURV_HALF_ANG);
                            v = 0.5f - lp.y / hm;
                            sZ = R - hypotf(lp.x, R - lp.z);
                            hyaw = -ang;
                            surfLoc = v3(sinf(ang) * R, lp.y, R * (1.f - cosf(ang)));
                        } else {
                            u = lp.x / wm + 0.5f;
                            v = 0.5f - lp.y / hm;
                            sZ = lp.z;
                            surfLoc = v3(lp.x, lp.y, 0.f);
                        }
                        float chkPx = u * uw, chkPy = v * uh;
                        const float *srChk = G.solid[p];
                        auto inSolid = [&](const float *r) { return r[2] > r[0] && chkPx >= r[0] && chkPx <= r[2] && chkPy >= r[1] && chkPy <= r[3]; };
                        if (!steamHides(p) && (inSolid(srChk) || inSolid(srChk + 4)) && sZ < 0.0025f && sZ > -0.22f) {
                            float pen = std::min(0.22f, 0.0025f - sZ);
                            if (pen > maxPen) {
                                maxPen = pen;
                                Q4 sRot = qmul(P.rot, qaxis(v3(0, 1, 0), hyaw));
                                penNormal = norm(qrot(sRot, v3(0, 0, 1)));
                                penPlanePt = add(add(P.pos, qrot(P.rot, surfLoc)), mul(penNormal, 0.002f));
                            }
                        }
                    }
                }

                // 2) Index fingertip Direct Touch hover / click hit test
                V3 lp = qrot(invRot, sub(tip, P.pos));
                float px = 0.f, py = 0.f, signedZ = 0.f, hyaw = 0.f;
                V3 surfLocal{};
                if (isRift2Ui() && p == P_DOCK && gRiftMeshesOk) {
                    // Poke directly onto the real 3D curved Oculus 1.43 belt_strip / infoPanel / flyoutPanel meshes!
                    // Account for belt_strip's 15-deg local normal tilt + fingertip skin radius so it clicks RIGHT ON the button surface!
                    V3 beltN = norm(qrot(P.rot, v3(0, -0.26f, 0.965f)));
                    V3 probeO = add(tip, mul(beltN, 0.12f));
                    V3 probeD = mul(beltN, -1.f);
                    float rDist = 0.f, rPx = 0.f, rPy = 0.f;
                    V3 rHit{};
                    if (!rayPanel(P, probeO, probeD, rDist, rPx, rPy, rHit)) continue;
                    // Subtract 11mm fingertip-to-center offset so click triggers precisely when skin touches the button!
                    signedZ = (rDist - 0.12f) + 0.011f;
                    px = rPx;
                    py = rPy;
                    surfLocal = qrot(invRot, sub(rHit, P.pos));
                    if (signedZ < -0.006f && signedZ > -0.18f) {
                        float pen = std::min(0.16f, -0.006f - signedZ);
                        if (pen > maxPen) {
                            maxPen = pen;
                            penNormal = beltN;
                            penPlanePt = add(rHit, mul(beltN, 0.002f));
                        }
                    }
                } else if (curved) {
                    float ang = atan2f(lp.x, std::max(0.05f, R - lp.z));
                    float u = 0.5f + ang / (2.f * CURV_HALF_ANG);
                    if (u < 0.f || u > 1.f || steamHides(p)) continue;
                    px = u * uw;
                    py = (0.5f - lp.y / hm) * uh;
                    signedZ = R - hypotf(lp.x, R - lp.z);
                    hyaw = -ang;
                    surfLocal = v3(sinf(ang) * R, lp.y, R * (1.f - cosf(ang)));
                } else {
                    float u = lp.x / wm + 0.5f;
                    if (u < 0.f || u > 1.f) continue;
                    px = u * uw;
                    py = (0.5f - lp.y / hm) * uh;
                    signedZ = lp.z;
                    surfLocal = v3(lp.x, lp.y, 0.f);
                }
                if (py < 0.f || py > uh || steamHides(p)) continue;
                float maxZ = bareHand ? 0.085f : 0.070f;
                if (signedZ < -0.18f || signedZ > maxZ) continue;
                const float *sr = G.solid[p];
                auto inR = [&](const float *r) { return r[2] > r[0] && px >= r[0] && px <= r[2] && py >= r[1] && py <= r[3]; };
                if (!(inR(sr) || inR(sr + 4) || inR(sr + 8) || inR(sr + 12))) continue;
                float az = fabsf(signedZ);
                if (az < bestAbsZ) {
                    bestAbsZ = az;
                    bestHand = hi;
                    bestPanel = p;
                    bestPx = px;
                    bestPy = py;
                    bestSignedZ = signedZ;
                    bestSurfWorld = add(P.pos, qrot(P.rot, surfLocal));
                    bestSurfRot = qmul(P.rot, qaxis(v3(0, 1, 0), hyaw));
                    dtTipPos = tip;
                }
            }
            if (maxPen > 0.0001f) {
                gHandStopOfs[hi] = mul(penNormal, maxPen);
                gHandClipPlane[hi][0] = penNormal.x;
                gHandClipPlane[hi][1] = penNormal.y;
                gHandClipPlane[hi][2] = penNormal.z;
                gHandClipPlane[hi][3] = dot(penPlanePt, penNormal);
            }
        }
        bool wasDown = gDtDown;
        if (bestPanel >= 0) {
            dtActive = true;
            gDtHand = bestHand;
            G.activeHand = bestHand;
            // Adaptive fingertip hover smoothing so finger jitter near glass never causes drift before contact
            if (gDtSmPanel != bestPanel) {
                gDtSmPanel = bestPanel;
                gDtSmPx = bestPx;
                gDtSmPy = bestPy;
                gDtPrevZ = bestSignedZ;
            } else {
                float dRaw = hypotf(bestPx - gDtSmPx, bestPy - gDtSmPy);
                float alpha = std::max(0.18f, std::min(0.75f, 0.18f + dRaw * 0.018f));
                gDtSmPx += (bestPx - gDtSmPx) * alpha;
                gDtSmPy += (bestPy - gDtSmPy) * alpha;
            }
            // True glass-plane contact threshold (4mm press, 14mm release hysteresis, front-approach only)
            if (!gDtDown && bestSignedZ <= 0.004f && gDtPrevZ > -0.015f) {
                gDtDown = true;
            } else if (gDtDown && bestSignedZ > 0.014f) {
                gDtDown = false;
            }
            gDtPrevZ = bestSignedZ;

            if (gDtDown) {
                if (!wasDown || gDtLockPanel != bestPanel) {
                    gDtLockPanel = bestPanel;
                    gDtDownPx = gDtLockPx = gDtSmPx;
                    gDtDownPy = gDtLockPy = gDtSmPy;
                    gDtDragging = false;
                } else {
                    float dFromDown = hypotf(bestPx - gDtDownPx, bestPy - gDtDownPy);
                    if (!gDtDragging && dFromDown > 52.f) {
                        gDtDragging = true;
                    }
                    if (gDtDragging) {
                        // Smoothly track intentional drag/scroll without jumping
                        gDtLockPx += (bestPx - gDtLockPx) * 0.45f;
                        gDtLockPy += (bestPy - gDtLockPy) * 0.45f;
                    }
                }
                hitPanel = gDtLockPanel;
                hx = gDtLockPx;
                hy = gDtLockPy;
            } else if (wasDown && gDtLockPanel >= 0) {
                // CRITICAL anti-slip release frame: keep exact locked button coordinate as finger lifts off!
                hitPanel = gDtLockPanel;
                hx = gDtLockPx;
                hy = gDtLockPy;
                gDtDragging = false;
            } else {
                hitPanel = bestPanel;
                hx = gDtSmPx;
                hy = gDtSmPy;
                gDtLockPanel = bestPanel;
                gDtLockPx = gDtSmPx;
                gDtLockPy = gDtSmPy;
                gDtDragging = false;
            }
            hitMirrorKind = 0;
            // No circle or laser dot under fingertips during Direct Touch!
            laser = {false, {}, {}, false, false, {0, 0, 0, 1}, 0.f, 0.f, true, 0.f};
        } else if (wasDown && gDtLockPanel >= 0) {
            // Finger pulled away completely while pressed: release cleanly on the exact locked button coordinate!
            dtActive = true;
            gDtDown = false;
            gDtDragging = false;
            hitPanel = gDtLockPanel;
            hx = gDtLockPx;
            hy = gDtLockPy;
            hitMirrorKind = 0;
            laser = {false, {}, {}, false, false, {0, 0, 0, 1}, 0.f, 0.f, true, 0.f};
            gDtLockPanel = -1;
            gDtSmPanel = -1;
            gDtPrevZ = 0.10f;
        } else {
            gDtDown = false;
            gDtDragging = false;
            gDtLockPanel = -1;
            gDtSmPanel = -1;
            gDtPrevZ = 0.10f;
        }
    } else {
        gDtDown = false;
        gDtDragging = false;
        gDtLockPanel = -1;
        gDtSmPanel = -1;
        gDtPrevZ = 0.10f;
    }

    tickRiftBeltAnims(dt);

    // ---- v57 Near/Tablet Mode frosted glass bezel: soft radial spotlight ONLY around your hand/pointer (full ring only while dragging)!
    gBezelHovered = false;
    float bezelTgtAlpha = 0.f;
    float bezelTgtDrag = gBezelDragging ? 1.f : 0.f;
    {
        V3 bCen; Q4 bRot; float bOutW, bOutH, bInHW, bInHH;
        bool sideFocused = (hitPanel == P_LEFT || hitPanel == P_RIGHT || hitPanel == P_CALL);
        if (laserOn && !gMirrorDragging && !sideFocused && computeTabletBezel(bCen, bRot, bOutW, bOutH, bInHW, bInHH)) {
            Q4 invB = qconj(bRot);
            float bestEdge = 1e9f;
            float bestX = gBezelHotX, bestY = gBezelHotY;
            auto testEdgePt = [&](V3 bl, bool allowGrab, V3 hitW, V3 oR, float trigR) {
                float dxOut = fabsf(bl.x) - bOutW * 0.5f;
                float dyOut = fabsf(bl.y) - bOutH * 0.5f;
                float dxIn  = bInHW - fabsf(bl.x);
                float dyIn  = bInHH - fabsf(bl.y);
                float distOutside = std::max(0.f, std::max(dxOut, dyOut));
                float distInside  = std::max(0.f, std::min(dxIn, dyIn));
                float edgeDist = distOutside + distInside;
                if (edgeDist < bestEdge) { bestEdge = edgeDist; bestX = bl.x; bestY = bl.y; }
                bool inOuter = dxOut <= 0.010f && dyOut <= 0.010f;
                bool inInner = dxIn > 0.004f && dyIn > 0.004f;
                if (allowGrab && hitPanel < 0 && stHit.i < 0 && inOuter && !inInner) {
                    gBezelHovered = true;
                    laser = {true, oR, hitW, true, (trigR > 0.6f), bRot, trigR, 1.f, false, 0.f};
                }
            };
            // Check laser ray on bezel plane
            if (ah.aimValid) {
                V3 o = ah.aimPos, d = qrot(ah.aimRot, v3(0, 0, -1)), n = qrot(bRot, v3(0, 0, 1));
                float den = dot(n, d);
                if (fabsf(den) > 1e-4f) {
                    float tt = dot(sub(bCen, o), n) / den;
                    if (tt > 0.05f && tt < 2.2f) {
                        V3 bHit = add(o, mul(d, tt));
                        testEdgePt(qrot(invB, sub(bHit, bCen)), true, bHit, o, std::max(ah.trigger, ah.squeeze));
                    }
                }
            }
            // Also check bare/controller index fingertips near bezel edge for true hand-proximity spotlight!
            for (int hi = 0; hi < 2; hi++) {
                bool bareH = HT[hi].active && !HT[hi].fromController && G.shell[S_HANDS] > 0.5f;
                bool ctrlH = !bareH && G.hands[hi].gripValid && gCtrlHandInit[hi];
                if (!bareH && !ctrlH) continue;
                V3 tip = bareH ? HT[hi].jointPos[XR_HAND_JOINT_INDEX_TIP_EXT] : ctrlHandJointWorld(hi, XR_HAND_JOINT_INDEX_TIP_EXT);
                V3 bl = qrot(invB, sub(tip, bCen));
                if (fabsf(bl.z) < 0.14f) testEdgePt(bl, false, tip, tip, 0.f);
            }
            bool sideOpen = (G.panels[P_LEFT].alpha > 0.08f || G.panels[P_RIGHT].alpha > 0.08f);
            if (!sideOpen && bestEdge < 0.095f) {
                bezelTgtAlpha = std::max(0.f, std::min(1.f, 1.f - bestEdge / 0.095f));
                gBezelHotX += (bestX - gBezelHotX) * std::min(1.f, dt * 22.f);
                gBezelHotY += (bestY - gBezelHotY) * std::min(1.f, dt * 22.f);
            }
        }
    }
    gBezelAlpha += (bezelTgtAlpha - gBezelAlpha) * std::min(1.f, dt * (bezelTgtAlpha > gBezelAlpha ? 12.f : 9.f));
    gBezelDragGlow += (bezelTgtDrag - gBezelDragGlow) * std::min(1.f, dt * 10.f);
    // Mirror glass hover/click + white grab pill hover/drag (X-axis horizontal arc only, exact Quest pill easing!)
    bool hitMirGlass = (hitMirrorKind == 1) && !gMirrorDragging;
    bool hitMirPill  = (hitMirrorKind == 2) || gMirrorDragging;
    float hoverK = 1.f - expf(-dt * 14.f);
    gMirrorHoverAnim += ((hitMirGlass ? 1.f : 0.f) - gMirrorHoverAnim) * hoverK;
    gMirrorPillHoverAnim += ((hitMirPill ? 1.f : 0.f) - gMirrorPillHoverAnim) * hoverK;
    {
        float hapticK = G.shell[S_HAPTIC];
        bool trigNow = ah.trigger > 0.6f;
        if ((hitMirGlass && !gMirrorWasHovered) || (hitMirPill && !gMirrorPillWasHovered)) {
            if (hapticK > 0.01f) haptic(G.activeHand, 0.14f * hapticK, 10000000);
            if (G.mMirrorClick) { G.env->CallVoidMethod(G.activity, G.mMirrorClick, (jint) 1); jniCheck(); }
        }
        if (gMirrorDragging) {
            if (ah.trigger < 0.4f || !ah.aimValid || mirrorMode == 0) {
                gMirrorDragging = false;
                gMirrorDragSmInit = false;
                gMirrorUserPos = gMirrorPos;
                gMirrorUserRot = gMirrorRot;
                gMirrorPlacedByUser = true;
                if (G.mMirrorClick) { G.env->CallVoidMethod(G.activity, G.mMirrorClick, (jint) 3); jniCheck(); }
            } else if (mirHeadOk) {
                // X-axis horizontal arc dragging around the user: thumbstick pushes mirror further away (up to 4.2m) without letting it come too close!
                V3 o = ah.aimPos, d = qrot(ah.aimRot, v3(0, 0, -1));
                gMirrorDragRadiusXZ = std::max(MIRROR_MIN_DIST, std::min(4.2f, gMirrorDragRadiusXZ + ah.thumbY * 0.032f));
                V3 ptOnRay = add(o, mul(d, gMirrorDragRadiusXZ));
                float rayYaw = atan2f(ptOnRay.x - mirHeadP.x, ptOnRay.z - mirHeadP.z);
                float targetYaw = rayYaw + gMirrorDragYawOff;
                if (!gMirrorDragSmInit) { gMirrorDragYawSm = targetYaw; gMirrorDragSmInit = true; }
                float dyaw = targetYaw - gMirrorDragYawSm;
                while (dyaw > 3.14159265f) dyaw -= 6.2831853f;
                while (dyaw < -3.14159265f) dyaw += 6.2831853f;
                gMirrorDragYawSm += dyaw * (1.f - expf(-dt * 14.f));
                float rXZ = std::max(MIRROR_MIN_DIST, gMirrorDragRadiusXZ);
                V3 newPos = v3(mirHeadP.x + sinf(gMirrorDragYawSm) * rXZ, gMirrorDragFixedY, mirHeadP.z + cosf(gMirrorDragYawSm) * rXZ);
                V3 toH = sub(mirHeadP, newPos);
                gMirrorPos = newPos;
                gMirrorRot = qaxis(v3(0, 1, 0), atan2f(toH.x, toH.z));
                gMirrorUserPos = gMirrorPos;
                gMirrorUserRot = gMirrorRot;
                // Keep laser dot locked neatly to the mirror's white grab pill (never overshoots!)
                float mh = MIRROR_H_M * gMirrorScale;
                laser.b = add(gMirrorPos, qrot(gMirrorRot, v3(0, -(mh * 0.5f + PILL_GAP_M * gMirrorScale), 0.002f)));
                laser.hitRot = gMirrorRot;
            }
        } else if (trigNow && !gMirrorTrigWasDown) {
            if (hitMirrorKind == 2 && ah.aimValid) {
                // Start X-axis-only dragging of mirror by its white grab pill bar!
                gMirrorDragging = true;
                gMirrorDragDist = std::max(MIRROR_MIN_DIST, mirHitDist);
                gMirrorDragFixedY = gMirrorPos.y;
                if (mirHeadOk) {
                    float dx = gMirrorPos.x - mirHeadP.x, dz = gMirrorPos.z - mirHeadP.z;
                    gMirrorDragRadiusXZ = std::max(MIRROR_MIN_DIST, sqrtf(dx * dx + dz * dz));
                    float mirYaw = atan2f(dx, dz);
                    V3 o = ah.aimPos, d = qrot(ah.aimRot, v3(0, 0, -1));
                    V3 ptOnRay = add(o, mul(d, gMirrorDragRadiusXZ));
                    float rayYaw = atan2f(ptOnRay.x - mirHeadP.x, ptOnRay.z - mirHeadP.z);
                    float off = mirYaw - rayYaw;
                    while (off > 3.14159265f) off -= 6.2831853f;
                    while (off < -3.14159265f) off += 6.2831853f;
                    gMirrorDragYawOff = off;
                    gMirrorDragYawSm = mirYaw;
                } else {
                    gMirrorDragRadiusXZ = 1.65f;
                    gMirrorDragYawOff = 0.f;
                }
                gMirrorDragSmInit = true;
                if (hapticK > 0.01f) haptic(G.activeHand, 0.35f * hapticK, 20000000);
                if (G.mMirrorClick) { G.env->CallVoidMethod(G.activity, G.mMirrorClick, (jint) 2); jniCheck(); }
            } else if (hitMirrorKind == 1) {
                // Click mirror glass -> open v44 Avatar Customization Menu!
                if (hapticK > 0.01f) haptic(G.activeHand, 0.42f * hapticK, 22000000);
                if (G.mMirrorClick) { G.env->CallVoidMethod(G.activity, G.mMirrorClick, (jint) 0); jniCheck(); }
            }
        }
        gMirrorWasHovered = hitMirGlass;
        gMirrorPillWasHovered = hitMirPill;
        gMirrorTrigWasDown = trigNow;
    }
    static int dragPanel = -1, swapTarget = -1, resizeSentW = 0, resizeSentH = 0;
    static double resizeSentAt = 0;
    int &resizePanel = gResizePanel;
    static bool resizing = false;
    if (resizing) {
        Panel &P = G.panels[resizePanel];
        if (ah.trigger < 0.4f || !ah.aimValid) {
            resizing = false;
            gResizeSettle = G.envTime + 0.8;   // the last size is still on its way from the shell
            P.tscale = P.scale;
        } else {
            V3 o = ah.aimPos, d = qrot(ah.aimRot, v3(0, 0, -1)), n = qrot(P.rot, v3(0, 0, 1));
            float den = dot(n, d);
            if (fabsf(den) > 1e-4f) {
                float tt = dot(sub(gResizeAnchor, o), n) / den;
                if (tt > 0) {
                    V3 hit = add(o, mul(d, tt));
                    V3 l = qrot(qconj(P.rot), sub(hit, gResizeAnchor));
                    float k = P.wm / P.wpx * P.scale;
                    int uw = (int) std::max(900.f, std::min((float) P.wpx, gResizeSide * l.x / k));
                    int uh = (int) std::max(720.f, std::min((float) P.hpx, -l.y / k));
                    if ((abs(uw - resizeSentW) >= 6 || abs(uh - resizeSentH) >= 6) && G.envTime - resizeSentAt > 0.05) {
                        resizeSentW = uw;
                        resizeSentH = uh;
                        resizeSentAt = G.envTime;
                        G.env->CallVoidMethod(G.activity, G.mResize, resizePanel, uw, uh);
                        jniCheck();
                    }
                    gResizeSettle = G.envTime + 0.8;
                    placeFromAnchor(P);
                    laser = {true, o, hit, true, true, P.rot, 1.f};
                }
            }
        }
    }
    static float dragDist = 1, dragScaleRatio = 1, dragHeadDist = 1.f, dragStartScale = 0.58f;
    static bool gHandDragging = false;
    static int gHandDragIdx = -1;
    static int smPanel = -1;
    static V3 smTarget{};
    static V3 dragLocal{}, dragLocalU{};   // grab point in the panel's frame (scaled / unscaled)
    static Home dragOrig, swapPose;
    if (dragPanel >= 0) {
        Panel &P = G.panels[dragPanel];
        bool handPinchAlive = (gHandDragging && gHandDragIdx >= 0 && gHandDragIdx < 2
                               && HT[gHandDragIdx].active && !HT[gHandDragIdx].fromController
                               && (HT[gHandDragIdx].pinching || gDtDown));
        bool holdDrag = gHandDragging ? handPinchAlive
                      : gBezelDragging ? (ah.trigger >= 0.4f || ah.squeeze >= 0.4f)
                      : (ah.trigger >= 0.4f);
        bool poseAlive = gHandDragging ? handPinchAlive : ah.aimValid;
        if (!holdDrag || !poseAlive) {
            if (swapTarget >= 0) {
                // the windows trade places: textures swap now (the shell swaps the contents behind them), the
                // dropped window glides into the other's spot and the other finishes sliding into the old one
                Panel &Q = G.panels[swapTarget];
                bool qOpen = Q.alpha > 0.5f;
                Home drop = {P.pos, P.rot, P.scale}, qNow = {Q.pos, Q.rot, Q.scale};
                G.env->CallVoidMethod(G.activity, G.mSwap, dragPanel, swapTarget);
                jniCheck();
                std::swap(P.tex, Q.tex);
                std::swap(P.uw, Q.uw);
                std::swap(P.uh, Q.uh);
                setPose(Q, drop); setTarget(Q, swapPose);
                if (qOpen) {
                    setPose(P, qNow); setTarget(P, dragOrig);
                    std::swap(gCustom[dragPanel], gCustom[swapTarget]);
                } else {
                    setPose(P, gHome[dragPanel]); setTarget(P, gHome[dragPanel]);   // its slot is empty now
                    gCustom[dragPanel].active = false;
                    gCustom[swapTarget].active = false;
                    gHoldShow = swapTarget; gHoldHide = dragPanel; gHoldAlpha = std::max(P.alpha, 0.01f);
                    gHoldUntil = upMs() + 700;
                    Q.alpha = gHoldAlpha; P.alpha = 0;
                }
            } else if (dragPanel != P_KEY && dragPanel != P_DOCK && dragPanel != P_CALL && len(sub(P.pos, gHome[dragPanel].pos)) < 0.28f * gHome[dragPanel].scale) {
                setTarget(P, gHome[dragPanel]);   // dropped right on its slot: settle cleanly
                gCustom[dragPanel].active = false;
            } else if (dragPanel != P_DOCK) {
                Home placed = {P.pos, P.rot, P.scale};
                setTarget(P, placed);
                saveCustomPose(dragPanel, placed);
            }
            dragPanel = -1;
            swapTarget = -1;
            smPanel = -1;
            gHandDragging = false;
            gHandDragIdx = -1;
        } else {
            V3 o = gHandDragging ? HT[gHandDragIdx].pinchPos : ah.aimPos;
            V3 d = qrot(ah.aimRot, v3(0, 0, -1));
            float stickPush = (!gHandDragging && fabsf(ah.thumbY) > 0.12f) ? ah.thumbY : 0.f;
            float minDragD = 0.14f;
            float maxDragD = dragPanel == P_KEY ? 2.10f : (dragPanel == P_DOCK ? 2.40f : 2.90f);
            dragDist = std::max(minDragD, std::min(maxDragD, dragDist + stickPush * 0.025f));
            V3 target = gHandDragging ? o : add(o, mul(d, dragDist));
            // Smooth Quest-style inertia without ever snapping to a stale previous grab position
            if (smPanel != dragPanel) { smPanel = dragPanel; smTarget = target; }
            smTarget = add(smTarget, mul(sub(target, smTarget), 1 - expf(-dt * (gHandDragging ? 18.f : 12.f))));
            target = smTarget;
            V3 hp; Q4 hq;
            bool clampedFar = false, clampedNear = false;
            if (locate(G.viewSpace, t, hp, hq)) {
                if (dragPanel == P_DOCK) {
                    // Move freely forward & backward AND orbit around eye hp, with a clean comfort barrier so it can't come into your face!
                    const float MIN_DOCK_SC = 0.54f, MAX_DOCK_SC = 1.65f;
                    const float MIN_DOCK_DIST = 0.50f;
                    V3 dOfs = dockRefOfsUi();
                    float refLen = std::max(0.15f, len(dOfs));
                    float dPitch0 = asinf(std::max(-0.92f, std::min(0.92f, dOfs.y / refLen)));
                    V3 cen = sub(target, qrot(P.rot, mul(dragLocalU, P.scale)));
                    V3 v = sub(cen, hp);
                    float dist3D = len(v);
                    if (dist3D < 1e-4f) { v = v3(0, 0, -1); dist3D = 1.f; }
                    float minD = std::max(MIN_DOCK_DIST, MIN_DOCK_SC * refLen);
                    float maxD = MAX_DOCK_SC * refLen;
                    float clampedDist = dist3D;
                    if (clampedDist < minD) { clampedDist = minD; clampedNear = true; }
                    else if (clampedDist > maxD) { clampedDist = maxD; clampedFar = true; }
                    float sc = std::max(MIN_DOCK_SC, std::min(MAX_DOCK_SC, clampedDist / refLen));
                    V3 u = mul(v, 1.f / dist3D);
                    float uYaw = atan2f(-u.x, -u.z);
                    float uPitch = asinf(std::max(-0.92f, std::min(0.92f, u.y)));
                    float rigPitch = std::max(-0.55f, std::min(0.55f, uPitch - dPitch0));
                    Q4 R = qmul(qaxis(v3(0, 1, 0), uYaw), qaxis(v3(1, 0, 0), rigPitch));
                    layoutUi(hp, R, sc, true);
                } else {
                    // Move freely forward & backward AND face user cleanly; NEVER expand when grabbed or pulled close!
                    float minSc = std::min(dragStartScale * 0.88f, (dragPanel == P_KEY || dragPanel == P_CALL) ? 0.34f : 0.36f);
                    float maxSc = std::max(dragStartScale, dragPanel == P_KEY ? 0.96f : (dragPanel == P_CALL ? 1.25f : 1.85f));
                    const float minH = (dragPanel == P_KEY || dragPanel == P_CALL) ? 0.38f : 0.52f;
                    const float maxH = std::min(dragPanel == P_KEY ? 2.10f : 2.90f, maxSc / std::max(0.05f, dragScaleRatio));
                    float sc = P.scale;
                    Q4 rot = P.rot;
                    V3 centre = sub(target, qrot(rot, mul(dragLocalU, sc)));
                    for (int it = 0; it < 3; it++) {
                        V3 toC = sub(centre, hp);
                        float distH = len(toC);
                        if (distH < minH && distH > 1e-4f) {
                            centre = add(hp, mul(toC, minH / distH));
                            distH = minH;
                            clampedNear = true;
                        } else if (distH > maxH && distH > 1e-4f) {
                            centre = add(hp, mul(toC, maxH / distH));
                            distH = maxH;
                            clampedFar = true;
                        }
                        V3 n = norm(sub(hp, centre));
                        rot = qmul(qaxis(v3(0, 1, 0), atan2f(n.x, n.z)), qaxis(v3(1, 0, 0), -asinf(std::max(-1.f, std::min(1.f, n.y)))));
                        float rawSc = distH * dragScaleRatio;
                        if (clampedNear) rawSc = std::min(rawSc, dragStartScale);
                        sc = std::max(minSc, std::min(maxSc, rawSc));
                        centre = sub(target, qrot(rot, mul(dragLocalU, sc)));
                    }
                    V3 toCF = sub(centre, hp);
                    float distF = len(toCF);
                    if (distF < minH && distF > 1e-4f) { centre = add(hp, mul(toCF, minH / distF)); clampedNear = true; }
                    else if (distF > maxH && distF > 1e-4f) { centre = add(hp, mul(toCF, maxH / distF)); clampedFar = true; }
                    dragLocal = mul(dragLocalU, sc);
                    setPose(P, {centre, rot, sc});
                    setTarget(P, {centre, rot, sc});
                    if (dragPanel == P_MAIN || dragPanel == P_LEFT || dragPanel == P_RIGHT) {
                        // swap with another slot (including snapping back into the middle P_MAIN slot!) with generous depth tolerance
                        int cand = -1;
                        float best = 1e9f;
                        Home candPose{};
                        V3 dirC = norm(sub(centre, hp));
                        float distC = len(sub(centre, hp));
                        for (int q: {P_MAIN, P_LEFT, P_RIGHT}) {
                            if (q == dragPanel) continue;
                            bool open = G.panels[q].alpha > 0.5f;
                            Home rest = q == swapTarget ? swapPose : open ? Home{G.panels[q].tpos, G.panels[q].trot, G.panels[q].tscale} : gHome[q];
                            float vis = G.panels[q].uw > 0 ? G.panels[q].uw / G.panels[q].wpx : 1.f;
                            float kMain = (q == P_MAIN) ? 1.18f : 1.0f;
                            float reach = (q == swapTarget ? 0.92f : 0.72f) * kMain * G.panels[q].wm * vis * rest.scale;
                            V3 toR = sub(rest.pos, hp);
                            float along = dot(toR, dirC);
                            float lat = (along > 0 && fabsf(distC - len(toR)) < 0.95f) ? len(sub(toR, mul(dirC, along))) : 1e9f;
                            float dd = std::min(len(sub(centre, rest.pos)), lat);
                            if (dd < reach && dd < best) { best = dd; cand = q; candPose = rest; }
                        }
                        if (cand != swapTarget) {
                            if (swapTarget >= 0 && G.panels[swapTarget].alpha > 0.5f) setTarget(G.panels[swapTarget], swapPose);
                            swapTarget = cand;
                            if (cand >= 0) { swapPose = candPose; if (G.panels[cand].alpha > 0.5f) setTarget(G.panels[cand], dragOrig); }
                        }
                    }
                }
            }
            // Pin laser dot directly to the panel's actual grab bar so the pointer NEVER overshoots past the near OR far comfort limit!
            V3 grabWorld = add(P.pos, qrot(P.rot, mul(dragLocalU, P.scale)));
            if ((clampedFar && stickPush > 0.f) || (clampedNear && stickPush < 0.f)) {
                dragDist = len(sub(grabWorld, o));
                smTarget = grabWorld;
            } else if (clampedNear) {
                smTarget = grabWorld;
            }
            laser = {true, o, grabWorld, true, true, P.rot, 1.f};
        }
    }
    bool busy = dragPanel >= 0 || resizing;
    bool ptrTrig = dtActive ? gDtDown : (ah.trigger > 0.6f);
    {   // Metulas' own boundary: while it is drawn, the trigger belongs to the floor
        V3 gh; Q4 gq;
        guardRoom(t);
        const bool seen = locate(G.viewSpace, t, gh, gq);
        if (tickGuard(dt, seen ? gh : gHeadNow.p, seen, G.hands, G.activeHand, hitPanel >= 0 || stHit.i >= 0 || dragPanel >= 0 || resizing || dtActive || G.shell[S_WEBXR] > .5f, true)) ptrTrig = false;
    }
    if (G.mDirectTouch) {
        static bool lastDtMode = false;
        if (dtActive != lastDtMode) {
            lastDtMode = dtActive;
            G.env->CallVoidMethod(G.activity, G.mDirectTouch, (jboolean) dtActive);
            jniCheck();
        }
    }
    const int navFlags = (int) lroundf(G.shell[S_MOBILITY]);
    if ((navFlags & 1048576) && !busy) { laser.show = false; laser.dotAlpha = 0.f; }          // the choice of the stick takes the laser's place
    float sx = hx, sy = hy;
    const int ptrPanel = steamPointer(stHit, busy ? -1 : hitPanel, sx, sy);
    jint pr = G.shell[S_WEBXR] > 0.5f ? 0
            : G.env->CallIntMethod(G.activity, G.mPointer, ptrPanel, sx, sy,
                                   (jboolean) ptrTrig, (busy || dtActive) ? 0.f : ah.thumbY);
    jniCheck();
    int grabPanel = (pr >> 8) & 0xFF;
    if ((pr & 8) && grabPanel < NP && !resizing && dragPanel < 0 && !dtActive && ah.aimValid && ah.trigger > 0.4f) {
        Panel &P = G.panels[grabPanel];
        V3 o = ah.aimPos, d = qrot(ah.aimRot, v3(0, 0, -1));
        float dd, px, py;
        V3 hp;
        if (rayPanel(P, o, d, dd, px, py, hp)) {
            resizing = true;
            resizePanel = grabPanel;
            gResizeSide = (pr & 16) ? 1 : -1;
            float k = P.wm / P.wpx * P.scale, hw = P.uw * k * 0.5f, hh = P.uh * k * 0.5f;
            gResizeAnchor = add(P.pos, qrot(P.rot, v3(-gResizeSide * hw, hh, 0)));
            gResizeSettle = G.envTime + 0.8;
            resizeSentW = (int) P.uw;
            resizeSentH = (int) P.uh;
        }
    }
    // Start grabbing bottom fade bar / top bar with controller ray, hand ray pinch, OR Direct Touch fingertip!
    if ((pr & 4) && grabPanel < NP && dragPanel < 0 && (dtActive || (ah.aimValid && ah.trigger > 0.4f))) {
        Panel &P = G.panels[grabPanel];
        V3 hp = {};
        float dd = 0.f, px = 0.f, py = 0.f;
        bool gotHit = false;
        bool useHandDirect = false;
        int dragHandIdx = G.activeHand;
        if (dtActive && gDtHand >= 0 && gDtHand < 2) {
            hp = laser.b;
            dd = std::max(0.25f, len(sub(hp, mirHeadP)));
            gotHit = true;
            if (HT[gDtHand].active && !HT[gDtHand].fromController) {
                useHandDirect = true;
                dragHandIdx = gDtHand;
            }
        } else {
            V3 o = ah.aimPos, d = qrot(ah.aimRot, v3(0, 0, -1));
            gotHit = rayPanel(P, o, d, dd, px, py, hp);
        }
        if (gotHit) {
            dragPanel = grabPanel;
            gHandDragging = useHandDirect;
            gHandDragIdx = dragHandIdx;
            swapTarget = -1;
            smPanel = grabPanel;
            smTarget = useHandDirect ? HT[dragHandIdx].pinchPos : hp;
            dragOrig = {P.tpos, P.trot, P.tscale};
            dragDist = dd;
            dragLocal = qrot(qconj(P.rot), sub(hp, P.pos));
            dragLocalU = mul(dragLocal, 1.f / std::max(0.01f, P.scale));
            V3 headP; Q4 headQ;
            if (locate(G.viewSpace, t, headP, headQ)) {
                dragHeadDist = std::max(0.36f, len(sub(P.pos, headP)));
                dragStartScale = (grabPanel == P_DOCK ? gUiSc : P.scale);
                dragScaleRatio = dragStartScale / dragHeadDist;
            } else {
                dragHeadDist = std::max(0.45f, P.baseDist);
                dragStartScale = (grabPanel == P_DOCK ? gUiSc : P.scale);
                dragScaleRatio = 1.f / std::max(0.2f, P.baseDist);
            }
        }
    }
    // Start dragging whole v57 Near tablet when trigger/grip OR bare-hand pinch grabs ANYWHERE on the frosted white glass bezel!
    if (dragPanel < 0 && !resizing) {
        int bezHand = -1;
        V3 bezPt = laser.b;
        if (gBezelHovered && ah.aimValid && (ah.trigger > 0.6f || ah.squeeze > 0.6f)) {
            bezHand = -2; // controller ray
        } else if (isV57Ui() && G.shell[S_FULLVIEW] <= 0.5f) {
            V3 bCen; Q4 bRot; float bOutW, bOutH, bInHW, bInHH;
            if (computeTabletBezel(bCen, bRot, bOutW, bOutH, bInHW, bInHH)) {
                Q4 invB = qconj(bRot);
                for (int hi = 0; hi < 2; hi++) {
                    if (!HT[hi].active || HT[hi].fromController || !HT[hi].pinching) continue;
                    V3 pp = HT[hi].pinchPos;
                    V3 bl = qrot(invB, sub(pp, bCen));
                    float dxOut = fabsf(bl.x) - bOutW * 0.5f;
                    float dyOut = fabsf(bl.y) - bOutH * 0.5f;
                    float dxIn  = bInHW - fabsf(bl.x);
                    float dyIn  = bInHH - fabsf(bl.y);
                    bool inOuter = dxOut <= 0.035f && dyOut <= 0.035f;
                    bool inInner = dxIn > 0.008f && dyIn > 0.008f;
                    if (fabsf(bl.z) < 0.14f && inOuter && !inInner) {
                        bezHand = hi;
                        bezPt = pp;
                        break;
                    }
                }
            }
        }
        if (bezHand != -1) {
            Panel &P = G.panels[P_DOCK];
            dragPanel = P_DOCK;
            gBezelDragging = true;
            gHandDragging = (bezHand >= 0);
            gHandDragIdx = bezHand;
            swapTarget = -1;
            smPanel = P_DOCK;
            smTarget = bezPt;
            dragOrig = {P.tpos, P.trot, P.tscale};
            dragDist = std::max(0.32f, len(sub(bezPt, ah.aimPos)));
            dragLocal = qrot(qconj(P.rot), sub(bezPt, P.pos));
            dragLocalU = mul(dragLocal, 1.f / std::max(0.01f, P.scale));
            dragHeadDist = std::max(0.36f, len(sub(P.pos, mirHeadP)));
            dragStartScale = gUiSc;
            dragScaleRatio = gUiSc / dragHeadDist;
        }
    }
    if (dragPanel < 0) gBezelDragging = false;
    float hapticK = std::max(0.f, std::min(1.f, G.shell[S_HAPTIC]));
    if (focused && (pr & 1) && hapticK > 0.01f) haptic(G.activeHand, 0.15f * hapticK, 12000000);
    if (focused && (pr & 2) && hapticK > 0.01f) haptic(G.activeHand, 0.45f * hapticK, 25000000);

    // ---- v57 Free-Form Home Teleportation (thumbstick push OR downward hand-pinch arc anywhere in Home)
    gTpBlink = std::max(0.f, gTpBlink - dt / 0.18f);
    {
        bool canTp = isFreeTeleportOn() && envMode == 0 && envAlpha > 0.5f && G.shell[S_WEBXR] < 0.5f
                  && focused && dragPanel < 0 && !resizing && !gMirrorDragging && !dtActive && gGuard.mode <= GD_WATCH;
        int tpHand = -1;
        V3 tpO = {}, tpD = {};
        if (canTp) {
            for (int hi = 0; hi < 2; hi++) {
                const Hand &hh = G.hands[hi];
                if (!hh.aimValid) continue;
                bool stickPush = (hh.thumbY > 0.65f && fabsf(hh.thumbX) < 0.65f)
                              && !(hi == G.activeHand && (hitPanel >= 0 || stHit.i >= 0))
                              && !(navFlags & 1048576) && !(hi != G.activeHand && (navFlags & 524288));      // it walks through the menu
                V3 hd = qrot(hh.aimRot, v3(0, 0, -1));
                bool handPinchFloor = (HT[hi].active && !HT[hi].fromController && HT[hi].pinching
                                    && hitPanel < 0 && stHit.i < 0 && hitMirrorKind == 0 && hd.y < -0.22f);
                if (stickPush || handPinchFloor) {
                    tpHand = hi;
                    tpO = hh.aimPos;
                    tpD = hd;
                    break;
                }
            }
        }
        if (tpHand >= 0) {
            gTpAiming = true;
            gTpValid = false;
            gTpHitWall = false;
            gTpNormal = v3(0, 1, 0);
            V3 rawPts[52];
            int rawN = 0;
            // Adaptive speed reaches anywhere walkable in the environment (15–22m across open terraces!)
            float tpSpd = 8.8f + std::max(0.f, tpD.y) * 4.8f;
            V3 vel = mul(tpD, tpSpd);
            V3 cur = tpO;
            rawPts[rawN++] = cur;
            const float stepDt = 0.042f;
            bool ended = false;
            for (int s = 1; s < 50 && rawN < 52; s++) {
                V3 nxt = v3(cur.x + vel.x * stepDt, cur.y + vel.y * stepDt - 0.5f * 9.8f * stepDt * stepDt, cur.z + vel.z * stepDt);
                vel.y -= 9.8f * stepDt;
                V3 p0Env = add(cur, gHomeWalk), p1Env = add(nxt, gHomeWalk);
                // 1) Check real environment wall/barrier collision FIRST — turns RED & stops arc!
                float wt = 2.f; V3 whP = {}, whN = {0, 1, 0};
                bool hitW = gEnv.rayWall(p0Env, p1Env, wt, whP, whN);
                // 2) Check real environment walkable floor intersection (descending only)
                float ft = 2.f; V3 fhP = {}, fhN = {0, 1, 0};
                bool hitF = false;
                if (!gEnv.navFloors.empty()) {
                    if (p1Env.y <= p0Env.y + 0.02f) hitF = gEnv.rayFloor(p0Env, p1Env, ft, fhP, fhN);
                } else if (p1Env.y <= 0.0f && p0Env.y > 0.0f) {
                    ft = p0Env.y / std::max(1e-4f, p0Env.y - p1Env.y);
                    fhP = v3(p0Env.x + (p1Env.x - p0Env.x) * ft, 0.f, p0Env.z + (p1Env.z - p0Env.z) * ft);
                    fhN = v3(0, 1, 0);
                    hitF = (hypotf(fhP.x, fhP.z) <= std::min(gEnv.radius * 0.4f, 18.f));
                }
                if (hitW && (!hitF || wt < ft)) {
                    gTpDest = sub(whP, gHomeWalk);
                    gTpNormal = whN;
                    gTpHitWall = true;
                    gTpValid = false;
                    rawPts[rawN++] = gTpDest;
                    ended = true;
                    break;
                }
                if (hitF) {
                    gTpDest = sub(fhP, gHomeWalk);
                    gTpDestEnvY = fhP.y;
                    gTpNormal = fhN;
                    float distFromOrigin = hypotf(fhP.x, fhP.z);
                    bool safeElev = (fabsf(fhP.y - gHomeWalk.y) <= 2.2f);
                    gTpValid = safeElev && distFromOrigin <= 28.f;
                    rawPts[rawN++] = gTpDest;
                    ended = true;
                    break;
                }
                if (p1Env.y < -2.2f) {
                    // Aimed past the edge of the environment into open void — turn RED & block teleport!
                    gTpDest = nxt;
                    gTpNormal = v3(0, 1, 0);
                    gTpValid = false;
                    rawPts[rawN++] = gTpDest;
                    ended = true;
                    break;
                }
                cur = nxt;
                rawPts[rawN++] = cur;
            }
            if (!ended && rawN > 0) {
                gTpDest = rawPts[rawN - 1];
                gTpNormal = v3(0, 1, 0);
                gTpValid = false;
            }
            // Resample trajectory into 28 uniform arc-length segments so the ribbon & flow NEVER stretch!
            float cumS[52] = {0.f};
            for (int i = 1; i < rawN; i++) cumS[i] = cumS[i - 1] + len(sub(rawPts[i], rawPts[i - 1]));
            float totalS = rawN > 1 ? cumS[rawN - 1] : 0.f;
            if (rawN >= 2 && totalS > 0.05f) {
                const int RS = 28;
                gTpArcN = RS;
                int j = 0;
                for (int i = 0; i < RS; i++) {
                    float targetS = totalS * (float) i / (float) (RS - 1);
                    while (j + 1 < rawN - 1 && cumS[j + 1] < targetS) j++;
                    float segL = std::max(1e-5f, cumS[j + 1] - cumS[j]);
                    float frac = std::max(0.f, std::min(1.f, (targetS - cumS[j]) / segL));
                    gTpArc[i] = add(rawPts[j], mul(sub(rawPts[j + 1], rawPts[j]), frac));
                    gTpArcS[i] = targetS;
                }
            } else {
                gTpArcN = 0;
            }
        } else if (gTpAiming) {
            if (gTpValid && canTp) {
                float nwX = gHomeWalk.x + (gTpDest.x - mirHeadP.x);
                float nwZ = gHomeWalk.z + (gTpDest.z - mirHeadP.z);
                float nwY = std::max(-2.0f, std::min(3.5f, gTpDestEnvY));
                gHomeWalk = v3(nwX, nwY, nwZ);
                gTpBlink = 1.0f;
                if (G.mMirrorClick) { G.env->CallVoidMethod(G.activity, G.mMirrorClick, (jint) 4); jniCheck(); }
                if (hapticK > 0.01f) haptic(G.activeHand, 0.28f * hapticK, 18000000);
            }
            gTpAiming = false;
            gTpValid = false;
            gTpHitWall = false;
            gTpArcN = 0;
        }
    }

    {
        float k = 1 - expf(-dt * 12);
        for (int i = 0; i < NP; i++) {
            if (i == dragPanel || (i == resizePanel && G.envTime < gResizeSettle)) continue;
            Panel &Pn = G.panels[i];
            Pn.pos = add(Pn.pos, mul(sub(Pn.tpos, Pn.pos), k));
            Pn.rot = qnlerp(Pn.rot, Pn.trot, k);
            Pn.scale += (Pn.tscale - Pn.scale) * k;
        }
    }
    if (G.shell[S_WEBXR] < 0.5f) uploadPanels();

    // ---- render
    XrCompositionLayerProjectionView pv[2] = {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
    XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    XrCompositionLayerPassthroughFB ptl{XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB};
    std::vector<XrCompositionLayerBaseHeader *> layers;
    if (fs.shouldRender) {
        XrViewLocateInfo vli{XR_TYPE_VIEW_LOCATE_INFO};
        vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        vli.displayTime = t;
        vli.space = G.appSpace;
        XrViewState vs{XR_TYPE_VIEW_STATE};
        XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
        uint32_t nv = 0;
        XrResult lvRes = xrLocateViews(G.session, &vli, &vs, 2, &nv, views);
        bool viewsOk = XR_SUCCEEDED(lvRes) && nv >= 2 && (vs.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT);
        static XrView lastViews[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
        static bool haveLastViews = false;
        if (viewsOk) {
            lastViews[0] = views[0];
            lastViews[1] = views[1];
            haveLastViews = true;
        } else if (haveLastViews) {
            views[0] = lastViews[0];
            views[1] = lastViews[1];
            viewsOk = true;
        } else {
            // Fallback synthetic stereo poses so first/woken frames NEVER submit 0 layers (solid black!)
            for (int e = 0; e < 2; e++) {
                views[e] = {XR_TYPE_VIEW};
                views[e].pose.orientation = {0, 0, 0, 1};
                views[e].pose.position = {e == 0 ? -0.032f : 0.032f, 1.55f, 0.f};
                views[e].fov = {-0.78f, 0.78f, 0.78f, -0.78f};
            }
            viewsOk = true;
        }
        gHeadNow.p = v3((views[0].pose.position.x + views[1].pose.position.x) * .5f, (views[0].pose.position.y + views[1].pose.position.y) * .5f, (views[0].pose.position.z + views[1].pose.position.z) * .5f);
        gHeadNow.q = {views[0].pose.orientation.x, views[0].pose.orientation.y, views[0].pose.orientation.z, views[0].pose.orientation.w};
        bool stillGrid;
        {
            std::lock_guard<std::mutex> lk(gStill.mx);
            stillGrid = gStill.grid;
            static int eyesAge = 0;                         // just after the start the headset still says 65 mm, whatever the lenses are set to
            if (stillGrid || !gStill.eyesOk || (!gStill.on && !gStill.fresh && ++eyesAge % 24 == 0)) {              // the eyes as they sit in the headset
                XrViewLocateInfo own = vli; own.space = G.viewSpace;
                XrViewState os{XR_TYPE_VIEW_STATE}; XrView ov[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}}; uint32_t on = 0;
                if (XR_SUCCEEDED(xrLocateViews(G.session, &own, &os, 2, &on, ov)) && on >= 2 && (os.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT)) {
                    for (int e = 0; e < 2; e++) {
                        const XrFovf &f = ov[e].fov; const XrPosef &o = ov[e].pose;
                        const float v[11] = {tanf(f.angleLeft), tanf(f.angleRight), tanf(f.angleUp), tanf(f.angleDown), o.orientation.x, o.orientation.y, o.orientation.z, o.orientation.w, o.position.x, o.position.y, o.position.z};
                        memcpy(gStill.eyes[e], v, sizeof v);
                    }
                    gStill.eyesOk = true;
                }
            }
        }
        tickStill(qmul(gHeadNow.q, qconj({gStill.eyes[0][4], gStill.eyes[0][5], gStill.eyes[0][6], gStill.eyes[0][7]})), gStill.eyesOk && (vs.viewStateFlags & XR_VIEW_STATE_ORIENTATION_TRACKED_BIT), (int64_t) vli.displayTime, dt);
        tickGpuLayer();
        int webXrPanel = (int) G.shell[S_WEBXR] - 1;
        bool webXrOn = webXrPanel >= 0 && webXrPanel < NP && G.xrExtTex != 0;
        float hOfs = G.shell[S_HEIGHT];
        float xrTexMat[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
        if (webXrOn && viewsOk && G.mWebXrTick && G.xrPoseArr && G.xrMatArr) {
            int seq = ++G.xrPoseSeq;
            G.xrHist[seq & 127][0] = views[0];
            G.xrHist[seq & 127][1] = views[1];
            float xp[73] = {};
            int k = 0;
            for (int e = 0; e < 2; e++) {
                xp[k++] = views[e].pose.position.x; xp[k++] = views[e].pose.position.y + hOfs; xp[k++] = views[e].pose.position.z;
                xp[k++] = views[e].pose.orientation.x; xp[k++] = views[e].pose.orientation.y; xp[k++] = views[e].pose.orientation.z; xp[k++] = views[e].pose.orientation.w;
                xp[k++] = views[e].fov.angleLeft; xp[k++] = views[e].fov.angleRight; xp[k++] = views[e].fov.angleUp; xp[k++] = views[e].fov.angleDown;
            }
            xp[k++] = 0.5f * (views[0].pose.position.x + views[1].pose.position.x);
            xp[k++] = 0.5f * (views[0].pose.position.y + views[1].pose.position.y) + hOfs;
            xp[k++] = 0.5f * (views[0].pose.position.z + views[1].pose.position.z);
            xp[k++] = views[0].pose.orientation.x; xp[k++] = views[0].pose.orientation.y;
            xp[k++] = views[0].pose.orientation.z; xp[k++] = views[0].pose.orientation.w;
            for (int h = 0; h < 2; h++) {
                const Hand &H = G.hands[h];
                bool valid = H.ctrlAimValid || H.aimValid || H.gripValid;
                V3 ap = H.ctrlAimValid ? H.ctrlAimPos : H.aimPos;
                Q4 aq = H.ctrlAimValid ? H.ctrlAimRot : H.aimRot;
                V3 gp = H.gripValid ? H.gripPos : ap;
                Q4 gq = H.gripValid ? H.gripRot : aq;
                xp[k++] = valid ? 1.f : 0.f;
                xp[k++] = ap.x; xp[k++] = ap.y + hOfs; xp[k++] = ap.z;
                xp[k++] = aq.x; xp[k++] = aq.y; xp[k++] = aq.z; xp[k++] = aq.w;
                xp[k++] = gp.x; xp[k++] = gp.y + hOfs; xp[k++] = gp.z;
                xp[k++] = gq.x; xp[k++] = gq.y; xp[k++] = gq.z; xp[k++] = gq.w;
                xp[k++] = H.trigger; xp[k++] = H.squeeze; xp[k++] = H.thumbX; xp[k++] = H.thumbY;
                xp[k++] = H.press[1]; xp[k++] = H.press[2]; xp[k++] = H.press[4];
            }
            G.env->SetFloatArrayRegion(G.xrPoseArr, 0, 73, xp);
            int gotNewFrame = G.env->CallIntMethod(G.activity, G.mWebXrTick, (jint) seq, G.xrPoseArr, G.xrMatArr);
            jniCheck();
            G.env->GetFloatArrayRegion(G.xrMatArr, 0, 16, xrTexMat);
            if (gotNewFrame > 0 && G.xrTagFbo != 0) {
                glBindFramebuffer(GL_FRAMEBUFFER, G.xrTagFbo);
                glViewport(0, 0, 1, 1);
                glDisable(GL_DEPTH_TEST);
                glDisable(GL_BLEND);
                glUseProgram(progXr);
                glUniformMatrix4fv(uXrMat, 1, GL_FALSE, xrTexMat);
                glUniform4f(uXrUvBox, 2.0f / 2048.0f, 2.0f / 1024.0f, 0.0f, 0.0f);
                glUniform1i(uXrTex, 0);
                glUniform1i(uXrLin, 0);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_EXTERNAL_OES, G.xrExtTex);
                glBindVertexArray(quadVao);
                glDrawArrays(GL_TRIANGLES, 0, 6);
                glBindVertexArray(0);
                uint8_t px[4] = {};
                glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
                glBindFramebuffer(GL_FRAMEBUFFER, 0);
                if (abs((int) px[2] - 200) <= 12) {
                    int tag14 = ((px[0] >> 1) & 0x7F) | (((px[1] >> 1) & 0x7F) << 7);
                    for (int back = 0; back < 120 && seq - back > 0; back++) {
                        int cand = seq - back;
                        if ((cand & 0x3FFF) == tag14) { G.xrExactSeq = cand; break; }
                    }
                }
            }
        } else if (!webXrOn) {
            G.xrExactSeq = 0;
        }
        bool pt = envMode == 2 && G.ptRunning;
        const int voidRoom = lroundf(G.shell[S_VOID]);
        float handsAlpha = voidRoom ? 1.f : std::min(1.f, std::max(envAlpha, pt ? 1.f : 0.f) * 1.5f);
        static float gPtHandAlpha[2] = {0.f, 0.f};
        if (pt && viewsOk && G.shell[S_HANDS] > 0.5f) {
            V3 eyeMid = {0.5f * (views[0].pose.position.x + views[1].pose.position.x),
                         0.5f * (views[0].pose.position.y + views[1].pose.position.y) + hOfs,
                         0.5f * (views[0].pose.position.z + views[1].pose.position.z)};
            auto pointOverMenu = [&](V3 ptW) -> bool {
                V3 toH = sub(ptW, eyeMid);
                float hDist = len(toH);
                if (hDist < 0.05f || hDist > 2.2f) return false;
                V3 dir = mul(toH, 1.f / hDist);
                for (int pid : {P_MAIN, P_LEFT, P_RIGHT, P_DOCK, P_KEY}) {
                    const Panel &P = G.panels[pid];
                    if (P.alpha < 0.25f) continue;
                    Q4 inv = qconj(P.rot);
                    V3 lo = qrot(inv, sub(eyeMid, P.pos)), ld = qrot(inv, dir);
                    if (ld.z >= -1e-4f) continue;
                    float tt = -lo.z / ld.z;
                    if (tt <= 0.05f || hDist > tt + 0.14f) continue;
                    float uw = P.uw > 0 ? P.uw : P.wpx, uh = P.uh > 0 ? P.uh : P.hpx;
                    float hw = P.wm * (uw / P.wpx) * P.scale * 0.5f + 0.055f;
                    float hh = P.hm * (uh / P.hpx) * P.scale * 0.5f + 0.055f;
                    float lx = lo.x + ld.x * tt, ly = lo.y + ld.y * tt;
                    if (fabsf(lx) <= hw && fabsf(ly) <= hh) return true;
                }
                return false;
            };
            const int probeJoints[4] = {XR_HAND_JOINT_PALM_EXT, XR_HAND_JOINT_WRIST_EXT,
                                        XR_HAND_JOINT_INDEX_TIP_EXT, XR_HAND_JOINT_MIDDLE_PROXIMAL_EXT};
            for (int h = 0; h < 2; h++) {
                bool over = false;
                if (HT[h].active && !HT[h].fromController) {
                    for (int ji : probeJoints) {
                        if (pointOverMenu(HT[h].jointPos[ji])) { over = true; break; }
                    }
                }
                float tgt = over ? 1.f : 0.f;
                gPtHandAlpha[h] += (tgt - gPtHandAlpha[h]) * (1.f - expf(-dt * 12.f));
            }
        } else {
            gPtHandAlpha[0] = gPtHandAlpha[1] = 0.f;
        }
        float envDraw = (!webXrOn && envMode == 0) ? envAlpha * gEnvFade : 0;
        if (envDraw > 0.001f) gEnv.animate(G.envTime);
        if (gEnvCur == 11) tickFrameEnv(dt);
        float shTgt = G.shell[S_STORE_HERO] > 0.5f ? 1.f : 0.f;
        gStoreHeroAlpha += (shTgt - gStoreHeroAlpha) * (1.f - expf(-dt * 10.f));
        float farZ = std::max(600.f, std::min(80000.f, gEnv.radius * 1.2f));
        float eeRaw = G.shell[S_EE_STATE];
        bool ee2On = (eeRaw >= 9.5f);
        int eeState = ee2On ? 0 : (int) floorf(eeRaw);
        static int prevEeState = 0;
        static bool prevEe2 = false;
        bool avBodyOn = ((int) lroundf(G.shell[S_AV_MORPH3]) & 16) != 0;
        if (viewsOk && eeState <= 0 && !ee2On) maybeRenderAvatarPortrait();
        if (viewsOk && ee2On) {
            if (!gEntity01Tried) { gEntity01Tried = true; gEntity01.load("entity01", 256); }
            if (!prevEe2) {
                V3 hpMid = {0.5f * (views[0].pose.position.x + views[1].pose.position.x),
                            0.5f * (views[0].pose.position.y + views[1].pose.position.y) + hOfs,
                            0.5f * (views[0].pose.position.z + views[1].pose.position.z)};
                Q4 hqMid = {views[0].pose.orientation.x, views[0].pose.orientation.y,
                            views[0].pose.orientation.z, views[0].pose.orientation.w};
                V3 f = qrot(hqMid, v3(0, 0, -1));
                V3 fh = v3(f.x, 0.f, f.z);
                if (len(fh) < 1e-3f) fh = v3(0, 0, -1); else fh = norm(fh);
                gEntity01Pos = v3(hpMid.x, 0.f, hpMid.z);
                gEntity01Yaw = atan2f(-fh.x, -fh.z);
            }
            if (gEntity01.loaded) {
                double tAnim = std::max(0.0, std::min(18.44, (double) (eeRaw - 10.0f)));
                gEntity01.animate(tAnim);
            }
        } else if (viewsOk && eeState > 0) {
            V3 hpMid = {0.5f * (views[0].pose.position.x + views[1].pose.position.x),
                        0.5f * (views[0].pose.position.y + views[1].pose.position.y) + hOfs,
                        0.5f * (views[0].pose.position.z + views[1].pose.position.z)};
            Q4 hqMid = {views[0].pose.orientation.x, views[0].pose.orientation.y,
                        views[0].pose.orientation.z, views[0].pose.orientation.w};
            gMetaAv.load(29);
            gMetaAv.updateCreepyEntityPose(hpMid, hqMid, dt, eeState, prevEeState == 0);
        } else if (viewsOk && focused && (mirrorMode > 0 || (avBodyOn && mirrorModeAv > 0)) && (envDraw > 0.001f || mirrorMode == 2)) {
            V3 hpMid = {0.5f * (views[0].pose.position.x + views[1].pose.position.x),
                        0.5f * (views[0].pose.position.y + views[1].pose.position.y),
                        0.5f * (views[0].pose.position.z + views[1].pose.position.z)};
            Q4 hqMid = {views[0].pose.orientation.x, views[0].pose.orientation.y,
                        views[0].pose.orientation.z, views[0].pose.orientation.w};
            int avId = std::max(0, std::min(31, (int) lroundf(G.shell[S_AV_SKIN])));
            gMetaAv.load(avId);
            gMetaAv.updateBodyPose(hpMid, hqMid, dt, G.envTime);
            if (mirrorMode > 0) renderMirrorFbo(hpMid, hqMid, dt, envDraw, farZ);
        }
        prevEeState = eeState;
        prevEe2 = ee2On;
        if (viewsOk && G.shell[S_BOOT] > 0.001f) {
            // Rigid zero-swim head-locking for boot / SteamVR loading logo straight from live stereo views
            V3 epMid = {0.5f * (views[0].pose.position.x + views[1].pose.position.x),
                        0.5f * (views[0].pose.position.y + views[1].pose.position.y) + hOfs,
                        0.5f * (views[0].pose.position.z + views[1].pose.position.z)};
            Q4 hqMid = {views[0].pose.orientation.x, views[0].pose.orientation.y,
                        views[0].pose.orientation.z, views[0].pose.orientation.w};
            Home hb = {add(epMid, qrot(hqMid, v3(0, 0, -2.0f))), hqMid, 1.0f};
            setPose(G.panels[P_BOOT], hb);
            setTarget(G.panels[P_BOOT], hb);
            G.bootPlaced = true;
        }
        // World scale eases to its new value and grows / shrinks around where the viewer stands, so nothing jumps
        static float worldScale = 1.f, wsShiftX = 0.f, wsShiftZ = 0.f;
        float wsWant = (G.shell[S_WORLD_SCALE] > 0.05f) ? std::max(0.1f, std::min(10.0f, G.shell[S_WORLD_SCALE])) : 1.0f;
        if (viewsOk && worldScale != wsWant) {
            float was = 1.f / worldScale;
            worldScale = fabsf(wsWant - worldScale) < 0.002f ? wsWant : worldScale + (wsWant - worldScale) * (1.f - expf(-9.f * dt));
            float hx = 0.5f * (views[0].pose.position.x + views[1].pose.position.x), hz = 0.5f * (views[0].pose.position.z + views[1].pose.position.z);
            wsShiftX += hx * (was - 1.f / worldScale);
            wsShiftZ += hz * (was - 1.f / worldScale);
            if (worldScale == 1.f) wsShiftX = wsShiftZ = 0.f;
        }
        float invWorldScale = 1.0f / worldScale;
        int fovMode = (((int) lroundf(G.shell[S_VIDEO_FLAGS])) >> 6) & 3; // 1 = narrower view, world stays put (what SteamVR does)
        float fovScale = (G.shell[S_FOV_SCALE] > 0.1f)
                ? std::max(0.50f, std::min(fovMode == 1 ? 1.00f : 1.50f, G.shell[S_FOV_SCALE]))
                : 1.0f;
        float fovAx0 = 0.85f, fovAy0 = 0.85f, fovKx = 0.f, fovPx = 1.65f, fovKy = 0.f, fovPy = 2.0f, fovC = 0.f;
        bool wantHomeFovWarp = !webXrOn && (fovMode == 2) && fabsf(fovScale - 1.0f) > 0.005f;
        if (wantHomeFovWarp) {
            fovAx0 = std::max({fabsf(views[0].fov.angleLeft), fabsf(views[0].fov.angleRight),
                               fabsf(views[1].fov.angleLeft), fabsf(views[1].fov.angleRight), 0.1f});
            fovAy0 = std::max({fabsf(views[0].fov.angleUp),   fabsf(views[0].fov.angleDown),
                               fabsf(views[1].fov.angleUp),   fabsf(views[1].fov.angleDown),  0.1f});
            // Smooth Panini-style spread: gentle horizontal curve (p=1.65) + straighter verticals (p=2.0)
            fovC = homeFovMiddle(fovAx0, fovScale);
            computeHomeFovAxis(fovAx0, fovScale, 1.65f, fovC, fovKx, fovPx);
            computeHomeFovAxis(fovAy0, fovScale, 2.00f, fovC, fovKy, fovPy);
        }
        float resScale = (G.shell[S_RES_SCALE] > 0.1f) ? std::max(0.20f, std::min(2.00f, G.shell[S_RES_SCALE])) : 1.0f;
        float resLin = sqrtf(resScale);
        // Apply SteamVR Video Flags: Motion Smoothing & Legacy Reprojection GPU/CPU perf pacing + dynamic >100% supersampling swapchain rebuild!
        {
            int vf = (int) lroundf(G.shell[S_VIDEO_FLAGS]);
            if (vf != G.appliedVideoFlags && G.xrSetPerfLevel && G.session != XR_NULL_HANDLE) {
                G.appliedVideoFlags = vf;
                bool motionSmooth = (vf & 8) != 0;
                bool legacyReproj = (vf & 16) != 0;
                XrPerfSettingsLevelEXT gpuLv = legacyReproj ? XR_PERF_SETTINGS_LEVEL_SUSTAINED_LOW_EXT
                        : (motionSmooth ? XR_PERF_SETTINGS_LEVEL_BOOST_EXT : XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT);
                XrPerfSettingsLevelEXT cpuLv = legacyReproj ? XR_PERF_SETTINGS_LEVEL_SUSTAINED_LOW_EXT
                        : XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT;
                G.xrSetPerfLevel(G.session, XR_PERF_SETTINGS_DOMAIN_GPU_EXT, gpuLv);
                G.xrSetPerfLevel(G.session, XR_PERF_SETTINGS_DOMAIN_CPU_EXT, cpuLv);
            }
            if ((vf & 16) != 0) {
                // Legacy Reprojection Mode: emulate classic half-rate reprojection cadence (~half refresh interval)
                static double lastLegMs = 0.0;
                double nowMs = upMs();
                double halfMs = 2000.0 / std::max(60.f, G.liveRefreshHz);
                if (lastLegMs > 0.0 && (nowMs - lastLegMs) < halfMs - 1.5) {
                    usleep((useconds_t) std::min(18000.0, (halfMs - (nowMs - lastLegMs)) * 1000.0));
                }
                lastLegMs = upMs();
            }
            if (G.baseEyeW >= 640 && G.baseEyeH >= 640) {
                float wantSwapLin = (resLin > 1.03f) ? std::min(1.42f, resLin) : 1.0f;
                if (fabsf(wantSwapLin - G.targetSwapResLin) > 0.04f) {
                    G.targetSwapResLin = wantSwapLin;
                    G.resRebuildDue = upMs() + 350.0;
                }
                if (G.resRebuildDue > 0.0 && upMs() >= G.resRebuildDue) {
                    G.resRebuildDue = 0.0;
                    uint32_t mw = G.viewCfg[0].maxImageRectWidth ? G.viewCfg[0].maxImageRectWidth : 4096u;
                    uint32_t mh = G.viewCfg[0].maxImageRectHeight ? G.viewCfg[0].maxImageRectHeight : 4096u;
                    uint32_t capW = std::min<uint32_t>(mw, 2560u);
                    uint32_t capH = std::min<uint32_t>(mh, 2688u);
                    uint32_t nw = std::max<uint32_t>(640u, std::min<uint32_t>(capW, (uint32_t) lroundf(G.baseEyeW * G.targetSwapResLin)) & ~15u);
                    uint32_t nh = std::max<uint32_t>(640u, std::min<uint32_t>(capH, (uint32_t) lroundf(G.baseEyeH * G.targetSwapResLin)) & ~15u);
                    if (nw != G.eyes[0].w || nh != G.eyes[0].h) {
                        for (int ee = 0; ee < 2; ee++) { G.eyes[ee].w = nw; G.eyes[ee].h = nh; }
                        G.needSwapchainRebuild = true;
                        LOGI("SteamVR Res Multiplier %.0f%% -> eye swapchain %ux%u", resScale * 100.f, nw, nh);
                    }
                }
            }
        }
        bool eyesOk = viewsOk;
        for (int e = 0; e < 2 && eyesOk; e++) {
            auto &eye = G.eyes[e];
            uint32_t idx = 0;
            XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
            if (eye.swapchain == XR_NULL_HANDLE || XR_FAILED(xrAcquireSwapchainImage(eye.swapchain, &ai, &idx)) || idx >= eye.images.size()) {
                G.needSwapchainRebuild = true;
                eyesOk = false;
                break;
            }
            XrSwapchainImageWaitInfo wi2{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
            wi2.timeout = 100000000LL; // 100ms finite timeout prevents infinite render-thread hang during task switches
            if (XR_FAILED(xrWaitSwapchainImage(eye.swapchain, &wi2))) {
                XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                xrReleaseSwapchainImage(eye.swapchain, &ri);
                eyesOk = false;
                break;
            }
            GLuint tex = eye.images[idx].image;
            uint32_t refW = G.baseEyeW > 0 ? G.baseEyeW : eye.w;
            uint32_t refH = G.baseEyeH > 0 ? G.baseEyeH : eye.h;
            int rw = (resLin < 0.99f) ? std::max(256, std::min((int) eye.w, ((int) lroundf(refW * resLin)) & ~3)) : (int) eye.w;
            int rh = (resLin < 0.99f) ? std::max(256, std::min((int) eye.h, ((int) lroundf(refH * resLin)) & ~3)) : (int) eye.h;
            bool doWarpEye = wantHomeFovWarp && ensureHomeFovWarp(e, (int) eye.w, (int) eye.h);
            glBindFramebuffer(GL_FRAMEBUFFER, doWarpEye ? gHomeFov.fbo[e] : fboFor(e, tex));
            glViewport(0, 0, rw, rh);
            glDisable(GL_SCISSOR_TEST);
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            glEnable(GL_DEPTH_TEST);
            glDepthFunc(GL_LEQUAL);
            glDepthMask(GL_TRUE);
            glDisable(GL_CULL_FACE);
            glDisable(GL_BLEND);
            if (pt) glClearColor(0, 0, 0, 0);
            else if (G.shell[S_BOOT] > 0.001f && envDraw <= 0.001f) glClearColor(0, 0, 0, 1);
            else if (envMode == 1 || envMode == 2) glClearColor(0.025f * envAlpha, 0.028f * envAlpha, 0.034f * envAlpha, 1);
            else glClearColor(0, 0, 0, 1);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

            if (webXrOn && pt) {                                                // left the boundary in a 3D web page: the cameras and the way back
                drawGuard(mmul(projFov(views[e].fov.angleLeft, views[e].fov.angleRight, views[e].fov.angleUp, views[e].fov.angleDown, 0.05f, farZ),
                               viewFromPose(v3(views[e].pose.position.x, views[e].pose.position.y + hOfs, views[e].pose.position.z),
                                            {views[e].pose.orientation.x, views[e].pose.orientation.y, views[e].pose.orientation.z, views[e].pose.orientation.w})), hOfs, true);
            } else if (webXrOn) {
                glDisable(GL_DEPTH_TEST);
                glDisable(GL_BLEND);
                glUseProgram(progXr);
                glUniformMatrix4fv(uXrMat, 1, GL_FALSE, xrTexMat);
                glUniform4f(uXrUvBox, e == 0 ? 0.f : 0.5f, 0.f, 0.5f, 1.f);
                glUniform1i(uXrTex, 0);
                glUniform1i(uXrLin, G.srgb ? 1 : 0);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_EXTERNAL_OES, G.xrExtTex);
                glBindVertexArray(quadVao);
                glDrawArrays(GL_TRIANGLES, 0, 6);
                glBindVertexArray(0);
                glBindTexture(GL_TEXTURE_EXTERNAL_OES, 0);
                {   // the page's picture is shown from where the head was when it was made; the wall has to go along with that
                    const bool atw = G.xrExactSeq > 0 && (G.xrPoseSeq - G.xrExactSeq) >= 0 && (G.xrPoseSeq - G.xrExactSeq) < 120;
                    const XrView &w = atw ? G.xrHist[G.xrExactSeq & 127][e] : views[e];
                    drawGuard(mmul(projFov(w.fov.angleLeft, w.fov.angleRight, w.fov.angleUp, w.fov.angleDown, 0.05f, farZ),
                                   viewFromPose(v3(w.pose.position.x, w.pose.position.y + hOfs, w.pose.position.z), {w.pose.orientation.x, w.pose.orientation.y, w.pose.orientation.z, w.pose.orientation.w})), hOfs, true);
                }
                glEnable(GL_DEPTH_TEST);
            } else {
                XrPosef pose = views[e].pose;
                V3 ep = {pose.position.x, pose.position.y + hOfs, pose.position.z};
                bool wsOn = fabsf(worldScale - 1.0f) > 0.0005f;
                V3 epW = wsOn
                        ? v3(pose.position.x * invWorldScale + wsShiftX, pose.position.y * invWorldScale + hOfs, pose.position.z * invWorldScale + wsShiftZ)
                        : ep;
                Q4 eq = {pose.orientation.x, pose.orientation.y, pose.orientation.z, pose.orientation.w};
                float fL = views[e].fov.angleLeft, fR = views[e].fov.angleRight, fU = views[e].fov.angleUp, fD = views[e].fov.angleDown;
                if (fabsf(fR - fL) < 0.01f || fabsf(fU - fD) < 0.01f) { fL = -0.82f; fR = 0.82f; fU = 0.82f; fD = -0.82f; }
                float realL = fL, realR = fR, realU = fU, realD = fD;
                if (doWarpEye) {
                    fL = evalHomeFovAngle(realL, fovAx0, fovKx, fovPx, fovC);
                    fR = evalHomeFovAngle(realR, fovAx0, fovKx, fovPx, fovC);
                    fU = evalHomeFovAngle(realU, fovAy0, fovKy, fovPy, fovC);
                    fD = evalHomeFovAngle(realD, fovAy0, fovKy, fovPy, fovC);
                } else if (fabsf(fovScale - 1.0f) > 0.005f) {
                    // Mode 0 (Game Wide FOV): rectilinear wider/narrower camera frustum, full lenses (zero corner stretch!)
                    // Mode 1 (Real SteamVR Crop): rectilinear cropped frustum submitted matching to compositor (black border + sharper center!)
                    fL = scaleRectilinearFov(realL, fovScale);
                    fR = scaleRectilinearFov(realR, fovScale);
                    fU = scaleRectilinearFov(realU, fovScale);
                    fD = scaleRectilinearFov(realD, fovScale);
                }
                M4 proj = projFov(fL, fR, fU, fD, 0.05f, farZ);
                M4 vp = mmul(proj, viewFromPose(ep, eq));
                // The world gets its own near plane (depth is cleared before the menu is drawn): 10 cm of real space keeps
                // far surfaces from fighting over the same depth, which is what shimmered at other scales
                M4 vpW = mmul(projFov(fL, fR, fU, fD, std::max(0.04f, 0.10f * invWorldScale), farZ * std::max(1.f, invWorldScale)), viewFromPose(epW, eq));

                if (envDraw > 0.001f) {
                    if (curSkyIdx > 0) drawCustomSkybox(vpW, epW, curSkyIdx, envDraw, G.envTime);
                    M4 vpEnv = (len(gHomeWalk) > 1e-4f)
                            ? mmul(vpW, trs(mul(gHomeWalk, -1.f), {0, 0, 0, 1}, v3(1, 1, 1))) : vpW;
                    int envSt = (gEnvCur == 8) ? 1 : (gEnvCur == 7) ? 2 : (gEnvCur == 11) ? 3 : 0;
                    if (!(gEnvCur == 11 && drawFrameEnv(vpW, epW, envDraw)))
                        gEnv.draw(vpEnv, envDraw, curSkyIdx > 0, epW, envSt);
                    if (gTpAiming) drawTeleportArc(vpW, epW);
                    if (ee2On && gEntity01.loaded) {
                        M4 vpEnt = mmul(vpW, trs(gEntity01Pos, qaxis(v3(0, 1, 0), gEntity01Yaw), v3(1, 1, 1)));
                        gEntity01.draw(vpEnt, envDraw, false, epW, 4);
                    } else if (eeState > 0 && gMetaAv.vao != 0) {
                        drawMetaAvatarMesh(vpW, epW, false);
                    }
                    if (mirrorMode > 0) {
                        drawHomeMirror(vpW, envDraw);
                    }
                } else if (mirrorMode == 2) {
                    drawHomeMirror(vpW, 1.f);
                }
                // Always composite the menu, windows, dock, call pill, controllers, hands & laser OVER the environment
                // so the UI never clips through walls, tables, floors, or props (matching real Quest OS overlay compositing).
                if (envDraw > 0.001f || mirrorMode == 2) {
                    glDepthMask(GL_TRUE);
                    glClear(GL_DEPTH_BUFFER_BIT);
                }
                if (envMode == 1) drawStill(e, views[e], 0.8f);              // a game that waits behind the menu
                drawGuard(vp, hOfs, false);
                if (handsAlpha > 0.01f) {
                    drawControllers(vp, ep, handsAlpha);
                }
                // where a dragged window will land: drawn before the windows, so any window passing through it simply
                // covers it (no hard edge where they meet)
                if (dragPanel == P_MAIN || dragPanel == P_LEFT || dragPanel == P_RIGHT) {
                    const Panel &D = G.panels[dragPanel];
                    float k = D.wm / D.wpx, wM = (D.uw > 0 ? D.uw : D.wpx) * k, hM = (D.uh > 0 ? D.uh : D.hpx) * k;
                    if (swapTarget >= 0) drawPlaceholder(vp, swapPose, wM * swapPose.scale, hM * swapPose.scale);
                    else if (len(sub(D.pos, gHome[dragPanel].pos)) < 0.16f * gHome[dragPanel].scale)
                        drawPlaceholder(vp, gHome[dragPanel], wM * gHome[dragPanel].scale, hM * gHome[dragPanel].scale);
                }
                drawTabletBezel(vp, 1.f, gBezelHovered || gBezelDragging);
                drawPanels(vp, ep);
                if (handsAlpha > 0.01f && voidRoom < 2) {
                    bool avBodyOn = ((int) lroundf(G.shell[S_AV_MORPH3]) & 16) != 0;
                    if (avBodyOn && mirrorModeAv > 0 && gMetaAv.vao != 0) {
                        drawMetaAvatarMesh(vp, ep, true);
                    } else {
                        // In Passthrough, tracked hands stay invisible in empty space, and smoothly fade in when put in front of any open menu!
                        if (!pt) {
                            drawHands(vp, ep, handsAlpha, 0.f, G.shell[S_HANDS] > 0.5f);
                            float tearAlphas[2] = {gDtHand == 0 ? 0.f : handsAlpha, gDtHand == 1 ? 0.f : handsAlpha};
                            drawHandTeardrops(vp, ep, tearAlphas, G.shell[S_HANDS] > 0.5f);
                        } else {
                            float ptMask = ptHandOutlineOn() ? 1.f : 0.f;
                            float ptAlphas[2] = {handsAlpha * gPtHandAlpha[0] * ptMask, handsAlpha * gPtHandAlpha[1] * ptMask};
                            float ptTears[2]  = {gDtHand == 0 ? 0.f : handsAlpha * gPtHandAlpha[0], gDtHand == 1 ? 0.f : handsAlpha * gPtHandAlpha[1]};
                            if (ptMask > 0.01f) drawHandsMasked(vp, ep, ptAlphas, 1.f, G.shell[S_HANDS] > 0.5f);
                            drawHandTeardrops(vp, ep, ptTears, G.shell[S_HANDS] > 0.5f);
                        }
                        if (!isRift2Ui() && !isSteamUi() && !voidRoom) drawControllerHands(vp, ep, handsAlpha, pt ? 1.f : 0.f);
                    }
                }
                drawGuard(vp, hOfs, true);
                drawLaser(vp, ep, laser);
                if (pt) drawPassthroughEdgeMask();
            }
            if (G.shell[S_NIGHT] > 0.5f && !pt) drawNightTint();
            int cf = (int) lroundf(G.shell[S_COLOR_FILTER]);
            if (cf > 0 && !pt) drawColorFilter(cf);
            float fadeOut = std::max(std::max(G.shell[S_FADE], gTpBlink * 0.72f), gDim);
            if (fadeOut > 0.003f) drawBlackFade(fadeOut);
            int capEye = G.shell[S_EYE] > 0.5f ? 1 : 0;
            if (doWarpEye) {
                GLenum inv0 = GL_DEPTH_ATTACHMENT;
                glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, &inv0);
                glBindFramebuffer(GL_FRAMEBUFFER, fboFor(e, tex));
                glViewport(0, 0, rw, rh);
                glDisable(GL_DEPTH_TEST);
                glDepthMask(GL_FALSE);
                glDisable(GL_CULL_FACE);
                glDisable(GL_BLEND);
                glDisable(GL_SCISSOR_TEST);
                glUseProgram(gHomeFov.prog);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, gHomeFov.tex[e]);
                glUniform1i(gHomeFov.uTex, 0);
                float rl = views[e].fov.angleLeft, rr = views[e].fov.angleRight, ru = views[e].fov.angleUp, rd = views[e].fov.angleDown;
                if (fabsf(rr - rl) < 0.01f || fabsf(ru - rd) < 0.01f) { rl = -0.82f; rr = 0.82f; ru = 0.82f; rd = -0.82f; }
                float glL = evalHomeFovAngle(rl, fovAx0, fovKx, fovPx, fovC);
                float glR = evalHomeFovAngle(rr, fovAx0, fovKx, fovPx, fovC);
                float glU = evalHomeFovAngle(ru, fovAy0, fovKy, fovPy, fovC);
                float glD = evalHomeFovAngle(rd, fovAy0, fovKy, fovPy, fovC);
                glUniform4f(gHomeFov.uRealTan, tanf(rl), tanf(rr), tanf(rd), tanf(ru));
                glUniform4f(gHomeFov.uGameTan, tanf(glL), tanf(glR), tanf(glD), tanf(glU));
                glUniform4f(gHomeFov.uSubRect, 0.f, 0.f, (float) rw / (float) eye.w, (float) rh / (float) eye.h);
                glUniform4f(gHomeFov.uWarpX, fovAx0, fovKx, fovPx, fovAy0);
                glUniform4f(gHomeFov.uWarpY, fovKy, fovPy, 0.f, fovC);
                glBindVertexArray(quadVao);
                glDrawArrays(GL_TRIANGLES, 0, 6);
                glBindVertexArray(0);
                glBindTexture(GL_TEXTURE_2D, 0);
                glUseProgram(0);
                glEnable(GL_DEPTH_TEST);
                glDepthMask(GL_TRUE);
            }
            if (e == capEye && photo) capturePhoto(eye.w, eye.h);
            if (stillGrid) drawStillGrid(views[e].fov);

            GLenum inv = GL_DEPTH_ATTACHMENT;
            glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, &inv);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            if (e == capEye) {
                recordFrame(tex, eye.w, eye.h, t);
                if (G.shell[S_SHARE] > 0.5f) captureShareFrame(tex, eye.w, eye.h);
            }
            XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
            xrReleaseSwapchainImage(eye.swapchain, &ri);

            // For WebXR, submit the EXACT historical OpenXR pose decoded from this frame's 4x4 pixel tag!
            // Quest's 90 Hz hardware Asynchronous TimeWarp (ATW) reprojects every head turn with 0ms rotational latency!
            bool useAtw = webXrOn && !pt && G.xrExactSeq > 0 && (G.xrPoseSeq - G.xrExactSeq) >= 0 && (G.xrPoseSeq - G.xrExactSeq) < 120;
            const XrView &subV = useAtw ? G.xrHist[G.xrExactSeq & 127][e] : views[e];
            pv[e].pose = subV.pose;
            if (!webXrOn && fovMode == 1 && fovScale < 0.995f) {
                // Real SteamVR Crop: submit cropped FOV directly to Quest compositor for true black-border high-PPD crop!
                pv[e].fov.angleLeft  = scaleRectilinearFov(subV.fov.angleLeft,  fovScale);
                pv[e].fov.angleRight = scaleRectilinearFov(subV.fov.angleRight, fovScale);
                pv[e].fov.angleUp    = scaleRectilinearFov(subV.fov.angleUp,    fovScale);
                pv[e].fov.angleDown  = scaleRectilinearFov(subV.fov.angleDown,  fovScale);
            } else {
                pv[e].fov = subV.fov;
            }
            pv[e].subImage.swapchain = eye.swapchain;
            pv[e].subImage.imageRect = {{0, 0}, {rw, rh}};
        }
        if (eyesOk) {
            layer.space = G.appSpace;
            layer.viewCount = 2;
            layer.views = pv;
            if (pt) {
                ptl.flags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                ptl.layerHandle = G.ptLayer;
                layers.push_back((XrCompositionLayerBaseHeader *) &ptl);
                layer.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
            }
            layers.push_back((XrCompositionLayerBaseHeader *) &layer);
        }
    }
    XrCompositionLayerQuad dot{XR_TYPE_COMPOSITION_LAYER_QUAD};
    int recDot = (int) G.shell[S_RECDOT];   // 1 recording (solid), 2 photo / recording countdown (blinking)
    if (fs.shouldRender && G.dotSwapchain != XR_NULL_HANDLE && (recDot == 1 || (recDot == 2 && fmod(G.envTime, 0.8) < 0.4))) {
        dot.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        dot.space = G.viewSpace;
        dot.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        dot.subImage.swapchain = G.dotSwapchain;
        dot.subImage.imageRect = {{0, 0}, {64, 64}};
        dot.pose = {{0, 0, 0, 1}, {0.30f, 0.24f, -1.0f}};
        dot.size = {0.021f, 0.021f};
        layers.push_back((XrCompositionLayerBaseHeader *) &dot);
    }
    if (gStill.grid && !layers.empty() && layer.views == pv) {          // only the grid, and fixed to the head: nothing may shift it
        std::lock_guard<std::mutex> lk(gStill.mx);
        for (int e = 0; e < 2; e++) { const float *v = gStill.eyes[e]; pv[e].pose = {{v[4], v[5], v[6], v[7]}, {v[8], v[9], v[10]}}; pv[e].fov = {atanf(v[0]), atanf(v[1]), atanf(v[2]), atanf(v[3])}; }
        layer.space = G.viewSpace; layer.layerFlags = 0; layer.next = nullptr;
        layers.clear(); layers.push_back((XrCompositionLayerBaseHeader *) &layer);
        gStill.gridFrames++;
    }
    XrFrameEndInfo ei{XR_TYPE_FRAME_END_INFO};
    ei.displayTime = t;
    ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    ei.layerCount = (uint32_t) layers.size();
    ei.layers = layers.data();
    XrResult endRes = xrEndFrame(G.session, &ei);
    if (XR_FAILED(endRes)) LOGW("xrEndFrame failed: %d (layers=%u)", (int) endRes, ei.layerCount);
    static bool firstFrame = true;
    if (firstFrame) { firstFrame = false; STARTUP("first frame"); }
}

// ---------------------------------------------------------------- Phone / Tablet / VR-Box Fallback Renderer
static void initPhoneSensors() {
    G.sensorMgr = ASensorManager_getInstanceForPackage("com.stormwiwormpi.metulas");
    if (!G.sensorMgr) G.sensorMgr = ASensorManager_getInstanceForPackage(nullptr);
    if (!G.sensorMgr) return;
    G.rotSensor = ASensorManager_getDefaultSensor(G.sensorMgr, 15 /* ASENSOR_TYPE_GAME_ROTATION_VECTOR */);
    if (!G.rotSensor) G.rotSensor = ASensorManager_getDefaultSensor(G.sensorMgr, 11 /* ASENSOR_TYPE_ROTATION_VECTOR */);
    if (!G.rotSensor) return;
    ALooper *looper = ALooper_forThread();
    if (!looper) looper = ALooper_prepare(ALOOPER_PREPARE_ALLOW_NON_CALLBACKS);
    if (!looper) return;
    G.sensorQ = ASensorManager_createEventQueue(G.sensorMgr, looper, LOOPER_ID_USER, nullptr, nullptr);
    if (G.sensorQ) {
        if (ASensorEventQueue_enableSensor(G.sensorQ, G.rotSensor) >= 0) {
            ASensorEventQueue_setEventRate(G.sensorQ, G.rotSensor, 11000);
        }
    }
}

static void pollPhoneSensors() {
    if (!G.sensorQ) return;
    ASensorEvent ev[16];
    int n;
    while ((n = ASensorEventQueue_getEvents(G.sensorQ, ev, 16)) > 0) {
        for (int i = 0; i < n; i++) {
            if (ev[i].type == 15 || ev[i].type == 11) {
                float x = ev[i].data[0], y = ev[i].data[1], z = ev[i].data[2];
                float w = ev[i].data[3];
                float n2 = x * x + y * y + z * z;
                if (w == 0.f && n2 > 1e-6f && n2 <= 1.01f) w = sqrtf(std::max(0.f, 1.f - n2));
                float ql = sqrtf(n2 + w * w);
                if (ql < 1e-5f) continue;
                G.phoneSensorQ = {x / ql, y / ql, z / ql, w / ql};
                {   // no hand turns a phone this fast: the sensor has started over, so the view stays where it was
                    static int64_t lastT = 0;
                    static float lastYaw = 0.f;
                    static int lastRot = -1;
                    const V3 f = qrot(phoneSensorToXr(G.phoneSensorQ, G.phoneDisplayRot), v3(0, 0, -1));
                    const float yaw = atan2f(-f.x, -f.z), dt = (ev[i].timestamp - lastT) * 1e-9f;
                    const float turn = remainderf(yaw - lastYaw, 6.2831853f);
                    if (G.phoneGyroZeroed && lastRot == G.phoneDisplayRot && fabsf(f.y) < 0.9f && fabsf(turn) > 0.25f && fabsf(turn) > 30.f * dt)
                        G.phoneGyroYaw0 += turn;
                    lastT = ev[i].timestamp; lastYaw = yaw; lastRot = G.phoneDisplayRot;
                }
                if (!G.phoneGyroZeroed) {
                    Q4 xrQ = phoneSensorToXr(G.phoneSensorQ, G.phoneDisplayRot);
                    V3 f = qrot(xrQ, v3(0, 0, -1));
                    G.phoneGyroYaw0 = atan2f(-f.x, -f.z);
                    G.phoneGyroZeroed = true;
                }
                G.phoneSensorOk = true;
            }
        }
    }
}

static void ensurePhoneEyeBuffers(int w, int h) {
    if (w <= 0 || h <= 0) return;
    if (G.phoneEyeW == w && G.phoneEyeH == h && G.phoneEyeFbo[0] != 0) return;
    for (int e = 0; e < 2; e++) {
        if (G.phoneEyeFbo[e]) glDeleteFramebuffers(1, &G.phoneEyeFbo[e]);
        if (G.phoneEyeTex[e]) glDeleteTextures(1, &G.phoneEyeTex[e]);
        if (G.phoneEyeDepth[e]) glDeleteRenderbuffers(1, &G.phoneEyeDepth[e]);
        glGenTextures(1, &G.phoneEyeTex[e]);
        glBindTexture(GL_TEXTURE_2D, G.phoneEyeTex[e]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glGenRenderbuffers(1, &G.phoneEyeDepth[e]);
        glBindRenderbuffer(GL_RENDERBUFFER, G.phoneEyeDepth[e]);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
        glGenFramebuffers(1, &G.phoneEyeFbo[e]);
        glBindFramebuffer(GL_FRAMEBUFFER, G.phoneEyeFbo[e]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, G.phoneEyeTex[e], 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, G.phoneEyeDepth[e]);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            glBindRenderbuffer(GL_RENDERBUFFER, G.phoneEyeDepth[e]);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, w, h);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, G.phoneEyeDepth[e]);
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    G.phoneEyeW = w;
    G.phoneEyeH = h;
}

static Q4 qFromToSafe(V3 a, V3 b) {
    a = norm(a); b = norm(b);
    float d = dot(a, b);
    if (d > 0.9999f) return {0, 0, 0, 1};
    if (d < -0.9999f) {
        V3 ortho = fabsf(a.x) < 0.8f ? v3(1, 0, 0) : v3(0, 1, 0);
        V3 ax = norm(cross(a, ortho));
        return {ax.x, ax.y, ax.z, 0.f};
    }
    V3 c = cross(a, b);
    float s = sqrtf((1.f + d) * 2.f);
    float inv = 1.f / s;
    Q4 q = {c.x * inv, c.y * inv, c.z * inv, s * 0.5f};
    float ql = sqrtf(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return ql > 1e-6f ? Q4{q.x / ql, q.y / ql, q.z / ql, q.w / ql} : Q4{0, 0, 0, 1};
}

static Q4 quatFrom3x3(const float R[9]) {
    // R is column-major 3x3: col0=(R[0],R[1],R[2]), col1=(R[3],R[4],R[5]), col2=(R[6],R[7],R[8])
    float r00 = R[0], r10 = R[1], r20 = R[2];
    float r01 = R[3], r11 = R[4], r21 = R[5];
    float r02 = R[6], r12 = R[7], r22 = R[8];
    float tr = r00 + r11 + r22;
    Q4 q;
    if (tr > 0.f) {
        float s = sqrtf(tr + 1.f) * 2.f;
        q = {(r21 - r12) / s, (r02 - r20) / s, (r10 - r01) / s, 0.25f * s};
    } else if (r00 > r11 && r00 > r22) {
        float s = sqrtf(std::max(1e-6f, 1.f + r00 - r11 - r22)) * 2.f;
        q = {0.25f * s, (r01 + r10) / s, (r02 + r20) / s, (r21 - r12) / s};
    } else if (r11 > r22) {
        float s = sqrtf(std::max(1e-6f, 1.f + r11 - r00 - r22)) * 2.f;
        q = {(r01 + r10) / s, 0.25f * s, (r12 + r21) / s, (r02 - r20) / s};
    } else {
        float s = sqrtf(std::max(1e-6f, 1.f + r22 - r00 - r11)) * 2.f;
        q = {(r02 + r20) / s, (r12 + r21) / s, 0.25f * s, (r10 - r01) / s};
    }
    float ql = sqrtf(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return ql > 1e-6f ? Q4{q.x / ql, q.y / ql, q.z / ql, q.w / ql} : Q4{0, 0, 0, 1};
}

static M4 skinAroundBindScaled(V3 worldPos, Q4 rot, V3 bindPos, float sc) {
    // M = T(worldPos) * R(rot) * S(sc) * T(-bindPos)
    V3 rbp = qrot(rot, mul(bindPos, sc));
    return trs(sub(worldPos, rbp), rot, v3(sc, sc, sc));
}

static void updatePhoneCamTrackedHands(V3 headP, Q4 headQ, float dt) {
    static bool prevLeftMenuPinch = false;
    static V3 smAimDir[2] = {{0, 0, -1}, {0, 0, -1}};
    static bool smAimInit[2] = {false, false};
    std::decay_t<decltype(G.phoneCam[0])> cam[2];
    bool enabled = false;
    {
        std::lock_guard<std::mutex> lk(G.phoneMtx);
        enabled = G.phoneCamHands;
        cam[0] = G.phoneCam[0];
        cam[1] = G.phoneCam[1];
    }
    static const int kChild[XR_HAND_JOINT_COUNT_EXT] = {
        12, 12,
        3, 4, 5, -1,
        7, 8, 9, 10, -1,
        12, 13, 14, 15, -1,
        17, 18, 19, 20, -1,
        22, 23, 24, 25, -1
    };
    static const int kParent[XR_HAND_JOINT_COUNT_EXT] = {
        1, -1,
        1, 2, 3, 4,
        1, 6, 7, 8, 9,
        1, 11, 12, 13, 14,
        1, 16, 17, 18, 19,
        1, 21, 22, 23, 24
    };
    for (int h = 0; h < 2; h++) {
        TrackedHand &th = HT[h];
        th.active = th.aimValid = th.pinching = th.menuPressed = th.fromController = false;
        th.pinchStrength = 0.f;
        if (!enabled || !cam[h].valid) {
            if (h == 0) prevLeftMenuPinch = false;
            smAimInit[h] = false;
            continue;
        }
        th.active = true;
        V3 wristLocal = {cam[h].x, cam[h].y, -cam[h].z};
        V3 wristW = add(headP, qrot(headQ, wristLocal));
        float pinch = std::max(0.f, std::min(1.f, cam[h].pinch));
        th.pinchStrength = pinch;
        th.pinching = pinch > 0.62f;
        const float side = (h == 0) ? -1.f : 1.f;

        // Transform all 21 ML 3D world landmarks into OpenXR world space
        V3 mpW[21];
        for (int i = 0; i < 21; i++) {
            V3 rel = {cam[h].lm[i * 3], cam[h].lm[i * 3 + 1], cam[h].lm[i * 3 + 2]};
            mpW[i] = add(wristW, qrot(headQ, rel));
        }

        // Map 21 MediaPipe landmarks -> 26 OpenXR raw target positions
        V3 rawPos[XR_HAND_JOINT_COUNT_EXT];
        rawPos[XR_HAND_JOINT_WRIST_EXT] = mpW[0];
        rawPos[XR_HAND_JOINT_PALM_EXT]  = mul(add(mpW[0], mpW[9]), 0.5f);
        rawPos[2] = mpW[1]; rawPos[3] = mpW[2]; rawPos[4] = mpW[3]; rawPos[5] = mpW[4];
        const int mpBase[4] = {5, 9, 13, 17};
        for (int f = 0; f < 4; f++) {
            int ob = 6 + f * 5;
            int mb = mpBase[f];
            rawPos[ob + 0] = add(mpW[0], mul(sub(mpW[mb], mpW[0]), 0.42f));
            rawPos[ob + 1] = mpW[mb + 0];
            rawPos[ob + 2] = mpW[mb + 1];
            rawPos[ob + 3] = mpW[mb + 2];
            rawPos[ob + 4] = mpW[mb + 3];
        }

        // Compute exact anatomical hand orientation R_hand mapping bind-space -> world-space (guaranteed det = +1)
        V3 wFwd = norm(sub(mpW[9], mpW[0]));
        V3 wAcrossRaw = sub(mpW[5], mpW[17]);
        V3 wAcross = norm(sub(wAcrossRaw, mul(wFwd, dot(wAcrossRaw, wFwd))));
        V3 wC2 = norm(cross(wFwd, wAcross));

        Q4 handQ = headQ;
        if (th.hasRealFallbackMesh && len(wFwd) > 0.5f && len(wAcross) > 0.5f) {
            V3 bFwd = norm(th.bindFwd);
            V3 bAcross = norm(sub(th.bindAcross, mul(bFwd, dot(th.bindAcross, bFwd))));
            V3 bC2 = norm(cross(bFwd, bAcross));
            float R[9];
            R[0] = wFwd.x * bFwd.x + wAcross.x * bAcross.x + wC2.x * bC2.x;
            R[1] = wFwd.y * bFwd.x + wAcross.y * bAcross.x + wC2.y * bC2.x;
            R[2] = wFwd.z * bFwd.x + wAcross.z * bAcross.x + wC2.z * bC2.x;
            R[3] = wFwd.x * bFwd.y + wAcross.x * bAcross.y + wC2.x * bC2.y;
            R[4] = wFwd.y * bFwd.y + wAcross.y * bAcross.y + wC2.y * bC2.y;
            R[5] = wFwd.z * bFwd.y + wAcross.z * bAcross.y + wC2.z * bC2.y;
            R[6] = wFwd.x * bFwd.z + wAcross.x * bAcross.z + wC2.x * bC2.z;
            R[7] = wFwd.y * bFwd.z + wAcross.y * bAcross.z + wC2.y * bC2.z;
            R[8] = wFwd.z * bFwd.z + wAcross.z * bAcross.z + wC2.z * bC2.z;
            handQ = quatFrom3x3(R);
        }

        // Forward-kinematic retargeting on the real sculpted HM02 hand mesh:
        // preserves exact anatomical bone lengths so fingers NEVER stretch, crumple, or twist!
        float handScale = 1.f;
        if (th.hasRealFallbackMesh) {
            float bindPalm = len(sub(th.bindPos[12], th.bindPos[XR_HAND_JOINT_WRIST_EXT]));
            float rawPalm  = len(sub(mpW[9], mpW[0]));
            if (bindPalm > 0.02f && rawPalm > 0.03f) {
                handScale = std::max(0.80f, std::min(1.18f, rawPalm / bindPalm));
            }
            V3 fkPos[XR_HAND_JOINT_COUNT_EXT];
            fkPos[XR_HAND_JOINT_WRIST_EXT] = mpW[0];
            th.jointRot[XR_HAND_JOINT_WRIST_EXT] = handQ;
            fkPos[XR_HAND_JOINT_PALM_EXT] = add(fkPos[XR_HAND_JOINT_WRIST_EXT],
                    qrot(handQ, mul(sub(th.bindPos[XR_HAND_JOINT_PALM_EXT], th.bindPos[XR_HAND_JOINT_WRIST_EXT]), handScale)));
            th.jointRot[XR_HAND_JOINT_PALM_EXT] = handQ;
            for (int j = 2; j < XR_HAND_JOINT_COUNT_EXT; j++) {
                int par = kParent[j];
                Q4 pRot = (par >= 0) ? th.jointRot[par] : handQ;
                V3 pPos = (par >= 0) ? fkPos[par] : fkPos[XR_HAND_JOINT_WRIST_EXT];
                V3 pBind = (par >= 0) ? th.bindPos[par] : th.bindPos[XR_HAND_JOINT_WRIST_EXT];
                fkPos[j] = add(pPos, qrot(pRot, mul(sub(th.bindPos[j], pBind), handScale)));
                Q4 r = pRot;
                int ch = kChild[j];
                if (ch >= 0) {
                    V3 tgtDir = sub(rawPos[ch], rawPos[j]);
                    if (len(tgtDir) > 1e-4f) {
                        V3 curDir = qrot(pRot, th.bindDir[j]);
                        r = qmul(qFromToSafe(curDir, tgtDir), pRot);
                    }
                }
                th.jointRot[j] = r;
            }
            for (int j = 0; j < XR_HAND_JOINT_COUNT_EXT; j++) {
                th.jointPos[j] = fkPos[j];
                th.skin[j] = skinAroundBindScaled(fkPos[j], th.jointRot[j], th.bindPos[j], handScale);
            }
        } else {
            for (int j = 0; j < XR_HAND_JOINT_COUNT_EXT; j++) {
                th.jointPos[j] = rawPos[j];
                th.jointRot[j] = handQ;
                th.skin[j] = mmul(trs(rawPos[j], handQ, v3(1, 1, 1)), th.invBind[j]);
            }
        }

        // Authentic Quest Left Palm-Up Pinch Menu Gesture
        if (h == 0) {
            V3 palmNrm = wC2;
            V3 toHead = norm(sub(headP, th.jointPos[XR_HAND_JOINT_PALM_EXT]));
            bool palmFacingMe = dot(palmNrm, toHead) > 0.56f;
            bool menuPinch = palmFacingMe && th.pinching;
            if (menuPinch && !prevLeftMenuPinch && G.mMenu) {
                G.env->CallVoidMethod(G.activity, G.mMenu);
                jniCheck();
            }
            prevLeftMenuPinch = menuPinch;
            th.menuPressed = menuPinch;
        }

        static V3 smPalmPos[2] = {{0, 0, 0}, {0, 0, 0}};
        static bool smPalmInit[2] = {false, false};
        V3 rawPalmPos = th.jointPos[XR_HAND_JOINT_PALM_EXT];
        if (!smPalmInit[h] || !smAimInit[h]) {
            smPalmPos[h] = rawPalmPos;
            smPalmInit[h] = true;
        } else {
            float kP = 1.f - expf(-dt * (th.pinching ? 8.f : 16.f));
            smPalmPos[h] = add(smPalmPos[h], mul(sub(rawPalmPos, smPalmPos[h]), kP));
        }

        th.pinchPos = mul(add(th.jointPos[XR_HAND_JOINT_THUMB_TIP_EXT], th.jointPos[XR_HAND_JOINT_INDEX_TIP_EXT]), 0.5f);
        th.aimValid = true;
        // Anchor controller at rock-steady palm center (never jumps when pinching!)
        th.aimPos = smPalmPos[h];
        // Ergonomic upright shoulder-projected pointer ray with clamped pitch (zero sideways/upside-down spazzing!)
        V3 shoulderW = add(headP, qrot(headQ, v3(side * 0.16f, -0.18f, 0.16f)));
        V3 rawRay = norm(sub(smPalmPos[h], shoulderW));
        if (!smAimInit[h]) {
            smAimDir[h] = rawRay;
            smAimInit[h] = true;
        } else {
            float kAim = 1.f - expf(-dt * (th.pinching ? 7.f : 15.f));
            smAimDir[h] = norm(add(smAimDir[h], mul(sub(rawRay, smAimDir[h]), kAim)));
        }
        V3 rayDir = smAimDir[h];
        float hy = atan2f(-rayDir.x, -rayDir.z);
        float hp = std::max(-0.85f, std::min(0.85f, asinf(std::max(-0.98f, std::min(0.98f, rayDir.y)))));
        th.aimRot = qmul(qaxis(v3(0, 1, 0), hy), qaxis(v3(1, 0, 0), hp));
    }
}

static void renderPhoneFrame() {
    if (G.display == EGL_NO_DISPLAY || G.context == EGL_NO_CONTEXT) return;
    if ((G.surface == EGL_NO_SURFACE || G.surfaceIsPbuffer) && G.app && G.app->window) {
        if (!createPhoneWindowSurface(G.app->window)) return;
    }
    if (G.surface == EGL_NO_SURFACE || G.surfaceIsPbuffer) return;
    if (eglGetCurrentContext() != G.context || eglGetCurrentSurface(EGL_DRAW) != G.surface) {
        if (!eglMakeCurrent(G.display, G.surface, G.surface, G.context)) return;
    }
    eglQuerySurface(G.display, G.surface, EGL_WIDTH, &G.winW);
    eglQuerySurface(G.display, G.surface, EGL_HEIGHT, &G.winH);
    if (G.app && G.app->window) {
        int aw = ANativeWindow_getWidth(G.app->window);
        int ah = ANativeWindow_getHeight(G.app->window);
        if (aw > 0 && ah > 0 && (aw != G.winW || ah != G.winH)) {
            createPhoneWindowSurface(G.app->window);
        }
    }
    if (G.winW <= 0 || G.winH <= 0) return;

    pollPhoneSensors();
    static double lastMs = 0;
    double nowMs = upMs();
    float dt = lastMs > 0 ? (float) ((nowMs - lastMs) * 1e-3) : 0.016f;
    if (dt < 0.001f || dt > 0.1f) dt = 0.016f;
    lastMs = nowMs;
    G.envTime += dt;
    XrTime t = (XrTime) (nowMs * 1e6);

    // Read synchronized phone input snapshot
    bool touchActive = false, tapPending = false, vrBox = false, dragLook = false;
    bool touchOnPanel = false, touchScrolling = false, releaseHold = false, downChecked = true;
    bool hwTrigger = false, gazeClickOn = true, ctrlUiOn = true, aimMode = true;
    bool phonePtOn = false, standingOn = true, leftHandedOn = false;
    float moveX = 0.f, moveY = 0.f, lookX = 0.f, lookY = 0.f, scrollBtn = 0.f;
    bool btnTrig = false, btnTrigL = false, btnGrip = false, btnGripL = false, btnA = false, btnB = false, btnTp = false;
    float touchNx = 0.5f, touchNy = 0.5f, scrollDy = 0.f, ipdMm = 63.f, vrDistort = 0.16f, vrDistort2 = 0.04f;
    float vrLensScale = 1.00f, vrVertShift = 0.0f, vrLensShape = 0.5f, vrEyeFov = 0.82f, gyroSens = 1.0f;
    {
        std::lock_guard<std::mutex> lk(G.phoneMtx);
        vrBox = G.vrBoxMode;
        ctrlUiOn = G.phoneCtrlUi;
        aimMode = G.phoneAimMode;
        gazeClickOn = G.vrBoxGazeClick;
        ipdMm = G.vrBoxIpdMm;
        vrDistort = G.vrBoxDistort;
        vrDistort2 = G.vrBoxDistort2;
        vrLensScale = G.vrBoxLensScale;
        vrVertShift = G.vrBoxVertShift;
        vrLensShape = G.vrBoxLensShape;
        vrEyeFov = G.vrBoxEyeFov;
        gyroSens = G.phoneGyroSens;
        phonePtOn = G.phonePassthrough;
        standingOn = G.phoneStanding;
        leftHandedOn = G.phoneLeftHanded;
        touchActive = G.phoneTouching;
        tapPending = G.phoneTapPending;
        G.phoneTapPending = false;
        releaseHold = G.phoneReleaseHold;
        G.phoneReleaseHold = false;
        downChecked = G.phoneDownChecked;
        touchOnPanel = G.phoneTouchOnPanel;
        touchScrolling = G.phoneTouchScrolling;
        dragLook = G.phoneDragLook;
        hwTrigger = G.phoneHwTrigger;
        moveX = G.phoneMoveX; moveY = G.phoneMoveY;
        lookX = G.phoneLookX; lookY = G.phoneLookY;
        scrollBtn = G.phoneScrollBtn;
        btnTrig = G.phoneBtnTrig; btnTrigL = G.phoneBtnTrigL;
        btnGrip = G.phoneBtnGrip; btnGripL = G.phoneBtnGripL;
        btnA = G.phoneBtnA; btnB = G.phoneBtnB; btnTp = G.phoneBtnTp;
        touchNx = G.phoneTouchX;
        touchNy = G.phoneTouchY;
        scrollDy = G.phoneScrollDy;
        G.phoneScrollDy = 0.f;
    }

    V3 headP = {0.f, (standingOn ? 1.55f : 1.18f) + G.shell[S_HEIGHT], 0.f};
    Q4 headQ = phoneHeadRot();
    updatePhoneCamTrackedHands(headP, headQ, dt);
    tickHandTeardrops(dt);

    bool camHandActive = false;
    bool prevPinchHand[2] = {false, false};
    static bool sPrevCamPinch[2] = {false, false};
    for (int i = 0; i < 2; i++) {
        Hand &h = G.hands[i];
        h.gripValid = false;
        h.ctrlAimValid = false;
        h.aimValid = false;
        h.trigger = 0.f;
        h.squeeze = 0.f;
        h.thumbX = 0.f;
        h.thumbY = 0.f;
        for (int k = 0; k < 7; k++) h.press[k] = 0.f;
        for (int k = 0; k < 5; k++) h.touch[k] = 0.f;
        prevPinchHand[i] = sPrevCamPinch[i];
        if (HT[i].active && HT[i].aimValid) {
            camHandActive = true;
            // Drive a FULL 3D Quest Controller + Controller-Holding Hand from each tracked camera hand (both L & R!)
            h.gripValid = true;
            h.ctrlAimValid = true;
            h.aimValid = true;
            h.ctrlAimPos = HT[i].aimPos;
            h.ctrlAimRot = HT[i].aimRot;
            h.aimPos = HT[i].aimPos;
            h.aimRot = HT[i].aimRot;
            // Pinch smoothly pulls the controller trigger (clicks cleanly at pinch!)
            h.trigger = HT[i].pinching ? 1.f : std::min(0.55f, HT[i].pinchStrength);
            h.press[5] = h.trigger;
            h.touch[3] = (h.trigger > 0.08f) ? 1.f : 0.f;
            // Curl middle+ring+pinky tips toward palm -> smoothly pulls controller Grip!
            V3 palmP = HT[i].jointPos[XR_HAND_JOINT_PALM_EXT];
            float cMid  = len(sub(HT[i].jointPos[XR_HAND_JOINT_MIDDLE_TIP_EXT], palmP));
            float cRing = len(sub(HT[i].jointPos[XR_HAND_JOINT_RING_TIP_EXT],   palmP));
            float cLit  = len(sub(HT[i].jointPos[XR_HAND_JOINT_LITTLE_TIP_EXT], palmP));
            float avgCurl = (cMid + cRing + cLit) / 3.f;
            h.squeeze = std::max(0.f, std::min(1.f, (0.095f - avgCurl) / 0.036f));
            h.press[6] = h.squeeze;
        }
        sPrevCamPinch[i] = HT[i].active && HT[i].pinching;
    }
    if (camHandActive) {
        // Smart active hand selection: whichever hand pinches becomes active pointer; both 3D controllers render live!
        int curH = (G.activeHand == 0 || G.activeHand == 1) ? G.activeHand : (leftHandedOn ? 0 : 1);
        int othH = 1 - curH;
        if (HT[othH].active && HT[othH].pinching && !prevPinchHand[othH]) {
            G.activeHand = othH;
        } else if (!HT[curH].active && HT[othH].active) {
            G.activeHand = othH;
        }
    } else {
        if (btnTrigL && !btnTrig) G.activeHand = 0;
        else if (btnTrig && !btnTrigL) G.activeHand = 1;
        else if (G.activeHand != 0 && G.activeHand != 1) G.activeHand = leftHandedOn ? 0 : 1;
    }

    // Apply Right Controller Joystick: in AIM mode aims the 3D Quest controller smoothly (edge-pans camera); in LOOK mode turns camera 360°!
    if (fabsf(lookX) > 0.06f || fabsf(lookY) > 0.06f) {
        if (aimMode && ctrlUiOn && !vrBox && !camHandActive) {
            G.phoneAimYaw   -= lookX * dt * 1.45f;
            G.phoneAimPitch += lookY * dt * 1.15f;
            if (G.phoneAimYaw > 0.58f) {
                G.phoneYaw += (G.phoneAimYaw - 0.58f) * 0.85f;
                G.phoneAimYaw = 0.58f;
            } else if (G.phoneAimYaw < -0.58f) {
                G.phoneYaw += (G.phoneAimYaw + 0.58f) * 0.85f;
                G.phoneAimYaw = -0.58f;
            }
            G.phoneAimPitch = std::max(-0.52f, std::min(0.48f, G.phoneAimPitch));
            headQ = phoneHeadRot();
        } else {
            G.phoneYaw -= lookX * dt * 2.15f * gyroSens;
            G.phonePitch = std::max(-1.2f, std::min(1.2f, G.phonePitch + lookY * dt * 1.55f * gyroSens));
            headQ = phoneHeadRot();
        }
    }

    // Apply Left Thumbstick smooth 3D Home Environment walking (with wall collision + floor height following!)
    if (fabsf(moveX) > 0.08f || fabsf(moveY) > 0.08f) {
        V3 fwd3 = qrot(headQ, v3(0, 0, -1));
        V3 fwdXZ = norm(v3(fwd3.x, 0.f, fwd3.z));
        if (len(fwdXZ) < 0.01f) fwdXZ = v3(0, 0, -1);
        V3 rightXZ = v3(-fwdXZ.z, 0.f, fwdXZ.x);
        // moveY > 0 = push stick UP (walk forward), moveX > 0 = push stick RIGHT (strafe right)
        V3 step = add(mul(fwdXZ, moveY * dt * 2.4f), mul(rightXZ, moveX * dt * 2.1f));
        V3 nextW = add(gHomeWalk, step);
        float rad = hypotf(nextW.x, nextW.z);
        if (rad <= 26.f) {
            V3 w0 = v3(gHomeWalk.x, gHomeWalk.y + 0.85f, gHomeWalk.z);
            V3 w1 = v3(nextW.x, gHomeWalk.y + 0.85f, nextW.z);
            float wt = 2.f; V3 whp{}, whn{};
            if (!gEnv.rayWall(w0, w1, wt, whp, whn)) {
                gHomeWalk.x = nextW.x;
                gHomeWalk.z = nextW.z;
                // Smoothly follow walkable floor elevation if available
                float ft = 2.f; V3 fhp{}, fhn{};
                if (gEnv.rayFloor(v3(gHomeWalk.x, gHomeWalk.y + 1.6f, gHomeWalk.z),
                                  v3(gHomeWalk.x, gHomeWalk.y - 1.8f, gHomeWalk.z), ft, fhp, fhn)) {
                    gHomeWalk.y += (fhp.y - gHomeWalk.y) * std::min(1.f, dt * 10.f);
                }
            }
        }
    }

    float aspect = (float) (vrBox ? std::max(1, G.winW / 2) : G.winW) / (float) std::max(1, G.winH);
    float tanY = tanf(vrBox ? vrEyeFov : 0.64f);
    if (!vrBox && G.shell[S_FOV_SCALE] > 0.1f) tanY *= std::max(0.50f, std::min(1.50f, G.shell[S_FOV_SCALE]));        // a flat screen: all of the picture takes part, like in any game
    float tanX = tanY * aspect;
    float fovL = -atanf(tanX), fovR = atanf(tanX), fovU = atanf(tanY), fovD = -atanf(tanY);

    SteamHit stHit;
    auto raycastPhonePanels = [&](V3 o, V3 d, int &outP, float &outX, float &outY, V3 &outPos, float &outYaw, int hold = -1) {
        stHit = {};
        outP = -1; outX = 0.f; outY = 0.f; outYaw = 0.f;
        float best = 1e9f;
        for (int p : {P_MAIN, P_DOCK, P_KEY, P_LEFT, P_RIGHT, P_CALL}) {
            float dd, px, py, hyaw = 0;
            V3 hp;
            const float *sr = G.solid[p];
            auto in = [&](const float *r) { return r[2] > r[0] && px >= r[0] && px <= r[2] && py >= r[1] && py <= r[3]; };
            if (G.panels[p].alpha > 0.5f && !steamHides(p) && rayPanel(G.panels[p], o, d, dd, px, py, hp, &hyaw)
                    && (in(sr) || in(sr + 4) || in(sr + 8) || in(sr + 12)) && dd < best) {
                best = dd; outP = p; outX = px; outY = py; outPos = hp; outYaw = hyaw;
            }
        }
        stHit = hold < 0 ? steamPick(o, d) : steamPointAt(steamIn(), o, d, hold > 0);
        if (stHit.i >= 0 && stHit.t < best) { outP = -1; outPos = stHit.p; } else stHit.i = -1;
    };

    auto screenRayRot = [&](float nx, float ny) -> Q4 {
        float sx = (nx * 2.f - 1.f) * tanX;
        float sy = (1.f - ny * 2.f) * tanY;
        V3 fwd = qrot(headQ, norm(v3(sx, sy, -1.f)));
        float yaw = atan2f(-fwd.x, -fwd.z);
        float pitch = asinf(std::max(-1.f, std::min(1.f, fwd.y)));
        return qmul(qaxis(v3(0, 1, 0), yaw), qaxis(v3(1, 0, 0), pitch));
    };

    // On first frame of a phone touch-down (or ultra-fast tap between frames), decide whether the user touched a UI panel or empty 3D space!
    if (!vrBox && !camHandActive && (touchActive || tapPending) && !downChecked) {
        Q4 rq = screenRayRot(touchNx, touchNy);
        int tp = -1; float tpx = 0, tpy = 0, tyaw = 0; V3 thp{};
        raycastPhonePanels(headP, qrot(rq, v3(0, 0, -1)), tp, tpx, tpy, thp, tyaw);
        std::lock_guard<std::mutex> lk(G.phoneMtx);
        G.phoneDownChecked = true;
        G.phoneTouchOnPanel = (tp >= 0 || stHit.i >= 0);
        G.phoneOnSteam = stHit.i >= 0 && gSteam.l[stHit.i].own == 0;
        if (!G.phoneTouchOnPanel) G.phoneDragLook = touchActive;
        else if (tapPending && !touchActive) G.phoneReleaseHold = true; // press this frame, clean release next frame!
        touchOnPanel = G.phoneTouchOnPanel;
        dragLook = G.phoneDragLook;
    }

    // Call Java Shell frame
    V3 fHead = qrot(headQ, v3(0, 0, -1));
    float headYaw = atan2f(-fHead.x, -fHead.z);
    jfloatArray st = (jfloatArray) G.env->CallObjectMethod(G.activity, G.mFrame, dt, headYaw);
    jniCheck();
    if (st) {
        jsize nCopy = std::min<jsize>(S_COUNT, G.env->GetArrayLength(st));
        if (nCopy > 0) G.env->GetFloatArrayRegion(st, 0, nCopy, G.shell);
        for (int i = nCopy; i < S_COUNT; i++) G.shell[i] = 0.f;
        G.env->DeleteLocalRef(st);
    }
    jfloatArray so = (jfloatArray) G.env->CallObjectMethod(G.activity, G.mSolid);
    jniCheck();
    if (so) {
        if (G.env->GetArrayLength(so) >= NP * 18) {
            float tmp[NP * 18];
            G.env->GetFloatArrayRegion(so, 0, NP * 18, tmp);
            static float prevExtraPh[NP] = {-1, -1, -1, -1, -1, -1, -1, -1};
            static bool prevBrPh[NP] = {};
            bool metaChanged = false;
            memcpy(&G.solid[0][0], tmp, sizeof(float) * NP * 16);
            for (int p = 0; p < NP; p++) {
                applyUsed(p, tmp[NP * 16 + p * 2], tmp[NP * 16 + p * 2 + 1]);
                if (p == P_MAIN || p == P_LEFT || p == P_RIGHT) {
                    float ex = panelExtraBottomPx(p);
                    bool br = panelIsBrowser(p);
                    if (ex != prevExtraPh[p] || br != prevBrPh[p]) { prevExtraPh[p] = ex; prevBrPh[p] = br; metaChanged = true; }
                }
            }
            if (metaChanged) updateWindowHomes(false);
        }
        G.env->DeleteLocalRef(so);
    }

    float envAlpha = G.shell[S_ENV];
    G.panels[P_BOOT].alpha = G.shell[S_BOOT];
    auto smoothAlpha = [&](int pi, float tgt, float rate) {
        float &a = G.panels[pi].alpha;
        if (fabsf(tgt - a) < 0.003f) a = tgt;
        else a += (tgt - a) * (1.f - expf(-dt * rate));
    };
    smoothAlpha(P_DOCK,  G.shell[S_DOCK],  22.f);
    smoothAlpha(P_MAIN,  G.shell[S_MAIN],  20.f);
    smoothAlpha(P_KEY,   G.shell[S_KEY],   24.f);
    smoothAlpha(P_LEFT,  G.shell[S_LEFT],  20.f);
    smoothAlpha(P_RIGHT, G.shell[S_RIGHT], 20.f);
    smoothAlpha(P_TOAST, G.shell[S_TOAST], 22.f);
    smoothAlpha(P_CALL,  G.shell[S_CALL],  22.f);
    {   // Float OS-authentic notification toast cleanly above active window or dock
        int anchor = G.panels[P_MAIN].alpha > 0.05f ? P_MAIN
                   : G.panels[P_LEFT].alpha > 0.05f ? P_LEFT
                   : G.panels[P_RIGHT].alpha > 0.05f ? P_RIGHT : P_DOCK;
        const Panel &A = G.panels[anchor];
        float fh = A.uh > 0 ? A.uh / A.hpx : 1.f;
        float xOfs = (isSteamUi() && anchor == P_MAIN) ? 0.114f : 0.f;
        float yUp = anchor == P_DOCK ? 0.17f : (A.hm * fh * 0.5f + (isSteamUi() ? 0.095f : 0.085f));
        Home th = {add(A.pos, qrot(A.rot, v3(xOfs * A.scale, yUp * A.scale, 0.03f))), A.rot, A.scale};
        setPose(G.panels[P_TOAST], th);
        setTarget(G.panels[P_TOAST], th);
    }

    if (G.shell[S_BOOT] > 0.001f || !G.bootPlaced) {
        Home h = {add(headP, qrot(headQ, v3(0, 0, -2.0f))), headQ, 1};
        setPose(G.panels[P_BOOT], h);
        setTarget(G.panels[P_BOOT], h);
        G.bootPlaced = true;
    }
    static float seenRecenterPh = 0, seenFullPh = -1, seenScaleSeqPh = 0;
    static int seenUiModePh = -1;
    int curUiModePh = (isV57Ui() ? 1 : 0) | (isV17Ui() ? 2 : 0) | (isV1Ui() ? 4 : 0) | (isHome1Ui() ? 8 : 0) | (isRift2Ui() ? 16 : 0) | (isSteamUi() ? 32 : 0);
    if (seenUiModePh >= 0 && curUiModePh != seenUiModePh && gUiValid) layoutUi(gUiHead, gUiRot, gUiSc, false);
    seenUiModePh = curUiModePh;
    tickRiftBeltAnims(dt);
    bool fullChangedPh = seenFullPh >= 0 && G.shell[S_FULLVIEW] != seenFullPh;
    if (fullChangedPh) {
        for (int i = 0; i < NP; i++) gCustom[i].active = false;
        if (gUiValid) layoutUi(gUiHead, gUiRot, gUiSc, false);
    }
    seenFullPh = G.shell[S_FULLVIEW];
    bool recenterReq = G.shell[S_RECENTER] != seenRecenterPh || (fullChangedPh && !gUiValid);
    seenRecenterPh = G.shell[S_RECENTER];
    if (recenterReq || G.needRecenter) {
        for (int i = 0; i < NP; i++) gCustom[i].active = false;
        gHomeWalk = {0, 0, 0};
        G.needRecenter = !placeUi(t, false);
    }
    if (G.shell[S_SCALESEQ] != seenScaleSeqPh) {
        seenScaleSeqPh = G.shell[S_SCALESEQ];
        int sp = (int) G.shell[S_SCALEP];
        if (sp >= 0 && sp < NP && G.shell[S_SCALEV] > 0.1f) {
            if (panelIsBrowser(sp)) gBrowserScale = G.shell[S_SCALEV];
            if (sp == P_MAIN || sp == P_LEFT || sp == P_RIGHT) updateSideSlots(false);
            else G.panels[sp].tscale = gHome[sp].scale * G.shell[S_SCALEV];
        }
    }
    {
        static bool prevOpen[3] = {false, false, false};
        const int slotsArr[3] = {P_MAIN, P_LEFT, P_RIGHT};
        bool anyWasOpen = prevOpen[0] || prevOpen[1] || prevOpen[2];
        bool anyNowOpen = (G.shell[S_MAIN] > 0.5f) || (G.shell[S_LEFT] > 0.5f) || (G.shell[S_RIGHT] > 0.5f);
        if (!anyWasOpen && anyNowOpen && gUiValid) {
            V3 lookF = qrot(headQ, v3(0, 0, -1));
            V3 uiF = qrot(gUiRot, v3(0, 0, -1));
            float align = dot(norm(v3(lookF.x, 0, lookF.z)), norm(v3(uiF.x, 0, uiF.z)));
            if (align < 0.45f) {
                for (int i = 0; i < NP; i++) gCustom[i].active = false;
                placeUi(t, false);
            }
        }
        for (int i = 0; i < 3; i++) {
            int sp = slotsArr[i];
            bool nowOpen = G.shell[slotStateOf(sp)] > 0.5f;
            if (nowOpen && !prevOpen[i]) {
                gCustom[sp].active = false;
                updateWindowHomes(false);
                if (G.panels[sp].alpha < 0.05f) setPose(G.panels[sp], {gHome[sp].pos, gHome[sp].rot, gHome[sp].scale * slotRelScale(sp)});
            } else if (!nowOpen && prevOpen[i]) {
                gCustom[sp].active = false;
            }
            prevOpen[i] = nowOpen;
        }
    }

    static int gEnvFailedPh = -1;
    int wantEnv = (int) G.shell[S_ENVID];
    if (wantEnv >= 0 && wantEnv < MAX_ENVS && (wantEnv != gEnvCur || (!gEnv.loaded && wantEnv != gEnvFailedPh))) {
        gEnv.destroy();
        gEnvCur = wantEnv;
        int phMaxTex = std::min(2048, G.maxTexSize);
        if (!gEnv.load(envDir(wantEnv).c_str(), phMaxTex)) {
            LOGE("env %d load failed", wantEnv);
            gEnvFailedPh = wantEnv;
        } else gEnvFailedPh = -1;
        G.envTime = 0;
        gEnvFade = 1.f;
    }
    int wantThumb = (int) G.shell[S_THUMB];
    if (wantThumb >= 0 && wantThumb < MAX_ENVS) renderThumb(wantThumb);

    // Configure pointer aim & trigger (Cam Hands OR VR Box Gaze/HW/Tap OR Phone Virtual Controller + Direct Touch/Scroll)
    static int gazeClickPulse = 0;
    bool showVirtualCtrl = ctrlUiOn && !vrBox && !camHandActive;
    bool usingTouchPanel = !vrBox && !camHandActive && touchOnPanel && (touchActive || releaseHold || tapPending || fabsf(scrollDy) > 0.001f) && !dragLook;
    bool anyCtrlTrigger = hwTrigger || btnTrig || btnTrigL || btnA;
    bool anyCtrlGrip = btnGrip || btnGripL;

    if (!camHandActive) {
        Hand &ah = G.hands[G.activeHand];
        ah.aimValid = true;
        if (vrBox) {
            ah.aimPos = headP;
            ah.aimRot = headQ;
            ah.trigger = (anyCtrlTrigger || touchActive || tapPending || gazeClickPulse > 0) ? 1.f : 0.f;
            ah.thumbY = fabsf(scrollDy) > 0.001f ? scrollDy : lookY;
        } else if (usingTouchPanel) {
            ah.aimPos = headP;
            ah.aimRot = screenRayRot(touchNx, touchNy);
            if (touchScrolling) {
                ah.trigger = 0.f;
                ah.thumbY = scrollDy;
            } else if (releaseHold) {
                ah.trigger = 0.f;
                ah.thumbY = 0.f;
            } else {
                ah.trigger = (touchActive || tapPending) ? 1.f : 0.f;
                ah.thumbY = scrollDy;
            }
        } else if (showVirtualCtrl) {
            // Render BOTH Left & Right 3D Controllers + Controller Hands simultaneously in Mobile Controller HUD mode!
            Q4 aimOff = aimMode ? qmul(qaxis(v3(0, 1, 0), G.phoneAimYaw), qaxis(v3(1, 0, 0), G.phoneAimPitch)) : Q4{0, 0, 0, 1};
            Q4 aimHeadQ = qmul(headQ, aimOff);
            V3 targetPt = add(headP, qrot(aimHeadQ, v3(0.f, 0.f, -1.65f)));
            for (int hi = 0; hi < 2; hi++) {
                Hand &hh = G.hands[hi];
                float sideX = (hi == 0) ? -0.23f : 0.23f;
                V3 ctrlPos = add(headP, qrot(headQ, v3(sideX, -0.22f, -0.40f)));
                V3 tgt = (hi == G.activeHand) ? targetPt : add(headP, qrot(headQ, v3(sideX * 0.85f, -0.10f, -1.55f)));
                V3 aimD = norm(sub(tgt, ctrlPos));
                float ayaw = atan2f(-aimD.x, -aimD.z);
                float apitch = asinf(std::max(-1.f, std::min(1.f, aimD.y)));
                Q4 aimQ = qmul(qaxis(v3(0, 1, 0), ayaw), qaxis(v3(1, 0, 0), apitch));
                hh.gripValid = true;
                hh.ctrlAimValid = true;
                hh.aimValid = true;
                hh.ctrlAimPos = ctrlPos;
                hh.ctrlAimRot = aimQ;
                hh.aimPos = ctrlPos;
                hh.aimRot = aimQ;
                float trigV = (hi == 0) ? (btnTrigL ? 1.f : 0.f) : ((hwTrigger || btnTrig || btnA) ? 1.f : 0.f);
                float gripV = (hi == 0) ? (btnGripL ? 1.f : 0.f) : (btnGrip ? 1.f : 0.f);
                hh.trigger = trigV;
                hh.squeeze = gripV;
                hh.thumbX = (hi == 0) ? moveX : lookX;
                float stickScroll = (hi == 1 && !aimMode && fabsf(lookY) > 0.12f) ? lookY : 0.f;
                hh.thumbY = (hi == 0) ? moveY : (fabsf(scrollDy) > 0.001f ? scrollDy : (fabsf(scrollBtn) > 0.01f ? scrollBtn : stickScroll));
                hh.press[1] = (hi == 1 && btnA) ? 1.f : 0.f;
                hh.press[2] = (hi == 1 && btnB) ? 1.f : 0.f;
                hh.press[5] = trigV;
                hh.press[6] = gripV;
                hh.touch[3] = (trigV > 0.05f) ? 1.f : 0.f;
            }
        } else {
            ah.aimPos = headP;
            ah.aimRot = headQ;
            ah.trigger = anyCtrlTrigger ? 1.f : 0.f;
            ah.thumbY = 0.f;
        }
    }
    if (camHandActive || (showVirtualCtrl && !usingTouchPanel)) {
        updateControllerHands(dt);
    }

    // Raycast panels & handle phone panel drag (via GRAB button or bottom grab bar)
    Laser laser{false, {}, {}, false, false, {0, 0, 0, 1}, 0.f};
    Hand &ah = G.hands[G.activeHand];
    int hitPanel = -1;
    float hx = 0, hy = 0, bestYaw = 0;
    V3 hitPos{};
    static int phDragPanel = -1;
    static float phDragDist = 1.4f;
    static V3 phDragLocalU = {0, 0, 0};

    if (G.shell[S_LASER] > 0.5f && ah.aimValid) {
        V3 o = ah.aimPos, d = qrot(ah.aimRot, v3(0, 0, -1));
        raycastPhonePanels(o, d, hitPanel, hx, hy, hitPos, bestYaw, ah.trigger > 0.6f ? 1 : 0);

        // Continue or release active phone window/dock drag
        if (phDragPanel >= 0) {
            if (!anyCtrlGrip && ah.squeeze <= 0.55f && ah.trigger <= 0.4f) {
                phDragPanel = -1;
            } else {
                Panel &P = G.panels[phDragPanel];
                V3 pt = add(o, mul(d, phDragDist));
                V3 toE = sub(headP, pt);
                float dyaw = atan2f(toE.x, toE.z);
                float xz = hypotf(toE.x, toE.z);
                float dpitch = std::max(-0.45f, std::min(0.45f, -atan2f(toE.y, std::max(0.1f, xz))));
                Q4 nRot = qmul(qaxis(v3(0, 1, 0), dyaw), qaxis(v3(1, 0, 0), dpitch));
                if (phDragPanel == P_DOCK) {
                    layoutUi(headP, nRot, gUiSc, false);
                } else {
                    P.tpos = sub(pt, qrot(nRot, mul(phDragLocalU, P.scale)));
                    P.trot = nRot;
                }
            }
        } else if ((anyCtrlGrip || (camHandActive && ah.squeeze > 0.72f)) && hitPanel >= 0 && hitPanel != P_BOOT && hitPanel != P_TOAST) {
            phDragPanel = hitPanel;
            phDragDist = std::max(0.65f, len(sub(hitPos, o)));
            Panel &P = G.panels[phDragPanel];
            phDragLocalU = mul(qrot(qconj(P.rot), sub(hitPos, P.pos)), 1.f / std::max(0.01f, P.scale));
        }

        // VR Box optional Gaze Dwell-Click: steady gaze on a panel button for 1.05s automatically clicks!
        if (vrBox && !camHandActive && gazeClickOn && hitPanel >= 0 && !anyCtrlTrigger && !touchActive) {
            if (hitPanel != G.gazeDwellPanel || hypotf(hx - G.gazeDwellX, hy - G.gazeDwellY) > 54.f) {
                G.gazeDwellPanel = hitPanel;
                G.gazeDwellX = hx;
                G.gazeDwellY = hy;
                G.gazeDwellStartMs = nowMs;
                G.gazeDwellFired = false;
                G.gazeDwellFrac = 0.f;
            } else if (!G.gazeDwellFired) {
                double elapsed = nowMs - G.gazeDwellStartMs;
                G.gazeDwellFrac = std::max(0.f, std::min(1.f, (float) ((elapsed - 160.0) / 900.0)));
                if (elapsed >= 1060.0) {
                    G.gazeDwellFired = true;
                    gazeClickPulse = 2; // 2 frames trigger down, then clean release next frame!
                }
            }
        } else {
            G.gazeDwellPanel = -1;
            G.gazeDwellFired = false;
            G.gazeDwellFrac = 0.f;
        }
        if (gazeClickPulse > 0) {
            ah.trigger = 1.f;
            gazeClickPulse--;
        }

        // Pinch / trigger anti-slip lock on mobile hands so pinching never slips off a button!
        static int phRayLockPanel = -1;
        static float phRayLockPx = 0.f, phRayLockPy = 0.f;
        float phPinchVal = camHandActive ? std::max(ah.trigger, HT[G.activeHand].pinchStrength) : ah.trigger;
        if (camHandActive && hitPanel >= 0 && phPinchVal > 0.30f) {
            if (phRayLockPanel != hitPanel) {
                phRayLockPanel = hitPanel;
                phRayLockPx = hx;
                phRayLockPy = hy;
            } else if (hypotf(hx - phRayLockPx, hy - phRayLockPy) <= 44.f) {
                hx = phRayLockPx;
                hy = phRayLockPy;
            } else {
                phRayLockPx = hx;
                phRayLockPy = hy;
            }
        } else {
            phRayLockPanel = -1;
        }

        if (camHandActive || (showVirtualCtrl && !usingTouchPanel)) {
            float tgtFill = std::max(0.f, std::min(1.f, (phPinchVal - 0.03f) / 0.57f));
            float fRate = (tgtFill > gCurFillAnim) ? 28.f : 22.f;
            gCurFillAnim += (tgtFill - gCurFillAnim) * (1.f - expf(-dt * fRate));
            laser.show = true;
            laser.a = o;
            laser.hit = hitPanel >= 0 || stHit.i >= 0;
            laser.active = ah.trigger > 0.6f || btnGrip;
            laser.trigger = gCurFillAnim;
            laser.dotAlpha = laser.hit ? 1.f : 0.f;
            laser.b = laser.hit ? hitPos : add(o, mul(d, 0.36f));
            if (stHit.i >= 0) laser.hitRot = stHit.rot;
            else if (hitPanel >= 0) laser.hitRot = qmul(G.panels[hitPanel].rot, qaxis(v3(0, 1, 0), bestYaw));
        } else if (vrBox) {
            // Crisp VR Box center gaze reticle (hollow ring dot, zero distracting nose beam!)
            laser.show = true;
            laser.directTouch = true;
            laser.a = o;
            laser.hit = hitPanel >= 0 || stHit.i >= 0;
            laser.active = ah.trigger > 0.6f;
            laser.trigger = std::max(ah.trigger, G.gazeDwellFrac);
            laser.dtProx = std::max(0.35f, 0.35f + G.gazeDwellFrac * 0.65f);
            laser.dotAlpha = laser.hit ? 0.96f : 0.38f;
            laser.b = laser.hit ? hitPos : add(o, mul(d, 1.55f));
            laser.hitRot = stHit.i >= 0 ? stHit.rot : laser.hit ? qmul(G.panels[hitPanel].rot, qaxis(v3(0, 1, 0), bestYaw)) : headQ;
        }
    }

    // Mobile Teleport button (TP): hold to aim real environment arc, release to teleport with swoosh!
    gTpBlink = std::max(0.f, gTpBlink - dt / 0.18f);
    if (btnTp && envAlpha > 0.5f && phDragPanel < 0) {
        gTpAiming = true;
        gTpValid = false;
        gTpHitWall = false;
        gTpNormal = v3(0, 1, 0);
        V3 tpO = showVirtualCtrl ? ah.aimPos : add(headP, qrot(headQ, v3(0.f, -0.18f, -0.20f)));
        V3 tpD = qrot(headQ, v3(0, 0, -1));
        V3 rawPts[52]; int rawN = 0;
        float tpSpd = 8.8f + std::max(0.f, tpD.y) * 4.8f;
        V3 vel = mul(tpD, tpSpd), cur = tpO;
        rawPts[rawN++] = cur;
        const float stepDt = 0.042f;
        bool ended = false;
        for (int s = 1; s < 50 && rawN < 52; s++) {
            V3 nxt = v3(cur.x + vel.x * stepDt, cur.y + vel.y * stepDt - 0.5f * 9.8f * stepDt * stepDt, cur.z + vel.z * stepDt);
            vel.y -= 9.8f * stepDt;
            V3 p0Env = add(cur, gHomeWalk), p1Env = add(nxt, gHomeWalk);
            float wt = 2.f; V3 whP{}, whN{0, 1, 0};
            bool hitW = gEnv.rayWall(p0Env, p1Env, wt, whP, whN);
            float ft = 2.f; V3 fhP{}, fhN{0, 1, 0};
            bool hitF = false;
            if (!gEnv.navFloors.empty()) {
                if (p1Env.y <= p0Env.y + 0.02f) hitF = gEnv.rayFloor(p0Env, p1Env, ft, fhP, fhN);
            } else if (p1Env.y <= 0.0f && p0Env.y > 0.0f) {
                ft = p0Env.y / std::max(1e-4f, p0Env.y - p1Env.y);
                fhP = v3(p0Env.x + (p1Env.x - p0Env.x) * ft, 0.f, p0Env.z + (p1Env.z - p0Env.z) * ft);
                hitF = hypotf(fhP.x, fhP.z) <= 18.f;
            }
            if (hitW && (!hitF || wt < ft)) {
                gTpDest = sub(whP, gHomeWalk); gTpNormal = whN; gTpHitWall = true; gTpValid = false;
                rawPts[rawN++] = gTpDest; ended = true; break;
            }
            if (hitF) {
                gTpDest = sub(fhP, gHomeWalk); gTpDestEnvY = fhP.y; gTpNormal = fhN;
                gTpValid = (fabsf(fhP.y - gHomeWalk.y) <= 2.4f) && hypotf(fhP.x, fhP.z) <= 28.f;
                rawPts[rawN++] = gTpDest; ended = true; break;
            }
            if (p1Env.y < -2.2f) {
                gTpDest = nxt; gTpValid = false; rawPts[rawN++] = gTpDest; ended = true; break;
            }
            cur = nxt; rawPts[rawN++] = cur;
        }
        if (!ended && rawN > 0) { gTpDest = rawPts[rawN - 1]; gTpValid = false; }
        float cumS[52] = {0.f};
        for (int i = 1; i < rawN; i++) cumS[i] = cumS[i - 1] + len(sub(rawPts[i], rawPts[i - 1]));
        float totalS = rawN > 1 ? cumS[rawN - 1] : 0.f;
        if (rawN >= 2 && totalS > 0.05f) {
            const int RS = 28; gTpArcN = RS; int j = 0;
            for (int i = 0; i < RS; i++) {
                float targetS = totalS * (float) i / (float) (RS - 1);
                while (j + 1 < rawN - 1 && cumS[j + 1] < targetS) j++;
                float segL = std::max(1e-5f, cumS[j + 1] - cumS[j]);
                float frac = std::max(0.f, std::min(1.f, (targetS - cumS[j]) / segL));
                gTpArc[i] = add(rawPts[j], mul(sub(rawPts[j + 1], rawPts[j]), frac));
                gTpArcS[i] = targetS;
            }
        } else gTpArcN = 0;
    } else if (gTpAiming) {
        if (gTpValid) {
            gHomeWalk = v3(gHomeWalk.x + (gTpDest.x - headP.x),
                           std::max(-2.0f, std::min(3.5f, gTpDestEnvY)),
                           gHomeWalk.z + (gTpDest.z - headP.z));
            gTpBlink = 1.0f;
            if (G.mMirrorClick) { G.env->CallVoidMethod(G.activity, G.mMirrorClick, (jint) 4); jniCheck(); }
        }
        gTpAiming = false; gTpValid = false; gTpHitWall = false; gTpArcN = 0;
    }

    static bool prevTouchScrolling = false;
    bool cancelClickForScroll = touchScrolling && !prevTouchScrolling;
    prevTouchScrolling = touchScrolling;
    float sx = hx, sy = hy;
    const bool guardTook = tickGuard(dt, headP, true, G.hands, G.activeHand, hitPanel >= 0 || phDragPanel >= 0 || touchScrolling, camHandActive || (showVirtualCtrl && !usingTouchPanel));
    const int ptrPanel = steamPointer(stHit, (cancelClickForScroll || phDragPanel >= 0) ? -1 : hitPanel, sx, sy);
    jint pr = G.env->CallIntMethod(G.activity, G.mPointer, ptrPanel, sx, sy,
                         (jboolean) (!cancelClickForScroll && phDragPanel < 0 && !guardTook && ah.trigger > 0.6f), ah.thumbY);
    jniCheck();
    if ((pr & 4) && phDragPanel < 0 && ah.aimValid && ah.trigger > 0.4f) {
        int gp = (pr >> 8) & 0xFF;
        if (gp < NP) {
            V3 o = ah.aimPos, d = qrot(ah.aimRot, v3(0, 0, -1));
            float dd, px, py; V3 hp;
            if (rayPanel(G.panels[gp], o, d, dd, px, py, hp)) {
                phDragPanel = gp;
                phDragDist = std::max(0.65f, dd);
                Panel &P = G.panels[gp];
                phDragLocalU = mul(qrot(qconj(P.rot), sub(hp, P.pos)), 1.f / std::max(0.01f, P.scale));
            }
        }
    }

    {
        float k = 1 - expf(-dt * 12);
        for (int i = 0; i < NP; i++) {
            Panel &Pn = G.panels[i];
            Pn.pos = add(Pn.pos, mul(sub(Pn.tpos, Pn.pos), k));
            Pn.rot = qnlerp(Pn.rot, Pn.trot, k);
            Pn.scale += (Pn.tscale - Pn.scale) * k;
        }
    }
    uploadPanels();

    float envDraw = envAlpha * gEnvFade;
    if (envDraw > 0.001f) gEnv.animate(G.envTime);
    if (gEnvCur == 11) tickFrameEnv(dt);
    float eeRawPh = G.shell[S_EE_STATE];
    bool ee2PhOn = (eeRawPh >= 9.5f);
    int eeStatePh = ee2PhOn ? 0 : (int) floorf(eeRawPh);
    static int prevEePh = 0;
    static bool prevEe2Ph = false;
    if (eeStatePh <= 0 && !ee2PhOn) maybeRenderAvatarPortrait();
    if (ee2PhOn) {
        if (!gEntity01Tried) { gEntity01Tried = true; gEntity01.load("entity01", 256); }
        if (!prevEe2Ph) {
            V3 f = qrot(headQ, v3(0, 0, -1));
            V3 fh = v3(f.x, 0.f, f.z);
            if (len(fh) < 1e-3f) fh = v3(0, 0, -1); else fh = norm(fh);
            gEntity01Pos = v3(headP.x, 0.f, headP.z);
            gEntity01Yaw = atan2f(-fh.x, -fh.z);
        }
        if (gEntity01.loaded) {
            double tAnim = std::max(0.0, std::min(18.44, (double) (eeRawPh - 10.0f)));
            gEntity01.animate(tAnim);
        }
    } else if (eeStatePh > 0) {
        gMetaAv.load(29);
        gMetaAv.updateCreepyEntityPose(headP, headQ, dt, eeStatePh, prevEePh == 0);
    }
    prevEePh = eeStatePh;
    prevEe2Ph = ee2PhOn;
    float shTgt = G.shell[S_STORE_HERO] > 0.5f ? 1.f : 0.f;
    gStoreHeroAlpha += (shTgt - gStoreHeroAlpha) * (1.f - expf(-dt * 10.f));
    float farZ = std::max(600.f, std::min(80000.f, gEnv.radius * 1.2f));

    gHeadNow.p = headP;
    gHeadNow.q = headQ;
    tickGpuLayer();
    // Latch live Phone Camera AR Passthrough frame if active
    float ptMat[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    bool ptFrameReady = false;
    if (phonePtOn && G.phonePtTex != 0 && G.mPhonePtTick && G.xrMatArr) {
        ptFrameReady = (G.env->CallBooleanMethod(G.activity, G.mPhonePtTick, G.xrMatArr) == JNI_TRUE);
        jniCheck();
        if (ptFrameReady) G.env->GetFloatArrayRegion(G.xrMatArr, 0, 16, ptMat);
    }

    if (G.shell[S_BOOT] > 0.001f) {
        Home hb = {add(headP, qrot(headQ, v3(0, 0, -2.0f))), headQ, 1.0f};
        setPose(G.panels[P_BOOT], hb);
        setTarget(G.panels[P_BOOT], hb);
        G.bootPlaced = true;
    }
    float phWs = (G.shell[S_WORLD_SCALE] > 0.05f) ? std::max(0.1f, std::min(10.0f, G.shell[S_WORLD_SCALE])) : 1.0f;
    float phInvWs = 1.0f / phWs;

    auto drawEyeScene = [&](V3 ep, Q4 eq) {
        M4 proj = projFov(fovL, fovR, fovU, fovD, 0.05f, farZ);
        M4 vp = mmul(proj, viewFromPose(ep, eq));
        V3 epW = (fabsf(phWs - 1.0f) > 0.005f) ? mul(ep, phInvWs) : ep;
        M4 vpW = (fabsf(phWs - 1.0f) > 0.005f) ? mmul(proj, viewFromPose(epW, eq)) : vp;
        if (phonePtOn && ptFrameReady && G.phonePtTex != 0) {
            // Real Phone Camera AR Passthrough background behind floating 3D Quest windows & hands!
            glDisable(GL_DEPTH_TEST);
            glDepthMask(GL_FALSE);
            glDisable(GL_BLEND);
            glUseProgram(progXr);
            glUniformMatrix4fv(uXrMat, 1, GL_FALSE, ptMat);
            glUniform4f(uXrUvBox, 0.f, 0.f, 1.f, 1.f);
            glUniform1i(uXrTex, 0);
            glUniform1i(uXrLin, 0);
            float rv[8];
            { std::lock_guard<std::mutex> lk(gRoomView.mtx); memcpy(rv, gRoomView.f, sizeof rv); }
            const bool room = isSteamUi() && rv[0] > .5f;
            glUniform4f(uXrRoom, room ? rv[0] : 0.f, rv[4], rv[5], 0.f);
            glUniform4f(uXrRoomTint, rv[1], rv[2], rv[3], 1.f);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_EXTERNAL_OES, G.phonePtTex);
            glBindVertexArray(quadVao);
            glDrawArrays(GL_TRIANGLES, 0, 6);
            glUniform4f(uXrRoom, 0.f, 0.f, 0.f, 0.f);
            glBindVertexArray(0);
            glBindTexture(GL_TEXTURE_EXTERNAL_OES, 0);
            glEnable(GL_DEPTH_TEST);
            glDepthMask(GL_TRUE);
        } else if (envDraw > 0.001f) {
            int phSky = isV57Ui() ? skyboxIdxUi() : 0;
            if (phSky == 7) ensureCustomSkyboxTex(phSky, skyboxGenUi());
            if (phSky > 0) drawCustomSkybox(vpW, epW, phSky, envDraw, G.envTime);
            M4 vpEnv = (len(gHomeWalk) > 1e-4f)
                    ? mmul(vpW, trs(mul(gHomeWalk, -1.f), {0, 0, 0, 1}, v3(1, 1, 1))) : vpW;
            int envSt = (gEnvCur == 8) ? 1 : (gEnvCur == 7) ? 2 : (gEnvCur == 11) ? 3 : 0;
            if (!(gEnvCur == 11 && drawFrameEnv(vpW, epW, envDraw)))
                gEnv.draw(vpEnv, envDraw, phSky > 0, epW, envSt);
            if (gTpAiming) drawTeleportArc(vpW, epW);
            if (ee2PhOn && gEntity01.loaded) {
                M4 vpEnt = mmul(vpW, trs(gEntity01Pos, qaxis(v3(0, 1, 0), gEntity01Yaw), v3(1, 1, 1)));
                gEntity01.draw(vpEnt, envDraw, false, epW, 4);
            } else if (eeStatePh > 0 && gMetaAv.vao != 0) {
                drawMetaAvatarMesh(vpW, epW, false);
            }
            glDepthMask(GL_TRUE);
            glClear(GL_DEPTH_BUFFER_BIT);
        }
        bool drawMobCtrls = camHandActive || (showVirtualCtrl && !usingTouchPanel);
        drawGuard(vp, 0.f, false);
        if (drawMobCtrls) {
            drawControllers(vp, ep, 1.f);
        }
        drawPanels(vp, ep);
        if (drawMobCtrls && G.shell[S_VOID] < 0.5f) {
            // Render crisp controller-holding hands gripping BOTH 3D controllers (pinch pulls trigger smoothly!)
            drawControllerHands(vp, ep, 1.f, (phonePtOn && ptFrameReady) ? 1.f : 0.f);
        }
        drawGuard(vp, 0.f, true);
        drawLaser(vp, ep, laser);
        if (G.shell[S_NIGHT] > 0.5f) drawNightTint();
        int cf = (int) lroundf(G.shell[S_COLOR_FILTER]);
        if (cf > 0) drawColorFilter(cf);
        float phFade = std::max(std::max(G.shell[S_FADE], gTpBlink * 0.72f), gDim);
        if (phFade > 0.003f) drawBlackFade(phFade);
    };

    if (vrBox) {
        int ew = std::max(256, G.winW / 2), eh = std::max(256, G.winH);
        ensurePhoneEyeBuffers(ew, eh);
        float halfIpd = std::max(0.025f, std::min(0.038f, ipdMm * 0.0005f));
        float lensShift = (ipdMm - 63.f) * 0.0045f;
        for (int e = 0; e < 2; e++) {
            glBindFramebuffer(GL_FRAMEBUFFER, G.phoneEyeFbo[e]);
            glViewport(0, 0, ew, eh);
            glEnable(GL_DEPTH_TEST);
            glDepthFunc(GL_LEQUAL);
            glDepthMask(GL_TRUE);
            glDisable(GL_CULL_FACE);
            glDisable(GL_BLEND);
            if (G.shell[S_BOOT] > 0.001f && envDraw <= 0.001f) glClearColor(0, 0, 0, 1);
            else glClearColor(0.02f, 0.025f, 0.03f, 1.f);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            V3 ep = add(headP, qrot(headQ, v3(e == 0 ? -halfIpd : halfIpd, 0.f, 0.f)));
            drawEyeScene(ep, headQ);
        }
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, G.winW, G.winH);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glUseProgram(progVrBox);
        glUniform1i(uVbTex, 0);
        glUniform1f(uVbAspect, (float) ew / (float) eh);
        glUniform2f(uVbDistort, vrDistort, vrDistort2);
        glUniform2f(uVbLensOpt, vrLensScale, vrLensShape);
        glActiveTexture(GL_TEXTURE0);
        glBindVertexArray(quadVao);
        for (int e = 0; e < 2; e++) {
            glViewport(e * ew, 0, ew, eh);
            glUniform3f(uVbShift, e == 0 ? lensShift : -lensShift, e == 0 ? -1.f : 1.f, vrVertShift);
            glBindTexture(GL_TEXTURE_2D, G.phoneEyeTex[e]);
            glDrawArrays(GL_TRIANGLES, 0, 6);
        }
        glBindVertexArray(0);
        glEnable(GL_DEPTH_TEST);
    } else {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, G.winW, G.winH);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDepthMask(GL_TRUE);
        glDisable(GL_CULL_FACE);
        glDisable(GL_BLEND);
        if (G.shell[S_BOOT] > 0.001f && envDraw <= 0.001f) glClearColor(0, 0, 0, 1);
        else glClearColor(0.02f, 0.025f, 0.03f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        drawEyeScene(headP, headQ);
    }
    if (!eglSwapBuffers(G.display, G.surface)) {
        EGLint err = eglGetError();
        if (err == EGL_BAD_SURFACE && G.app && G.app->window) {
            createPhoneWindowSurface(G.app->window);
        }
    }
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeSetStoreHero(
        JNIEnv *env, jobject, jintArray rgba, jint w, jint h) {
    if (!rgba || w <= 0 || h <= 0) return;
    jsize n = env->GetArrayLength(rgba);
    if (n < w * h) return;
    std::lock_guard<std::mutex> lk(gStoreHeroMtx);
    gStoreHeroPending.resize((size_t) w * (size_t) h);
    env->GetIntArrayRegion(rgba, 0, w * h, (jint *) gStoreHeroPending.data());
    gStoreHeroPendW = w;
    gStoreHeroPendH = h;
    gStoreHeroDirty = true;
}

/** Steam Frame's room: mode (0 off, 1 aurora, 2 picture), 4 colours, turn, speed, height, brightness, shafts, rainbow speed, room brightness, floor, dome. */
extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeSetFrameEnv(JNIEnv *env, jclass, jfloatArray f) {
    if (!f || env->GetArrayLength(f) < 24) return;
    std::lock_guard<std::mutex> lk(gFrameEnv.mtx);
    env->GetFloatArrayRegion(f, 0, 24, gFrameEnv.want);
}

/** A window of the Steam interface is picked up: number, hand (2 left, 3 right), place, turn (w x y z), nearest, furthest, faces the head, smoothing, stick. */
extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeSteamGrab(JNIEnv *env, jclass, jfloatArray f) {
    if (!f || env->GetArrayLength(f) < 14) return;
    std::lock_guard<std::mutex> lk(gGrab.mx);
    env->GetFloatArrayRegion(f, 0, 14, gGrab.in);
    gGrab.fresh = true;
}
/** It was let go: where it is now (place, turn) and over how many frames it was carried. */
extern "C" JNIEXPORT jfloatArray JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeSteamGrabEnd(JNIEnv *env, jclass, jint id) {
    std::lock_guard<std::mutex> lk(gGrab.mx);
    if (gGrab.fresh || !gGrab.live || gGrab.id != id) { gGrab.fresh = false; return nullptr; }
    gGrab.held = false; gGrab.ended = true;
    const float o[8] = {gGrab.p.x, gGrab.p.y, gGrab.p.z, gGrab.q.w, gGrab.q.x, gGrab.q.y, gGrab.q.z, (float) gGrab.frames};
    jfloatArray a = env->NewFloatArray(8);
    if (a) env->SetFloatArrayRegion(a, 0, 8, o);
    return a;
}

/** Room View: 0 off / 1 tinted / 2 own colours, r, g, b, picture strength, edges. */
extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeSetDim(JNIEnv *, jclass, jfloat s) { gDimAfter = s; }

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeSetRoomView(JNIEnv *env, jclass, jfloatArray f) {
    if (!f || env->GetArrayLength(f) < 6) return;
    std::lock_guard<std::mutex> lk(gRoomView.mtx);
    env->GetFloatArrayRegion(f, 0, 6, gRoomView.f);
    gRoomView.rev = (gRoomView.rev + 1) & 0xFFFF;
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeSetFrameSky(JNIEnv *env, jclass, jintArray rgba, jint w, jint h) {
    if (!rgba || w <= 0 || h <= 0 || env->GetArrayLength(rgba) < w * h) return;
    std::vector<uint32_t> v((size_t) w * h);
    env->GetIntArrayRegion(rgba, 0, w * h, (jint *) v.data());
    for (auto &c : v) c = (c & 0xFF00FF00u) | ((c >> 16) & 0xFFu) | ((c & 0xFFu) << 16);
    std::lock_guard<std::mutex> lk(gFrameEnv.mtx);
    gFrameEnv.pix.swap(v); gFrameEnv.pw = w; gFrameEnv.ph = h; gFrameEnv.row = 0; gFrameEnv.pixNew = true;
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeSetVrBox(JNIEnv *, jobject, jboolean on) {
    std::lock_guard<std::mutex> lk(G.phoneMtx);
    G.vrBoxMode = on;
    if (on) {
        G.phoneGyroOn = true;
        G.phoneGyroZeroed = false;
        G.phoneYaw = 0.f;
        G.phonePitch = 0.f;
    }
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeSetPhoneGyro(JNIEnv *, jobject, jboolean on) {
    std::lock_guard<std::mutex> lk(G.phoneMtx);
    G.phoneGyroOn = on;
    if (on) {
        G.phoneGyroZeroed = false;
        G.phonePitch = 0.f;
    }
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeSetDisplayRotation(JNIEnv *, jobject, jint rot) {
    std::lock_guard<std::mutex> lk(G.phoneMtx);
    if (G.phoneDisplayRot != rot) {
        G.phoneDisplayRot = rot;
        G.phoneGyroZeroed = false;
    }
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeSetVrBoxGazeClick(JNIEnv *, jobject, jboolean on) {
    std::lock_guard<std::mutex> lk(G.phoneMtx);
    G.vrBoxGazeClick = on;
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeSetVrBoxIpd(JNIEnv *, jobject, jfloat ipdMm) {
    std::lock_guard<std::mutex> lk(G.phoneMtx);
    G.vrBoxIpdMm = std::max(52.f, std::min(76.f, ipdMm));
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeSetVrBoxOptics(
        JNIEnv *, jobject, jfloat ipdMm, jfloat k1, jfloat k2, jfloat lensScale, jfloat vertShift, jfloat lensShape, jfloat eyeFovRad) {
    std::lock_guard<std::mutex> lk(G.phoneMtx);
    G.vrBoxIpdMm = std::max(52.f, std::min(76.f, ipdMm));
    G.vrBoxDistort = std::max(0.f, std::min(0.40f, k1));
    G.vrBoxDistort2 = std::max(0.f, std::min(0.25f, k2));
    G.vrBoxLensScale = std::max(0.55f, std::min(1.35f, lensScale));
    G.vrBoxVertShift = std::max(-0.22f, std::min(0.22f, vertShift));
    G.vrBoxLensShape = std::max(0.f, std::min(1.f, lensShape));
    G.vrBoxEyeFov = std::max(0.58f, std::min(1.08f, eyeFovRad));
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativePhoneHwTrigger(JNIEnv *, jobject, jboolean down) {
    std::lock_guard<std::mutex> lk(G.phoneMtx);
    G.phoneHwTrigger = down;
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeSetPhoneCtrlUi(JNIEnv *, jobject, jboolean on) {
    std::lock_guard<std::mutex> lk(G.phoneMtx);
    G.phoneCtrlUi = on;
    if (!on) { G.phoneAimYaw = 0.f; G.phoneAimPitch = 0.f; }
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeSetPhoneAimMode(JNIEnv *, jobject, jboolean aimMode) {
    std::lock_guard<std::mutex> lk(G.phoneMtx);
    G.phoneAimMode = aimMode;
    if (!aimMode) { G.phoneAimYaw = 0.f; G.phoneAimPitch = 0.f; }
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativePhoneScrollBtn(JNIEnv *, jobject, jfloat dir) {
    std::lock_guard<std::mutex> lk(G.phoneMtx);
    G.phoneScrollBtn = dir;
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativePhoneMoveStick(JNIEnv *, jobject, jfloat x, jfloat y) {
    std::lock_guard<std::mutex> lk(G.phoneMtx);
    G.phoneMoveX = std::max(-1.f, std::min(1.f, x));
    G.phoneMoveY = std::max(-1.f, std::min(1.f, y));
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativePhoneLookStick(JNIEnv *, jobject, jfloat x, jfloat y) {
    std::lock_guard<std::mutex> lk(G.phoneMtx);
    G.phoneLookX = std::max(-1.f, std::min(1.f, x));
    G.phoneLookY = std::max(-1.f, std::min(1.f, y));
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativePhoneButtons(
        JNIEnv *, jobject, jboolean trig, jboolean grip, jboolean btnA, jboolean btnB, jboolean tpHold) {
    std::lock_guard<std::mutex> lk(G.phoneMtx);
    G.phoneBtnTrig = trig;
    G.phoneBtnGrip = grip;
    G.phoneBtnA = btnA;
    G.phoneBtnB = btnB;
    G.phoneBtnTp = tpHold;
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativePhoneButtonsEx(
        JNIEnv *, jobject, jboolean trigR, jboolean trigL, jboolean gripR, jboolean gripL, jboolean btnA, jboolean btnB, jboolean tpHold) {
    std::lock_guard<std::mutex> lk(G.phoneMtx);
    G.phoneBtnTrig = trigR;
    G.phoneBtnTrigL = trigL;
    G.phoneBtnGrip = gripR;
    G.phoneBtnGripL = gripL;
    G.phoneBtnA = btnA;
    G.phoneBtnB = btnB;
    G.phoneBtnTp = tpHold;
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeSetPhoneCamHands(JNIEnv *, jobject, jboolean on) {
    std::lock_guard<std::mutex> lk(G.phoneMtx);
    G.phoneCamHands = on;
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativePhoneRecenter(JNIEnv *, jobject) {
    std::lock_guard<std::mutex> lk(G.phoneMtx);
    G.phoneYaw = 0.f;
    G.phonePitch = 0.f;
    G.phoneAimYaw = 0.f;
    G.phoneAimPitch = 0.f;
    G.phoneGyroZeroed = false;
    G.needRecenter = true;
}

static void handlePhoneTouchImpl(int action, float nx, float ny, int pointers) {
    std::lock_guard<std::mutex> lk(G.phoneMtx);
    double now = upMs();
    G.phoneTouchPointers = pointers;
    if (action == 0) { // DOWN
        G.phoneTouching = true;
        G.phoneDragLook = (pointers >= 2);
        G.phoneTouchScrolling = false;
        G.phoneReleaseHold = false;
        G.phoneDownChecked = (pointers >= 2); // 2-finger touch immediately looks around
        G.phoneTouchOnPanel = false;
        G.phoneOnSteam = false;
        G.phoneDownX = G.phoneLastX = nx;
        G.phoneDownY = G.phoneLastY = ny;
        G.phoneTouchX = nx;
        G.phoneTouchY = ny;
        G.phoneDownMs = now;
    } else if (action == 3) { // POINTER_DOWN / POINTER_UP: re-anchor without camera jump!
        G.phoneLastX = nx;
        G.phoneLastY = ny;
        G.phoneTouchX = nx;
        G.phoneTouchY = ny;
        if (pointers >= 2 && !G.phoneDragLook) {
            G.phoneDragLook = true;
            G.phoneTouchScrolling = false;
        }
    } else if (action == 2) { // MOVE
        float dx = nx - G.phoneLastX;
        float dy = ny - G.phoneLastY;
        G.phoneLastX = nx;
        G.phoneLastY = ny;
        G.phoneTouchX = nx;
        G.phoneTouchY = ny;
        if (pointers >= 2 && !G.phoneDragLook) {
            G.phoneDragLook = true;
            G.phoneTouchScrolling = false;
        }
        float moved = hypotf(nx - G.phoneDownX, ny - G.phoneDownY);
        if (!G.vrBoxMode && !G.phoneDragLook && !G.phoneTouchScrolling && !G.phoneOnSteam && G.phoneDownChecked && moved > 0.022f) {
            if (G.phoneTouchOnPanel) {
                // Vertical drag on a UI panel scrolls smoothly; mostly-horizontal drag looks around
                if (fabsf(ny - G.phoneDownY) >= fabsf(nx - G.phoneDownX) * 0.70f) {
                    G.phoneTouchScrolling = true;
                } else {
                    G.phoneDragLook = true;
                }
            } else {
                G.phoneDragLook = true;
            }
        }
        if (G.phoneTouchScrolling) {
            G.phoneScrollDy = std::max(-0.85f, std::min(0.85f, G.phoneScrollDy + dy * 11.f));
        } else if (G.phoneDragLook) {
            // Natural 1:1 world-grab drag on BOTH axes (finger right -> world right, finger down -> world down!)
            float sign = G.phoneInvertDrag ? -1.f : 1.f;
            G.phoneYaw += dx * 2.15f * G.phoneGyroSens * sign;
            G.phonePitch = std::max(-1.2f, std::min(1.2f, G.phonePitch + dy * 1.55f * G.phoneGyroSens * sign));
        }
    } else { // UP / CANCEL
        if (G.phoneTouchOnPanel && !G.phoneDragLook && !G.phoneTouchScrolling) {
            G.phoneReleaseHold = true; // hold aim at exact release coords for 1 frame with trigger=false so click fires!
        } else if (!G.phoneDownChecked && !G.phoneDragLook && (now - G.phoneDownMs) < 420.0) {
            G.phoneTapPending = true;  // ultra-fast tap completed between render frames!
        } else if (G.vrBoxMode && !G.phoneDragLook && (now - G.phoneDownMs) < 420.0) {
            G.phoneTapPending = true;
        }
        G.phoneTouching = false;
        G.phoneDragLook = false;
        G.phoneTouchScrolling = false;
        G.phoneTouchX = nx;
        G.phoneTouchY = ny;
    }
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativePhoneTouch(JNIEnv *, jobject, jint action, jfloat nx, jfloat ny) {
    handlePhoneTouchImpl(action, nx, ny, 1);
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativePhoneTouchEx(JNIEnv *, jobject, jint action, jfloat nx, jfloat ny, jint pointers) {
    handlePhoneTouchImpl(action, nx, ny, pointers);
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativePhoneHandLandmarks(
        JNIEnv *env, jobject, jint handIdx, jboolean active,
        jfloat wx, jfloat wy, jfloat wz, jfloatArray lm63, jfloat pinch, jboolean is6Dof) {
    if (handIdx < 0 || handIdx > 1) return;
    float tmp[63] = {0};
    if (active && lm63 && env->GetArrayLength(lm63) >= 63) {
        env->GetFloatArrayRegion(lm63, 0, 63, tmp);
    }
    std::lock_guard<std::mutex> lk(G.phoneMtx);
    G.phoneCam[handIdx].valid = (bool) active;
    G.phoneCam[handIdx].is6Dof = (bool) is6Dof;
    G.phoneCam[handIdx].x = wx;
    G.phoneCam[handIdx].y = wy;
    G.phoneCam[handIdx].z = wz;
    G.phoneCam[handIdx].pinch = pinch;
    if (active) memcpy(G.phoneCam[handIdx].lm, tmp, sizeof(tmp));
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeSetVrBoxDistortion(JNIEnv *, jobject, jfloat k1) {
    std::lock_guard<std::mutex> lk(G.phoneMtx);
    G.vrBoxDistort = std::max(0.f, std::min(0.35f, k1));
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeSetPhoneGyroSens(JNIEnv *, jobject, jfloat sens) {
    std::lock_guard<std::mutex> lk(G.phoneMtx);
    G.phoneGyroSens = std::max(0.4f, std::min(2.4f, sens));
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeSetPhoneStanding(JNIEnv *, jobject, jboolean standing) {
    std::lock_guard<std::mutex> lk(G.phoneMtx);
    G.phoneStanding = (bool) standing;
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeSetPhoneLeftHanded(JNIEnv *, jobject, jboolean left) {
    std::lock_guard<std::mutex> lk(G.phoneMtx);
    G.phoneLeftHanded = (bool) left;
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeSetPhonePassthrough(JNIEnv *, jobject, jboolean on) {
    std::lock_guard<std::mutex> lk(G.phoneMtx);
    G.phonePassthrough = (bool) on;
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeSetPhoneInvertDrag(JNIEnv *, jobject, jboolean invert) {
    std::lock_guard<std::mutex> lk(G.phoneMtx);
    G.phoneInvertDrag = (bool) invert;
}

// ---------------------------------------------------------------- android glue
static void onCmd(android_app *app, int32_t cmd) {
    if (cmd == APP_CMD_INIT_WINDOW) {
        G.resumed = true;
        if (!G.xrMode && app->window && G.display != EGL_NO_DISPLAY && G.context != EGL_NO_CONTEXT) {
            createPhoneWindowSurface(app->window);
        }
        if (G.bootPlaced) G.needRecenter = true;
    } else if (cmd == APP_CMD_RESUME) {
        G.resumed = true;
        if (!G.xrMode && app->window && G.display != EGL_NO_DISPLAY && G.context != EGL_NO_CONTEXT
                && (G.surface == EGL_NO_SURFACE || G.surfaceIsPbuffer)) {
            createPhoneWindowSurface(app->window);
        }
        if (G.display != EGL_NO_DISPLAY && G.context != EGL_NO_CONTEXT && G.surface != EGL_NO_SURFACE) {
            eglMakeCurrent(G.display, G.surface, G.surface, G.context);
            if (!G.xrMode) eglSwapInterval(G.display, 1);
        }
        if (G.bootPlaced) G.needRecenter = true;
    } else if (cmd == APP_CMD_TERM_WINDOW) {
        if (!G.xrMode && G.display != EGL_NO_DISPLAY && G.surface != EGL_NO_SURFACE) {
            eglMakeCurrent(G.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            eglDestroySurface(G.display, G.surface);
            G.surface = EGL_NO_SURFACE;
            G.surfaceIsPbuffer = false;
        }
    } else if (cmd == APP_CMD_PAUSE) {
        G.resumed = false;
    }
}

static bool verifyApkSignatureNative() {
    static const uint8_t OBF[32] = {
        0x34, 0x87, 0xf0, 0xb2, 0xd1, 0x2e, 0x16, 0x5e,
        0xad, 0xa0, 0x28, 0xfb, 0xdf, 0x96, 0x03, 0xa1,
        0x71, 0xa2, 0xbc, 0xd6, 0x5b, 0x08, 0x15, 0xb6,
        0xe0, 0x05, 0x11, 0x79, 0xb0, 0xb6, 0x24, 0x4f
    };
    JNIEnv *e = G.env;
    if (!e || !G.activity) return false;
    bool ok = false;
    jclass actCls = e->GetObjectClass(G.activity);
    jmethodID mGetPm = e->GetMethodID(actCls, "getPackageManager", "()Landroid/content/pm/PackageManager;");
    jmethodID mGetPkg = e->GetMethodID(actCls, "getPackageName", "()Ljava/lang/String;");
    jobject pm = mGetPm ? e->CallObjectMethod(G.activity, mGetPm) : nullptr;
    jstring pkg = mGetPkg ? (jstring) e->CallObjectMethod(G.activity, mGetPkg) : nullptr;
    if (pm && pkg) {
        jclass pmCls = e->GetObjectClass(pm);
        jmethodID mPi = e->GetMethodID(pmCls, "getPackageInfo", "(Ljava/lang/String;I)Landroid/content/pm/PackageInfo;");
        // PackageManager.GET_SIGNING_CERTIFICATES = 0x08000000
        jobject pi = mPi ? e->CallObjectMethod(pm, mPi, pkg, (jint) 0x08000000) : nullptr;
        if (pi) {
            jclass piCls = e->GetObjectClass(pi);
            jfieldID fSi = e->GetFieldID(piCls, "signingInfo", "Landroid/content/pm/SigningInfo;");
            jobject si = fSi ? e->GetObjectField(pi, fSi) : nullptr;
            if (si) {
                jclass siCls = e->GetObjectClass(si);
                jmethodID mApk = e->GetMethodID(siCls, "getApkContentsSigners", "()[Landroid/content/pm/Signature;");
                jmethodID mHist = e->GetMethodID(siCls, "getSigningCertificateHistory", "()[Landroid/content/pm/Signature;");
                jmethodID ms[2] = {mApk, mHist};
                jclass mdCls = e->FindClass("java/security/MessageDigest");
                jmethodID mInst = mdCls ? e->GetStaticMethodID(mdCls, "getInstance", "(Ljava/lang/String;)Ljava/security/MessageDigest;") : nullptr;
                jmethodID mDig = mdCls ? e->GetMethodID(mdCls, "digest", "([B)[B") : nullptr;
                jstring alg = e->NewStringUTF("SHA-256");
                jobject md = (mInst && alg) ? e->CallStaticObjectMethod(mdCls, mInst, alg) : nullptr;
                for (int siIdx = 0; siIdx < 2 && !ok && md && mDig; siIdx++) {
                    if (!ms[siIdx]) continue;
                    jobjectArray sigs = (jobjectArray) e->CallObjectMethod(si, ms[siIdx]);
                    if (!sigs) continue;
                    jsize n = e->GetArrayLength(sigs);
                    for (jsize i = 0; i < n && !ok; i++) {
                        jobject sig = e->GetObjectArrayElement(sigs, i);
                        if (!sig) continue;
                        jclass sCls = e->GetObjectClass(sig);
                        jmethodID mBytes = e->GetMethodID(sCls, "toByteArray", "()[B");
                        jbyteArray raw = mBytes ? (jbyteArray) e->CallObjectMethod(sig, mBytes) : nullptr;
                        if (raw) {
                            jbyteArray dig = (jbyteArray) e->CallObjectMethod(md, mDig, raw);
                            if (dig && e->GetArrayLength(dig) == 32) {
                                uint8_t buf[32];
                                e->GetByteArrayRegion(dig, 0, 32, (jbyte *) buf);
                                uint32_t diff = 0;
                                for (int k = 0; k < 32; k++) {
                                    uint8_t exp = (uint8_t) (OBF[k] ^ (uint8_t) (0xA7 ^ (k * 29)));
                                    diff |= (uint32_t) (buf[k] ^ exp);
                                }
                                if (diff == 0) ok = true;
                            }
                            if (dig) e->DeleteLocalRef(dig);
                            e->DeleteLocalRef(raw);
                        }
                        e->DeleteLocalRef(sCls);
                        e->DeleteLocalRef(sig);
                    }
                    e->DeleteLocalRef(sigs);
                }
                if (md) e->DeleteLocalRef(md);
                if (alg) e->DeleteLocalRef(alg);
                if (mdCls) e->DeleteLocalRef(mdCls);
                e->DeleteLocalRef(siCls);
                e->DeleteLocalRef(si);
            }
            e->DeleteLocalRef(piCls);
            e->DeleteLocalRef(pi);
        }
        e->DeleteLocalRef(pmCls);
    }
    if (pkg) e->DeleteLocalRef(pkg);
    if (pm) e->DeleteLocalRef(pm);
    if (actCls) e->DeleteLocalRef(actCls);
    if (e->ExceptionCheck()) e->ExceptionClear();
    return ok;
}

static void pumpAppCmds(android_app *app, int timeoutMs = 0) {
    if (!app) return;
    for (int i = 0; i < 16 && !app->destroyRequested; i++) {
        int events;
        android_poll_source *src = nullptr;
        int r = ALooper_pollOnce(i == 0 ? timeoutMs : 0, nullptr, &events, (void **) &src);
        if (r == LOOPER_ID_USER) { pollPhoneSensors(); continue; }
        if (r == ALOOPER_POLL_CALLBACK) continue;
        if (r < 0) break;
        if (src) src->process(app, src);
    }
}

void android_main(android_app *app) {
    STARTUP("native");
    G.app = app;
    gAssets = app->activity->assetManager;
    app->onAppCmd = onCmd;
    initJni();
    if (!verifyApkSignatureNative()) {
        ANativeActivity_finish(app->activity);
        _exit(1);
    }
    // Critical for Quest 3 / 3S (Horizon OS v74+ / Android 14): pump android_native_app_glue commands immediately
    // so MainActivity.onStart() / onResume() / onNativeWindowCreated() never deadlock in pthread_cond_wait
    // while OpenXR & GL assets initialize!
    {
        double t0 = upMs();
        while (!app->destroyRequested && !(G.resumed && app->window) && (upMs() - t0) < 1500.0) {
            pumpAppCmds(app, 10);
        }
        if (app->destroyRequested) return;
    }
    // Only invoke libopenxr_loader.so when an actual OpenXR / VR headset runtime is present on the device!
    // Prevents Khronos loader JNI exceptions / aborts on regular Android phones & tablets.
    bool mayHaveXr = true;
    if (G.mHasOpenXr) {
        mayHaveXr = (G.env->CallBooleanMethod(G.activity, G.mHasOpenXr) == JNI_TRUE);
        jniCheck();
    }
    G.xrMode = mayHaveXr ? initXr() : false;
    jniCheck();
    pumpAppCmds(app, 0);
    if (G.xrMode) {
        STARTUP("xr instance");
        initEgl(true);
        initActions();
        bool sessOk = (G.display != EGL_NO_DISPLAY && G.context != EGL_NO_CONTEXT && initSession());
        if (!sessOk && G.recordable) {
            // Adreno 740 / Quest 3S fallback: retry OpenXR session with a standard non-recordable EGL config!
            LOGW("xrCreateSession failed with EGL_RECORDABLE_ANDROID config; retrying standard EGL config");
            if (G.session != XR_NULL_HANDLE) { xrDestroySession(G.session); G.session = XR_NULL_HANDLE; }
            destroyEgl();
            pumpAppCmds(app, 0);
            initEgl(false);
            sessOk = (G.display != EGL_NO_DISPLAY && G.context != EGL_NO_CONTEXT && initSession());
        }
        if (!sessOk) {
            LOGW("OpenXR session init failed; falling back to Phone / 2D display mode");
            if (G.session != XR_NULL_HANDLE) { xrDestroySession(G.session); G.session = XR_NULL_HANDLE; }
            if (G.instance != XR_NULL_HANDLE) { xrDestroyInstance(G.instance); G.instance = XR_NULL_HANDLE; }
            destroyEgl();
            G.xrMode = false;
        } else {
            STARTUP("xr session");
        }
    }
    pumpAppCmds(app, 0);
    if (!G.xrMode) {
        LOGW("No OpenXR HMD runtime; starting Phone / Tablet / VR-Box mode");
        while (!app->destroyRequested && !app->window) {
            pumpAppCmds(app, 10);
        }
        if (app->destroyRequested) return;
        initEgl(false);
        if (app->window) G.resumed = true;
        initPhoneSensors();
        if (G.mSetPhoneMode) {
            G.env->CallVoidMethod(G.activity, G.mSetPhoneMode, (jboolean) JNI_TRUE);
            jniCheck();
        }
        G.running = true;
    }
    if (G.display == EGL_NO_DISPLAY || G.context == EGL_NO_CONTEXT || G.surface == EGL_NO_SURFACE) {
        LOGE("EGL initialization failed; finishing");
        ANativeActivity_finish(app->activity);
        return;
    }
    initGL();
    pumpAppCmds(app, 0);
    initMirrorAvatar();
    if (G.xrMode) initDot();
    initPanels();
    pumpAppCmds(app, 0);
    {
        // Safe front-facing default poses so tracking lag on boot never hides P_BOOT / UI at (0,0,0)
        Home defBoot = {v3(0.f, 1.55f, -2.0f), {0, 0, 0, 1}, 1.f};
        setPose(G.panels[P_BOOT], defBoot);
        setTarget(G.panels[P_BOOT], defBoot);
        layoutUi(v3(0.f, 1.50f, 0.f), {0, 0, 0, 1}, 0.58f, true);
    }
    STARTUP("gl + panels");
    if (G.xrMode) pollEvents();
    gEnvCur = G.env->CallIntMethod(G.activity, G.mInitEnv);
    jniCheck();
    if (gEnvCur < 0 || gEnvCur >= MAX_ENVS) gEnvCur = 1;
    int initEnvMaxTex = G.xrMode ? 0 : std::min(2048, G.maxTexSize);
    if (!gEnv.load(envDir(gEnvCur).c_str(), initEnvMaxTex)) {
        LOGE("environment %d failed to load", gEnvCur);
        if (gEnvCur != 1) { gEnvCur = 1; gEnv.load(ENV_DIRS[1], initEnvMaxTex); }
    }
    pumpAppCmds(app, 0);
    STARTUP("environment");
    loadControllers();
    pumpAppCmds(app, 0);
    if (G.xrMode) {
        if (G.extHandTracking) initHands(G.extHandMesh);
    } else {
        initFallbackHands();
    }
    pumpAppCmds(app, 0);
    STARTUP("controllers + hands");

    while (!app->destroyRequested) {
        for (int pollGuard = 0; pollGuard < 32; pollGuard++) {
            int events;
            android_poll_source *src = nullptr;
            int timeout = ((!G.running || (!G.xrMode && !G.resumed)) && !app->destroyRequested) ? 10 : 0;
            int r = ALooper_pollOnce(timeout, nullptr, &events, (void **) &src);
            if (r == LOOPER_ID_USER) { pollPhoneSensors(); break; }
            if (r == ALOOPER_POLL_CALLBACK) continue;
            if (r < 0) break;
            if (src) src->process(app, src);
            if (app->destroyRequested) break;
        }
        if (G.xrMode) {
            pollEvents();
            if (!G.running) continue;
            renderFrame();
        } else {
            if (!G.resumed || G.surface == EGL_NO_SURFACE) continue;
            renderPhoneFrame();
        }
    }
    updateRecording(false);
    LOGW("closing");
    _exit(0);
}
