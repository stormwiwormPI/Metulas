// Hands. Tracked hands: XR_EXT_hand_tracking + XR_FB_hand_tracking_mesh (the runtime's real hand mesh,
// GPU-skinned) + XR_FB_hand_tracking_aim (pointer, pinch, menu gesture). Hands on controllers: the same
// mesh posed with VrShell's own hand_animations (v44 look). Included from main.cpp.
#pragma once

// VrShell's own hand rendering (HandRenderComponent, libshell.so): a depth-only pass, the body (near-black, 80%
// opacity, fresnel power 0.32, fading in from the wrist) and an outline (the mesh pushed 1.5 mm out along its normals,
// back faces only, brightening around the pinch point while pinching). One program; uPass picks body or outline.
static const char *HAND_VS = R"(#version 300 es
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNrm; layout(location=2) in vec4 aJ; layout(location=3) in vec4 aW;
uniform mat4 uVP; uniform mat4 uJ[26];
uniform float uInflate;     // OutlineWidth for the outline pass, 0 for the body
uniform vec4 uFade;         // xyz: wrist-to-hand direction in the mesh's bind space, w: where the fade starts
uniform vec4 uPinch;        // pinch point (world) and strength
uniform vec3 uHandOfs;      // Direct Touch surface push-back offset (prevents hand passing through windows)
uniform vec4 uClipPlane;    // Direct Touch surface stop plane (xyz = panel normal, w = dot(planePt, n))
out vec3 vN; out vec3 vW; out float vFade; out float vPinch;
void main() {
  vec4 pos = vec4(aPos + aNrm * uInflate, 1.0);
  mat4 s = uJ[int(aJ.x)] * aW.x + uJ[int(aJ.y)] * aW.y + uJ[int(aJ.z)] * aW.z + uJ[int(aJ.w)] * aW.w;
  vec4 w = s * pos;
  w.xyz += uHandOfs;
  float pLen = dot(uClipPlane.xyz, uClipPlane.xyz);
  if (pLen > 0.5) {
    float sd = dot(w.xyz, uClipPlane.xyz) - uClipPlane.w;
    if (sd < 0.0) w.xyz -= uClipPlane.xyz * sd;
  }
  gl_Position = uVP * w; vN = mat3(s) * aNrm; vW = w.xyz;
  // "normal alpha gradient": opacity rises from the forearm to the wrist (VrShell: OpacityRange along the bind space)
  vFade = clamp((dot(aPos, uFade.xyz) - uFade.w) * 20.0, 0.0, 1.0);
  // pinch sphere (PinchRange 0.08)
  vec3 m = (w.xyz - uPinch.xyz) / 0.08;
  vPinch = clamp(dot(m, m), 0.0, 1.0);
})";
static const char *HAND_FS = R"(#version 300 es
precision highp float;
in vec3 vN; in vec3 vW; in float vFade; in float vPinch;
uniform vec3 uEye; uniform float uAlpha; uniform int uPass;
uniform vec3 uColorTop; uniform vec3 uColorBottom; uniform float uOpacity;
uniform vec4 uOutline;      // OutlineColor
uniform vec4 uPinch;
uniform int uRiftBlue;      // 1 = Oculus Rift Core 2.0 luminous translucent blue hand shader
uniform int uSrgb;
out vec4 o;
void main() {
  if (uRiftBlue == 1) {
    // Authentic Oculus Rift Core 2.0 AvatarShader.glfx glossy luminous blue hand:
    // Deep rich sapphire-navy shaded core + RSRM studio sky reflection + dual overhead glossy specular + bright white-cyan Fresnel rim
    vec3 N = normalize(vN);
    vec3 V = normalize(uEye - vW);
    float ndv = clamp(abs(dot(V, N)), 0.0, 1.0);
    vec3 L1 = normalize(vec3(0.30, 0.90, 0.42));
    vec3 L2 = normalize(vec3(-0.55, 0.48, 0.68));
    float wrap1 = clamp((dot(N, L1) + 0.28) / 1.28, 0.0, 1.0);
    float wrap2 = clamp((dot(N, L2) + 0.22) / 1.22, 0.0, 1.0);
    // Deep rich navy-cobalt shadow -> vivid Oculus sapphire midtone
    vec3 shadowBlue = vec3(0.012, 0.095, 0.30);
    vec3 midBlue    = vec3(0.035, 0.35, 0.84);
    vec3 litBlue    = vec3(0.09, 0.56, 0.98);
    vec3 body = mix(shadowBlue, midBlue, pow(wrap1, 0.85) * 0.86 + wrap2 * 0.24);
    body = mix(body, litBlue, pow(wrap1, 2.1) * 0.52);
    // AvatarShader.glfx SAMPLE_MODE_RSRM studio hemisphere reflection
    vec3 R = reflect(-V, N);
    float skyRefl = smoothstep(0.10, 0.92, R.y * 0.5 + 0.5);
    body += vec3(0.14, 0.48, 0.82) * skyRefl * (0.34 + 0.44 * (1.0 - ndv));
    // Glossy ceramic/glass Blinn-Phong shine on knuckles, fingers, and palm
    vec3 H1 = normalize(L1 + V);
    vec3 H2 = normalize(L2 + V);
    float specTight = pow(max(dot(N, H1), 0.0), 42.0) * 0.95 + pow(max(dot(N, H2), 0.0), 26.0) * 0.42;
    float specBroad = pow(max(dot(N, H1), 0.0), 10.0) * 0.26;
    body += vec3(0.86, 0.97, 1.00) * specTight + vec3(0.30, 0.78, 1.00) * specBroad;
    // AvatarShader.glfx MASK_TYPE_FRESNEL luminous sky-white-cyan rim glow
    float fres      = pow(1.0 - ndv, 2.05);
    float fresSharp = pow(1.0 - ndv, 4.0);
    vec3 c = mix(body, vec3(0.44, 0.88, 1.00), fres * 0.78);
    c = mix(c, vec3(0.94, 0.99, 1.00), fresSharp * 0.88);
    // Subtle luminous boost near fingertips on pinch/click
    float pinchGlow = clamp(1.0 - vPinch, 0.0, 1.0) * uPinch.w;
    c += vec3(0.36, 0.84, 1.00) * pinchGlow * 0.42;
    if (uSrgb == 1) c = pow(max(c, vec3(0.0)), vec3(2.2));
    float a = mix(0.93, 1.00, fres) * vFade * uAlpha;
    o = vec4(c * a, a);
    return;
  }
  if (uPass == 0) {
    vec3 normal = normalize(vN), view = normalize(uEye - vW);
    float fresnel = pow(max(1.0 - dot(view, normal), 0.0), 0.32);
    vec3 c = mix(uColorTop, uColorBottom, fresnel);
    float a = uOpacity * vFade * uAlpha;
    o = vec4(c * a, a);
  } else {
    float pinchGlow = clamp(1.0 - vPinch, 0.0, 1.0) * uPinch.w;
    float a = uOutline.a + 0.2 * uPinch.w;   // global opacity shift
    a += (1.0 - a) * pinchGlow;              // pinch opacity gradient
    a *= vFade * uAlpha;
    o = vec4(uOutline.rgb * a, a);
  }
})";

struct TrackedHand {
    XrHandTrackerEXT tracker = XR_NULL_HANDLE;
    GLuint vao = 0, vbo = 0, ibo = 0;
    int count = 0;
    M4 invBind[XR_HAND_JOINT_COUNT_EXT];
    M4 skin[XR_HAND_JOINT_COUNT_EXT];
    V3 jointPos[XR_HAND_JOINT_COUNT_EXT];
    Q4 jointRot[XR_HAND_JOINT_COUNT_EXT];
    V3 bindPos[XR_HAND_JOINT_COUNT_EXT];
    V3 bindDir[XR_HAND_JOINT_COUNT_EXT];
    V3 bindFwd{0, -1, 0};
    V3 bindAcross{0, 0, -1};
    bool hasRealFallbackMesh = false;
    bool meshOk = false, active = false, aimValid = false, pinching = false, menuPressed = false;
    bool fromController = false;   // posed by the runtime around the held controller (not for pointing)
    bool hasDataSource = false;    // true only if tracker was created with XR_EXT_hand_tracking_data_source
    V3 fadeDir{1, 0, 0};           // wrist-to-hand direction in bind space, and where the wrist fade starts
    float fadeStart = -1;
    V3 pinchPos{};
    float pinchStrength = 0;
    V3 aimPos{};
    Q4 aimRot{0, 0, 0, 1};
};
static TrackedHand HT[2];
static bool gHandsOk = false;
static PFN_xrCreateHandTrackerEXT pCreateHandTracker;
static PFN_xrLocateHandJointsEXT pLocateHandJoints;
static PFN_xrGetHandMeshFB pGetHandMesh;
static GLuint progHand, progTear;
static GLint uHaVP, uHaJ, uHaEye, uHaAlpha, uHaPass, uHaInflate, uHaFade, uHaPinch, uHaTop, uHaBottom, uHaOpacity, uHaOutline, uHaOfs, uHaClip, uHaRiftBlue, uHaSrgb;
static GLint uTeVP, uTeModel, uTeEye, uTeAlpha, uTePinch, uTeMorph;
static GLuint tearVao = 0, tearVbo = 0, tearIbo = 0;
static int tearCount = 0;
static float gHandClipPlane[2][4] = {{0, 0, 0, 0}, {0, 0, 0, 0}};
static float gTearPop[2] = {0.f, 0.f};
static bool gTearWasPinch[2] = {false, false};
static float gTearSmClose[2] = {0.f, 0.f};

// Genuine Meta Quest VrShell pinchArrowBlend.gltf.ovrscene shader with GPU morph targets (OpenCone + ClosingCone + PopCone)
static const char *TEAR_VS = R"(#version 300 es
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNrm;
layout(location=2) in vec3 aDClose;
layout(location=3) in vec3 aDPop;
uniform mat4 uVP; uniform mat4 uModel; uniform vec2 uMorph;
out vec3 vN; out vec3 vW;
void main() {
  vec3 morphed = aPos + aDClose * uMorph.x + aDPop * uMorph.y;
  vec4 w = uModel * vec4(morphed, 1.0);
  gl_Position = uVP * w;
  vN = normalize(mat3(uModel) * aNrm);
  vW = w.xyz;
})";
static const char *TEAR_FS = R"(#version 300 es
precision highp float;
in vec3 vN; in vec3 vW;
uniform vec3 uEye; uniform float uAlpha; uniform float uPinch;
out vec4 o;
void main() {
  // Authentic VrShell pinchArrowBlend look (linear space -> sRGB swapchain):
  // frosted cool-grey cone when open (~#8C949E sRGB), brightening cleanly with soft rim on pinch — never blinding solid white!
  float p = clamp(uPinch, 0.0, 1.0);
  vec3 N = normalize(vN);
  vec3 V = normalize(uEye - vW);
  float ndv = clamp(abs(dot(N, V)), 0.0, 1.0);
  float fresnel = pow(1.0 - ndv, 2.2);
  float shade = 0.72 + 0.28 * ndv;
  vec3 baseCol = mix(vec3(0.20, 0.22, 0.25), vec3(0.50, 0.56, 0.64), p);
  vec3 rimCol  = mix(vec3(0.42, 0.46, 0.52), vec3(0.84, 0.90, 0.98), p);
  vec3 col = baseCol * shade + rimCol * fresnel * 0.45;
  float a = mix(0.60, 0.84, p) * uAlpha;
  o = vec4(col * a, a);
})";

static void initTeardropShader() {
    if (progTear) return;
    progTear = program(TEAR_VS, TEAR_FS);
    uTeVP = glGetUniformLocation(progTear, "uVP");
    uTeModel = glGetUniformLocation(progTear, "uModel");
    uTeEye = glGetUniformLocation(progTear, "uEye");
    uTeAlpha = glGetUniformLocation(progTear, "uAlpha");
    uTePinch = glGetUniformLocation(progTear, "uPinch");
    uTeMorph = glGetUniformLocation(progTear, "uMorph");

    struct TV { float px, py, pz, nx, ny, nz, dx1, dy1, dz1, dx2, dy2, dz2; };
    std::vector<TV> vs;
    std::vector<uint16_t> is;

    // Load exact VrShell pinchArrowBlend mesh (OpenCone + ClosingCone + PopCone morph targets)
    AssetMap am;
    if (am.open("pinch_arrow.bin") && am.n >= 12 && memcmp(am.p, "PA01", 4) == 0) {
        uint32_t nv = 0, ni = 0;
        memcpy(&nv, am.p + 4, 4);
        memcpy(&ni, am.p + 8, 4);
        size_t need = 12 + (size_t) nv * 48 + (size_t) ni * 2;
        if (nv > 0 && ni > 0 && am.n >= need) {
            const float *pos = (const float *) (am.p + 12);
            const float *nrm = pos + nv * 3;
            const float *d1  = nrm + nv * 3;
            const float *d2  = d1  + nv * 3;
            const uint16_t *idx = (const uint16_t *) (d2 + nv * 3);
            vs.resize(nv);
            for (uint32_t i = 0; i < nv; i++) {
                vs[i] = {pos[i*3], pos[i*3+1], pos[i*3+2],
                         nrm[i*3], nrm[i*3+1], nrm[i*3+2],
                         d1[i*3],  d1[i*3+1],  d1[i*3+2],
                         d2[i*3],  d2[i*3+1],  d2[i*3+2]};
            }
            is.assign(idx, idx + ni);
        }
    }
    if (vs.empty()) {
        // Fallback crisp pointy cone if pinch_arrow.bin is absent
        const int SEG = 20, RING = 16;
        const float pi = 3.14159265f;
        for (int ir = 0; ir <= RING; ir++) {
            float u = (float) ir / RING;
            float z = -0.0425f + 0.0340f * u;
            float r = (u < 0.78f) ? (0.0102f * powf(u / 0.78f, 1.05f)) : (0.0102f * sqrtf(std::max(0.f, 1.f - powf((u - 0.78f) / 0.22f, 2.f))));
            float nr = 0.92f, nz = -0.39f;
            for (int s = 0; s <= SEG; s++) {
                float phi = (float) s / SEG * 2.f * pi;
                float cp = cosf(phi), sp = sinf(phi);
                vs.push_back({r * cp, r * sp, z, nr * cp, nr * sp, nz, -0.35f * r * cp, -0.35f * r * sp, -0.004f * (1.f - u), 0, 0, -0.008f});
            }
        }
        for (int ir = 0; ir < RING; ir++) {
            for (int s = 0; s < SEG; s++) {
                uint16_t a = (uint16_t) (ir * (SEG + 1) + s), b = (uint16_t) ((ir + 1) * (SEG + 1) + s);
                is.push_back(a); is.push_back(b); is.push_back((uint16_t) (b + 1));
                is.push_back(a); is.push_back((uint16_t) (b + 1)); is.push_back((uint16_t) (a + 1));
            }
        }
    }
    tearCount = (int) is.size();
    glGenVertexArrays(1, &tearVao);
    glBindVertexArray(tearVao);
    glGenBuffers(1, &tearVbo);
    glBindBuffer(GL_ARRAY_BUFFER, tearVbo);
    glBufferData(GL_ARRAY_BUFFER, vs.size() * sizeof(TV), vs.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(TV), (void *) 0);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(TV), (void *) 12);
    glEnableVertexAttribArray(2); glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(TV), (void *) 24);
    glEnableVertexAttribArray(3); glVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, sizeof(TV), (void *) 36);
    glGenBuffers(1, &tearIbo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, tearIbo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, is.size() * 2, is.data(), GL_STATIC_DRAW);
    glBindVertexArray(0);
}

// Procedural 26-joint skinned hand mesh fallback (used on Pico / OpenXR runtimes without XR_FB_hand_tracking_mesh,
// and for Android phone camera hand tracking).
static void buildFallbackHandMesh(TrackedHand &t, int handIdx) {
    if (t.meshOk) return;
    const float side = (handIdx == 0) ? -1.f : 1.f;
    V3 bp[XR_HAND_JOINT_COUNT_EXT] = {};
    bp[XR_HAND_JOINT_PALM_EXT] = {0, 0, -0.045f};
    bp[XR_HAND_JOINT_WRIST_EXT] = {0, 0, 0.0f};
    // Thumb (2..5)
    bp[2] = {side * -0.022f, -0.008f, -0.015f};
    bp[3] = {side * -0.036f, -0.012f, -0.042f};
    bp[4] = {side * -0.046f, -0.014f, -0.068f};
    bp[5] = {side * -0.054f, -0.015f, -0.090f};
    // Index (6..10), Middle (11..15), Ring (16..20), Little (21..25)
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
    for (int j = 0; j < XR_HAND_JOINT_COUNT_EXT; j++) {
        t.invBind[j] = viewFromPose(bp[j], {0, 0, 0, 1});
    }
    t.fadeDir = {0, 0, -1};
    t.fadeStart = 0.03f;

    struct HV { float x, y, z, nx, ny, nz, j0, j1, j2, j3, w0, w1, w2, w3; };
    std::vector<HV> verts;
    std::vector<uint16_t> idxs;
    auto addCaps = [&](int jA, int jB, float rA, float rB, float sy = 1.f) {
        V3 a = bp[jA], b = bp[jB];
        V3 d = sub(b, a);
        float L = len(d);
        V3 fwd = L > 1e-4f ? mul(d, 1.f / L) : v3(0, 0, -1);
        V3 up = fabsf(fwd.y) < 0.9f ? v3(0, 1, 0) : v3(1, 0, 0);
        V3 rt = norm(cross(up, fwd));
        up = norm(cross(fwd, rt));
        const int seg = 8, ring = 4;
        uint16_t base = (uint16_t) verts.size();
        for (int ir = 0; ir <= ring; ir++) {
            float u = (float) ir / ring;
            float r = rA + (rB - rA) * u;
            V3 c = add(a, mul(d, u));
            float wB = u, wA = 1.f - u;
            for (int is = 0; is < seg; is++) {
                float ang = (float) is / seg * 6.2831853f;
                float ca = cosf(ang), sa = sinf(ang) * sy;
                V3 n = norm(add(mul(rt, ca), mul(up, sa)));
                V3 p = add(c, mul(n, r));
                verts.push_back({p.x, p.y, p.z, n.x, n.y, n.z, (float) jA, (float) jB, 0, 0, wA, wB, 0, 0});
            }
        }
        for (int ir = 0; ir < ring; ir++) {
            for (int is = 0; is < seg; is++) {
                int ns = (is + 1) % seg;
                uint16_t a0 = base + ir * seg + is, a1 = base + ir * seg + ns;
                uint16_t b0 = base + (ir + 1) * seg + is, b1 = base + (ir + 1) * seg + ns;
                idxs.push_back(a0); idxs.push_back(b0); idxs.push_back(b1);
                idxs.push_back(a0); idxs.push_back(b1); idxs.push_back(a1);
            }
        }
    };
    // Palm + wrist block
    addCaps(XR_HAND_JOINT_WRIST_EXT, XR_HAND_JOINT_PALM_EXT, 0.028f, 0.036f, 0.42f);
    addCaps(XR_HAND_JOINT_PALM_EXT, 11, 0.034f, 0.032f, 0.38f);
    // Thumb
    addCaps(XR_HAND_JOINT_WRIST_EXT, 2, 0.015f, 0.014f);
    addCaps(2, 3, 0.013f, 0.011f);
    addCaps(3, 4, 0.011f, 0.0095f);
    addCaps(4, 5, 0.0095f, 0.0075f);
    // 4 fingers
    for (int f = 0; f < 4; f++) {
        int b = 6 + f * 5;
        float r0 = (f == 3) ? 0.0095f : 0.011f;
        addCaps(b + 0, b + 1, r0 * 1.15f, r0);
        addCaps(b + 1, b + 2, r0, r0 * 0.86f);
        addCaps(b + 2, b + 3, r0 * 0.86f, r0 * 0.74f);
        addCaps(b + 3, b + 4, r0 * 0.74f, r0 * 0.62f);
    }
    glGenVertexArrays(1, &t.vao);
    glBindVertexArray(t.vao);
    glGenBuffers(1, &t.vbo);
    glBindBuffer(GL_ARRAY_BUFFER, t.vbo);
    glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(HV), verts.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(HV), (void *) 0);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(HV), (void *) 12);
    glEnableVertexAttribArray(2); glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(HV), (void *) 24);
    glEnableVertexAttribArray(3); glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, sizeof(HV), (void *) 40);
    glGenBuffers(1, &t.ibo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, t.ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, idxs.size() * 2, idxs.data(), GL_STATIC_DRAW);
    glBindVertexArray(0);
    t.count = (int) idxs.size();
    t.meshOk = true;
}

// Loads the real 1,360-vertex sculpted 25-joint human hand mesh (HM02, derived from WebXR generic-hand)
// so Phone / VR-Box / non-FB-mesh OpenXR devices render authentic Quest-style smooth articulated hands.
static bool loadRealHandMesh(TrackedHand &t, int handIdx) {
    if (t.meshOk || handIdx < 0 || handIdx > 1) return t.meshOk;
    AssetMap am;
    if (!am.open("hand_mesh.bin") || am.n < 8 || memcmp(am.p, "HM02", 4) != 0) return false;
    const uint8_t *cur = am.p + 4;
    const uint8_t *end = am.p + am.n;
    for (int h = 0; h <= handIdx; h++) {
        if (cur + 48 > end) return false;
        uint32_t nv = 0, ni = 0;
        float fdir[3], fstart, dorsal[3], across[3];
        memcpy(&nv, cur, 4); cur += 4;
        memcpy(&ni, cur, 4); cur += 4;
        memcpy(fdir, cur, 12); cur += 12;
        memcpy(&fstart, cur, 4); cur += 4;
        memcpy(dorsal, cur, 12); cur += 12;
        memcpy(across, cur, 12); cur += 12;
        size_t jointBytes = (size_t) 26 * (16 + 3 + 4 + 3) * 4;
        size_t meshBytes = (size_t) nv * 14 * 4 + (size_t) ni * 2;
        if (nv == 0 || ni == 0 || cur + jointBytes + meshBytes > end) return false;
        if (h < handIdx) {
            cur += jointBytes + meshBytes;
            continue;
        }
        t.fadeDir = {fdir[0], fdir[1], fdir[2]};
        t.fadeStart = fstart;
        t.bindFwd = {fdir[0], fdir[1], fdir[2]};
        t.bindAcross = {across[0], across[1], across[2]};
        for (int j = 0; j < XR_HAND_JOINT_COUNT_EXT; j++) {
            memcpy(t.invBind[j].m, cur, 64); cur += 64;
        }
        for (int j = 0; j < XR_HAND_JOINT_COUNT_EXT; j++) {
            float p[3]; memcpy(p, cur, 12); cur += 12;
            t.bindPos[j] = {p[0], p[1], p[2]};
        }
        cur += 26 * 16; // skip bindRot (4 floats per joint)
        for (int j = 0; j < XR_HAND_JOINT_COUNT_EXT; j++) {
            float d[3]; memcpy(d, cur, 12); cur += 12;
            t.bindDir[j] = {d[0], d[1], d[2]};
        }
        const float *vb = (const float *) cur;
        cur += (size_t) nv * 14 * 4;
        const uint16_t *ib = (const uint16_t *) cur;
        glGenVertexArrays(1, &t.vao);
        glBindVertexArray(t.vao);
        glGenBuffers(1, &t.vbo);
        glBindBuffer(GL_ARRAY_BUFFER, t.vbo);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr) ((size_t) nv * 14 * 4), vb, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 56, (void *) 0);
        glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 56, (void *) 12);
        glEnableVertexAttribArray(2); glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, 56, (void *) 24);
        glEnableVertexAttribArray(3); glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, 56, (void *) 40);
        glGenBuffers(1, &t.ibo);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, t.ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr) ((size_t) ni * 2), ib, GL_STATIC_DRAW);
        glBindVertexArray(0);
        t.count = (int) ni;
        t.meshOk = true;
        t.hasRealFallbackMesh = true;
        LOGI("Loaded real sculpted hand mesh %d: %u verts, %u tris", handIdx, nv, ni / 3);
        return true;
    }
    return false;
}

struct JointPose { V3 p; Q4 q; };
// VrShell's hand-on-controller poses (hand_animations/profile2), in the controller model's space; order = convert_hand_poses.py
enum { HP_DEFAULT, HP_TRIGGER_REST, HP_TRIGGER_PULL, HP_POINT, HP_GRIP_REST, HP_GRIP_PULL, HP_THUMB_REST, HP_THUMB_UP,
       HP_B1_REST, HP_B1_PRESS, HP_B2_REST, HP_B2_PRESS, HP_B12_REST, HP_B12_PRESS, HP_B3_PRESS,
       HP_JOY_C, HP_JOY_N, HP_COUNT = HP_JOY_N + 8 };
static JointPose gHandPose[2][HP_COUNT][XR_HAND_JOINT_COUNT_EXT];
static JointPose gCtrlHand[2][XR_HAND_JOINT_COUNT_EXT];   // current, smoothed pose per hand
static bool gCtrlHandInit[2] = {false, false};
static bool gHandPosesOk = false;

static void initHands(bool meshExt) {
    progHand = program(HAND_VS, HAND_FS);
    initTeardropShader();
    uHaVP = glGetUniformLocation(progHand, "uVP");
    uHaJ = glGetUniformLocation(progHand, "uJ");
    uHaEye = glGetUniformLocation(progHand, "uEye");
    uHaAlpha = glGetUniformLocation(progHand, "uAlpha");
    uHaPass = glGetUniformLocation(progHand, "uPass");
    uHaInflate = glGetUniformLocation(progHand, "uInflate");
    uHaFade = glGetUniformLocation(progHand, "uFade");
    uHaPinch = glGetUniformLocation(progHand, "uPinch");
    uHaTop = glGetUniformLocation(progHand, "uColorTop");
    uHaBottom = glGetUniformLocation(progHand, "uColorBottom");
    uHaOpacity = glGetUniformLocation(progHand, "uOpacity");
    uHaOutline = glGetUniformLocation(progHand, "uOutline");
    uHaOfs = glGetUniformLocation(progHand, "uHandOfs");
    uHaClip = glGetUniformLocation(progHand, "uClipPlane");
    uHaRiftBlue = glGetUniformLocation(progHand, "uRiftBlue");
    uHaSrgb = glGetUniformLocation(progHand, "uSrgb");
    xrGetInstanceProcAddr(G.instance, "xrCreateHandTrackerEXT", (PFN_xrVoidFunction *) &pCreateHandTracker);
    xrGetInstanceProcAddr(G.instance, "xrLocateHandJointsEXT", (PFN_xrVoidFunction *) &pLocateHandJoints);
    if (meshExt) xrGetInstanceProcAddr(G.instance, "xrGetHandMeshFB", (PFN_xrVoidFunction *) &pGetHandMesh);
    if (!pCreateHandTracker || !pLocateHandJoints) return;
    for (int h = 0; h < 2; h++) {
        TrackedHand &t = HT[h];
        XrHandTrackerCreateInfoEXT ci{XR_TYPE_HAND_TRACKER_CREATE_INFO_EXT};
        ci.hand = h == 0 ? XR_HAND_LEFT_EXT : XR_HAND_RIGHT_EXT;
        ci.handJointSet = XR_HAND_JOINT_SET_DEFAULT_EXT;
        XrHandTrackingDataSourceEXT sources[1] = {XR_HAND_TRACKING_DATA_SOURCE_UNOBSTRUCTED_EXT};
        XrHandTrackingDataSourceInfoEXT dsi{XR_TYPE_HAND_TRACKING_DATA_SOURCE_INFO_EXT};
        dsi.requestedDataSourceCount = 1;
        dsi.requestedDataSources = sources;   // real tracked hands only; VrShell's own poses are used for hands on controllers
        if (G.extHandSource) ci.next = &dsi;
        t.hasDataSource = G.extHandSource;
        if (XR_FAILED(pCreateHandTracker(G.session, &ci, &t.tracker))) {
            // Retry without data-source extension (Quest 3 / 3S / Pico / Android XR fallback)
            ci.next = nullptr;
            t.hasDataSource = false;
            if (XR_FAILED(pCreateHandTracker(G.session, &ci, &t.tracker))) continue;
        }
        gHandsOk = true;
        if (!pGetHandMesh) { if (!loadRealHandMesh(t, h)) buildFallbackHandMesh(t, h); continue; }
        XrHandTrackingMeshFB m{XR_TYPE_HAND_TRACKING_MESH_FB};
        if (XR_FAILED(pGetHandMesh(t.tracker, &m)) || m.vertexCountOutput == 0 || m.indexCountOutput == 0) {
            if (!loadRealHandMesh(t, h)) buildFallbackHandMesh(t, h);
            continue;
        }
        uint32_t nj = m.jointCountOutput, nv = m.vertexCountOutput, ni = m.indexCountOutput;
        if (nv == 0 || nv > 32767 || ni == 0 || ni > 131072 || nj > 64) {
            if (!loadRealHandMesh(t, h)) buildFallbackHandMesh(t, h);
            continue;
        }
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
        if (XR_FAILED(pGetHandMesh(t.tracker, &m))) continue;
        for (uint32_t ii = 0; ii < ni; ii++) {
            if (idx[ii] < 0 || (uint32_t) idx[ii] >= nv) idx[ii] = 0;
        }
        if (nj > XR_HAND_JOINT_WRIST_EXT) {
            // the wrist fade runs along wrist -> palm, starting 4 cm into the forearm, fully opaque 1 cm past the wrist
            const XrVector3f &w = bind[XR_HAND_JOINT_WRIST_EXT].position, &pm = bind[XR_HAND_JOINT_PALM_EXT].position;
            V3 d = sub(V3{pm.x, pm.y, pm.z}, V3{w.x, w.y, w.z});
            if (len(d) > 1e-4f) {
                t.fadeDir = mul(d, 1.f / len(d));
                t.fadeStart = w.x * t.fadeDir.x + w.y * t.fadeDir.y + w.z * t.fadeDir.z - 0.04f;
            }
        }
        for (uint32_t j = 0; j < nj && j < XR_HAND_JOINT_COUNT_EXT; j++) {
            const XrPosef &p = bind[j];
            t.invBind[j] = viewFromPose({p.position.x, p.position.y, p.position.z},
                                        {p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w});
        }
        std::vector<float> vb(nv * 14);
        for (uint32_t v = 0; v < nv; v++) {
            float *o = &vb[v * 14];
            o[0] = pos[v].x; o[1] = pos[v].y; o[2] = pos[v].z;
            o[3] = nrm[v].x; o[4] = nrm[v].y; o[5] = nrm[v].z;
            auto clampJ = [](int16_t j) -> float { return (float) (j < 0 ? 0 : (j >= XR_HAND_JOINT_COUNT_EXT ? XR_HAND_JOINT_COUNT_EXT - 1 : j)); };
            o[6] = clampJ(bi[v].x); o[7] = clampJ(bi[v].y); o[8] = clampJ(bi[v].z); o[9] = clampJ(bi[v].w);
            o[10] = bw[v].x; o[11] = bw[v].y; o[12] = bw[v].z; o[13] = bw[v].w;
        }
        glGenVertexArrays(1, &t.vao);
        glBindVertexArray(t.vao);
        glGenBuffers(1, &t.vbo);
        glBindBuffer(GL_ARRAY_BUFFER, t.vbo);
        glBufferData(GL_ARRAY_BUFFER, vb.size() * 4, vb.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 56, (void *) 0);
        glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 56, (void *) 12);
        glEnableVertexAttribArray(2); glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, 56, (void *) 24);
        glEnableVertexAttribArray(3); glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, 56, (void *) 40);
        glGenBuffers(1, &t.ibo);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, t.ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, ni * 2, idx.data(), GL_STATIC_DRAW);
        glBindVertexArray(0);
        t.count = (int) ni;
        t.meshOk = true;
        LOGI("hand mesh %d: %u joints, %u verts", h, nj, nv);
    }
    for (int h = 0; h < 2; h++) {
        if (HT[h].tracker && !HT[h].meshOk) {
            if (!loadRealHandMesh(HT[h], h)) buildFallbackHandMesh(HT[h], h);
        }
    }
    std::vector<uint8_t> d = readAsset("controllers/hand_poses.bin");
    uint32_t np = d.size() >= 8 ? *(const uint32_t *) (d.data() + 4) : 0;
    if (d.size() >= 8 && !memcmp(d.data(), "V4H2", 4) && np == HP_COUNT && d.size() >= 8 + 2 * np * 26 * 28) {
        const float *f = (const float *) (d.data() + 8);
        for (int h = 0; h < 2; h++)
            for (int p = 0; p < HP_COUNT; p++)
                for (int j = 0; j < XR_HAND_JOINT_COUNT_EXT; j++, f += 7)
                    gHandPose[h][p][j] = {{f[0], f[1], f[2]}, {f[3], f[4], f[5], f[6]}};
        gHandPosesOk = true;
    } else LOGE("hand_poses.bin: wrong version");
}

static void updateHands(XrTime time, bool aimExt) {
    if (!gHandsOk) return;
    for (int h = 0; h < 2; h++) {
        TrackedHand &t = HT[h];
        t.active = t.aimValid = t.pinching = t.menuPressed = t.fromController = false;
        t.pinchStrength = 0;
        if (!t.tracker) continue;
        XrHandJointLocationEXT jl[XR_HAND_JOINT_COUNT_EXT];
        XrHandJointLocationsEXT locs{XR_TYPE_HAND_JOINT_LOCATIONS_EXT};
        locs.jointCount = XR_HAND_JOINT_COUNT_EXT;
        locs.jointLocations = jl;
        XrHandTrackingAimStateFB aim{XR_TYPE_HAND_TRACKING_AIM_STATE_FB};
        XrHandTrackingDataSourceStateEXT src{XR_TYPE_HAND_TRACKING_DATA_SOURCE_STATE_EXT};
        void *chain = nullptr;
        if (t.hasDataSource) { src.next = chain; chain = &src; }
        if (aimExt) { aim.next = chain; chain = &aim; }
        locs.next = chain;
        XrHandJointsLocateInfoEXT li{XR_TYPE_HAND_JOINTS_LOCATE_INFO_EXT};
        li.baseSpace = G.appSpace;
        li.time = time;
        if (XR_FAILED(pLocateHandJoints(t.tracker, &li, &locs)) || !locs.isActive) continue;
        t.active = true;
        t.fromController = t.hasDataSource && src.isActive && src.dataSource == XR_HAND_TRACKING_DATA_SOURCE_CONTROLLER_EXT;
        {
            const XrVector3f &a = jl[XR_HAND_JOINT_THUMB_TIP_EXT].pose.position, &b = jl[XR_HAND_JOINT_INDEX_TIP_EXT].pose.position;
            t.pinchPos = {(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, (a.z + b.z) * 0.5f};
        }
        for (int j = 0; j < XR_HAND_JOINT_COUNT_EXT; j++) {
            const XrPosef &p = jl[j].pose;
            t.jointPos[j] = {p.position.x, p.position.y, p.position.z};
            t.jointRot[j] = {p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w};
            t.skin[j] = mmul(trs(t.jointPos[j], t.jointRot[j], v3(1, 1, 1)), t.invBind[j]);
        }
        if (aimExt && !t.fromController && (aim.status & XR_HAND_TRACKING_AIM_VALID_BIT_FB)) {
            t.aimValid = true;
            t.pinchStrength = aim.pinchStrengthIndex;
            t.aimPos = {aim.aimPose.position.x, aim.aimPose.position.y, aim.aimPose.position.z};
            t.aimRot = {aim.aimPose.orientation.x, aim.aimPose.orientation.y, aim.aimPose.orientation.z, aim.aimPose.orientation.w};
            t.pinching = (aim.status & XR_HAND_TRACKING_AIM_INDEX_PINCHING_BIT_FB) != 0;
            t.menuPressed = (aim.status & XR_HAND_TRACKING_AIM_MENU_PRESSED_BIT_FB) != 0;
        }
    }
}

static void beginHandDraw(const M4 &vp, V3 eye, float alpha, float style) {
    glUseProgram(progHand);
    glUniformMatrix4fv(uHaVP, 1, GL_FALSE, vp.m);
    glUniform3f(uHaEye, eye.x, eye.y, eye.z);
    glUniform1f(uHaAlpha, alpha);
    bool riftBlue = (((int) lroundf(G.shell[S_MOBILITY])) & (65536 | 131072)) != 0;
    glUniform1i(uHaRiftBlue, riftBlue ? 1 : 0);
    glUniform1i(uHaSrgb, G.xrMode ? 1 : 0);
    if (style < 0.5f) {
        if (G.xrMode) {
            // VrShell's values (linear; the OpenXR eye buffers are sRGB)
            glUniform3f(uHaTop, 0.02192f, 0.0231f, 0.02434f);
            glUniform3f(uHaBottom, 0.01370f, 0.01444f, 0.01521f);
            glUniform1f(uHaOpacity, 0.8f);
            glUniform4f(uHaOutline, 0.7f, 0.72f, 0.76f, 0.22f);
        } else {
            // Exact sRGB-matched VrShell Quest hand appearance on non-sRGB phone EGL surfaces
            glUniform3f(uHaTop, 0.175f, 0.186f, 0.202f);
            glUniform3f(uHaBottom, 0.105f, 0.114f, 0.128f);
            glUniform1f(uHaOpacity, 0.80f);
            glUniform4f(uHaOutline, 0.86f, 0.90f, 0.96f, 0.34f);
        }
    } else {
        // passthrough: subtle translucent grey so controllers/hands stay crisp over camera feed
        if (G.xrMode) {
            glUniform3f(uHaTop, 0.12f, 0.13f, 0.14f);
            glUniform3f(uHaBottom, 0.07f, 0.08f, 0.09f);
            glUniform1f(uHaOpacity, 0.26f);
            glUniform4f(uHaOutline, 0.48f, 0.50f, 0.54f, 0.30f);
        } else {
            glUniform3f(uHaTop, 0.24f, 0.26f, 0.29f);
            glUniform3f(uHaBottom, 0.14f, 0.15f, 0.17f);
            glUniform1f(uHaOpacity, 0.42f);
            glUniform4f(uHaOutline, 0.86f, 0.92f, 1.0f, 0.45f);
        }
    }
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_CULL_FACE);
}

static void endHandDraw() {
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDisable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glDepthMask(GL_TRUE);
    glBindVertexArray(0);
}

// one hand, the way VrShell draws it: depth only, then the body (front faces), then the outline (the inflated
// mesh's back faces, which only show just outside the body's silhouette)
static void drawHandPasses(const TrackedHand &t, const M4 *skin, float outlineWidth, int handIdx = -1) {
    glUniformMatrix4fv(uHaJ, XR_HAND_JOINT_COUNT_EXT, GL_FALSE, skin[0].m);
    glUniform4f(uHaFade, t.fadeDir.x, t.fadeDir.y, t.fadeDir.z, t.fadeStart);
    glUniform4f(uHaPinch, t.pinchPos.x, t.pinchPos.y, t.pinchPos.z, t.pinchStrength);
    if (handIdx >= 0 && handIdx < 2) {
        glUniform3f(uHaOfs, gHandStopOfs[handIdx].x, gHandStopOfs[handIdx].y, gHandStopOfs[handIdx].z);
        glUniform4fv(uHaClip, 1, gHandClipPlane[handIdx]);
    } else {
        glUniform3f(uHaOfs, 0.f, 0.f, 0.f);
        glUniform4f(uHaClip, 0.f, 0.f, 0.f, 0.f);
    }
    glBindVertexArray(t.vao);
    glUniform1f(uHaInflate, 0.f);
    glCullFace(GL_BACK);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glDepthMask(GL_TRUE);
    glDrawElements(GL_TRIANGLES, t.count, GL_UNSIGNED_SHORT, 0);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_FALSE);
    glUniform1i(uHaPass, 0);
    glDrawElements(GL_TRIANGLES, t.count, GL_UNSIGNED_SHORT, 0);
    bool blueHand = (((int) lroundf(G.shell[S_MOBILITY])) & (65536 | 131072)) != 0;
    if (!blueHand) {
        glUniform1i(uHaPass, 1);
        glUniform1f(uHaInflate, outlineWidth);
        glCullFace(GL_FRONT);
        glDrawElements(GL_TRIANGLES, t.count, GL_UNSIGNED_SHORT, 0);
        glCullFace(GL_BACK);
    }
}

// tracked hands, and hands holding the controllers (posed by the runtime). style 0: home, 1: passthrough
static void drawHands(const M4 &vp, V3 eye, float alpha, float style, bool trackedHands) {
    if (!gHandsOk || alpha <= 0.01f) return;
    bool noCtrlHand = (((int) lroundf(G.shell[S_MOBILITY])) & (65536 | 131072)) != 0;
    bool any = false;
    for (int h = 0; h < 2; h++) {
        auto &t = HT[h];
        if (!t.active || !t.meshOk) continue;
        if (t.fromController && noCtrlHand) continue; // Rift Core 2.0 & SteamVR: clean controllers ONLY, luminous blue tracked hands!
        if (!t.fromController && !trackedHands) continue;
        any = true; break;
    }
    if (!any) return;
    beginHandDraw(vp, eye, alpha, style);
    for (int h = 0; h < 2; h++) {
        auto &t = HT[h];
        if (!t.active || !t.meshOk) continue;
        if (t.fromController && noCtrlHand) continue;
        if (!t.fromController && !trackedHands) continue;
        drawHandPasses(t, t.skin, style < 0.5f ? 0.0015f : 0.0025f, h);
    }
    endHandDraw();
}

static void initFallbackHands() {
    if (!progHand) {
        progHand = program(HAND_VS, HAND_FS);
        uHaVP = glGetUniformLocation(progHand, "uVP");
        uHaJ = glGetUniformLocation(progHand, "uJ");
        uHaEye = glGetUniformLocation(progHand, "uEye");
        uHaAlpha = glGetUniformLocation(progHand, "uAlpha");
        uHaPass = glGetUniformLocation(progHand, "uPass");
        uHaInflate = glGetUniformLocation(progHand, "uInflate");
        uHaFade = glGetUniformLocation(progHand, "uFade");
        uHaPinch = glGetUniformLocation(progHand, "uPinch");
        uHaTop = glGetUniformLocation(progHand, "uColorTop");
        uHaBottom = glGetUniformLocation(progHand, "uColorBottom");
        uHaOpacity = glGetUniformLocation(progHand, "uOpacity");
        uHaOutline = glGetUniformLocation(progHand, "uOutline");
        uHaOfs = glGetUniformLocation(progHand, "uHandOfs");
        uHaClip = glGetUniformLocation(progHand, "uClipPlane");
        uHaRiftBlue = glGetUniformLocation(progHand, "uRiftBlue");
        uHaSrgb = glGetUniformLocation(progHand, "uSrgb");
    }
    initTeardropShader();
    for (int h = 0; h < 2; h++) {
        if (!loadRealHandMesh(HT[h], h)) buildFallbackHandMesh(HT[h], h);
    }
    gHandsOk = true;
}

static void tickHandTeardrops(float dt) {
    for (int h = 0; h < 2; h++) {
        const TrackedHand &t = HT[h];
        if (!t.active || t.fromController) { gTearWasPinch[h] = false; gTearPop[h] = 0.f; gTearSmClose[h] = 0.f; continue; }
        V3 thumb = t.jointPos[XR_HAND_JOINT_THUMB_TIP_EXT];
        V3 index = t.jointPos[XR_HAND_JOINT_INDEX_TIP_EXT];
        float gap = len(sub(index, thumb));
        float targetClose = t.pinching ? 1.f : std::max(t.pinchStrength, std::max(0.f, std::min(1.f, (0.062f - gap) / 0.044f)));
        gTearSmClose[h] += (targetClose - gTearSmClose[h]) * std::min(1.f, dt * 22.f);
        if (t.pinching && !gTearWasPinch[h]) gTearPop[h] = 1.f;
        gTearPop[h] = std::max(0.f, gTearPop[h] - dt * 5.5f);
        gTearWasPinch[h] = t.pinching;
    }
}

static void drawHandTeardrops(const M4 &vp, V3 eye, const float handAlpha[2], bool trackedHands) {
    if ((((int) lroundf(G.shell[S_MOBILITY])) & (65536 | 131072)) != 0) return; // Rift Core 2.0 & SteamVR: NO Quest teardrop/pinch cone!
    if (!gHandsOk || !trackedHands || !progTear || tearCount <= 0) return;
    bool any = false;
    for (int h = 0; h < 2; h++) {
        if (handAlpha[h] > 0.01f && HT[h].active && !HT[h].fromController) { any = true; break; }
    }
    if (!any) return;
    glUseProgram(progTear);
    glUniformMatrix4fv(uTeVP, 1, GL_FALSE, vp.m);
    glUniform3f(uTeEye, eye.x, eye.y, eye.z);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glBindVertexArray(tearVao);
    for (int h = 0; h < 2; h++) {
        const TrackedHand &t = HT[h];
        if (handAlpha[h] <= 0.01f || !t.active || t.fromController) continue;
        V3 thumb = t.jointPos[XR_HAND_JOINT_THUMB_TIP_EXT];
        V3 index = t.jointPos[XR_HAND_JOINT_INDEX_TIP_EXT];
        float pClose = std::max(0.f, std::min(1.f, gTearSmClose[h]));
        float pPop = gTearPop[h] * gTearPop[h] * (3.f - 2.f * gTearPop[h]);
        // Exact VrShell pinchArrowBlend placement scaled uniformly to 0.56x so it stays sleek & compact right at the fingertips!
        const float tearSc = 0.56f;
        V3 pos = add(mul(thumb, 0.50f), mul(index, 0.50f));
        V3 aimDir = t.aimValid ? norm(qrot(t.aimRot, v3(0, 0, -1))) : norm(sub(index, thumb));
        V3 zAxis = mul(aimDir, -1.f);
        V3 upRef = fabsf(zAxis.y) < 0.9f ? v3(0, 1, 0) : v3(1, 0, 0);
        V3 xAxis = norm(cross(upRef, zAxis));
        V3 yAxis = cross(zAxis, xAxis);
        M4 m{};
        m.m[0] = xAxis.x * tearSc; m.m[1] = xAxis.y * tearSc; m.m[2] = xAxis.z * tearSc; m.m[3] = 0;
        m.m[4] = yAxis.x * tearSc; m.m[5] = yAxis.y * tearSc; m.m[6] = yAxis.z * tearSc; m.m[7] = 0;
        m.m[8] = zAxis.x * tearSc; m.m[9] = zAxis.y * tearSc; m.m[10] = zAxis.z * tearSc; m.m[11] = 0;
        m.m[12] = pos.x;           m.m[13] = pos.y;           m.m[14] = pos.z;           m.m[15] = 1;
        glUniformMatrix4fv(uTeModel, 1, GL_FALSE, m.m);
        glUniform1f(uTeAlpha, handAlpha[h]);
        glUniform1f(uTePinch, pClose);
        glUniform2f(uTeMorph, pClose, pPop * 0.65f);
        glDrawElements(GL_TRIANGLES, tearCount, GL_UNSIGNED_SHORT, 0);
    }
    glBindVertexArray(0);
    glDepthMask(GL_TRUE);
}

// Per-hand alpha variant for Passthrough: tracked hands only fade in when held in front of an open UI menu!
static void drawHandsMasked(const M4 &vp, V3 eye, const float handAlpha[2], float style, bool trackedHands) {
    if (!gHandsOk) return;
    bool noCtrlHand = (((int) lroundf(G.shell[S_MOBILITY])) & (65536 | 131072)) != 0;
    bool any = false;
    for (int h = 0; h < 2; h++) {
        if (HT[h].fromController && noCtrlHand) continue;
        if (handAlpha[h] > 0.01f && HT[h].active && HT[h].meshOk && (HT[h].fromController || trackedHands)) { any = true; break; }
    }
    if (!any) return;
    beginHandDraw(vp, eye, 1.f, style);
    for (int h = 0; h < 2; h++) {
        const TrackedHand &t = HT[h];
        if (t.fromController && noCtrlHand) continue;
        if (handAlpha[h] <= 0.01f || !t.active || !t.meshOk || (!t.fromController && !trackedHands)) continue;
        glUniform1f(uHaAlpha, handAlpha[h]);
        drawHandPasses(t, t.skin, style < 0.5f ? 0.0015f : 0.0025f, h);
    }
    endHandDraw();
}

// ---- hands holding the controllers, the way VrShell does it: its pose library blended from the controller's
// capacitive sensors and values. Index: on the trigger (rest -> pull with the trigger), pointing when lifted off.
// Middle, ring, little: grip rest -> pull with the grip. Thumb: on whatever it touches (A/X, B/Y, both, the stick
// leaning with it, the thumb rest, menu), thumb up when it touches nothing. Transitions are eased.
static void blendJoints(JointPose *dst, const JointPose *a, const JointPose *b, float k, int j0, int j1) {
    for (int j = j0; j <= j1; j++) {
        dst[j].p = add(a[j].p, mul(sub(b[j].p, a[j].p), k));
        dst[j].q = qnlerp(a[j].q, b[j].q, k);
    }
}

static void updateControllerHands(float dt) {
    if (!gHandPosesOk) return;
    static float trigTouch[2] = {0, 0};
    for (int h = 0; h < 2; h++) {
        const Hand &hd = G.hands[h];
        if (!hd.gripValid || !hd.ctrlAimValid) { gCtrlHandInit[h] = false; continue; }
        const JointPose (*P)[XR_HAND_JOINT_COUNT_EXT] = gHandPose[h];
        JointPose tgt[XR_HAND_JOINT_COUNT_EXT];
        for (int j = 0; j < XR_HAND_JOINT_COUNT_EXT; j++) tgt[j] = P[HP_DEFAULT][j];
        // index finger (joints 6..10)
        float touchT = (hd.touch[3] > 0.5f || hd.trigger > 0.02f) ? 1.f : 0.f;
        trigTouch[h] += (touchT - trigTouch[h]) * std::min(1.f, dt * 14.f);
        JointPose onTrig[XR_HAND_JOINT_COUNT_EXT];
        blendJoints(onTrig, P[HP_TRIGGER_REST], P[HP_TRIGGER_PULL], hd.trigger, 6, 10);
        blendJoints(tgt, P[HP_POINT], onTrig, trigTouch[h], 6, 10);
        // middle, ring, little (11..25)
        blendJoints(tgt, P[HP_GRIP_REST], P[HP_GRIP_PULL], hd.squeeze, 11, 25);
        // thumb (2..5)
        bool b1 = hd.touch[0] > 0.5f || hd.press[1] > 0.5f, b2 = hd.touch[1] > 0.5f || hd.press[2] > 0.5f;
        float sx = hd.thumbX, sy = hd.thumbY, mag = std::min(1.f, sqrtf(sx * sx + sy * sy));
        bool stick = hd.touch[2] > 0.5f || hd.press[4] > 0.5f || mag > 0.1f;
        bool pressAny = hd.press[1] > 0.5f || hd.press[2] > 0.5f;
        if (b1 && b2) blendJoints(tgt, P[pressAny ? HP_B12_PRESS : HP_B12_REST], P[pressAny ? HP_B12_PRESS : HP_B12_REST], 0, 2, 5);
        else if (b1) blendJoints(tgt, P[HP_B1_REST], P[HP_B1_PRESS], hd.press[1], 2, 5);
        else if (b2) blendJoints(tgt, P[HP_B2_REST], P[HP_B2_PRESS], hd.press[2], 2, 5);
        else if (stick) {
            // the stick: centre, leaning towards the pushed direction (N forward, E right; 8 directions)
            float ang = atan2f(sx, sy) * 180.f / 3.14159265f;
            if (ang < 0) ang += 360;
            float sec = ang / 45.f;
            int i0 = (int) sec % 8, i1 = (i0 + 1) % 8;
            JointPose dir[XR_HAND_JOINT_COUNT_EXT];
            blendJoints(dir, P[HP_JOY_N + i0], P[HP_JOY_N + i1], sec - floorf(sec), 2, 5);
            blendJoints(tgt, P[HP_JOY_C], dir, mag, 2, 5);
        } else if (h == 0 && hd.press[3] > 0.5f) blendJoints(tgt, P[HP_B3_PRESS], P[HP_B3_PRESS], 0, 2, 5);
        else if (hd.touch[4] > 0.5f) blendJoints(tgt, P[HP_THUMB_REST], P[HP_THUMB_REST], 0, 2, 5);
        else blendJoints(tgt, P[HP_THUMB_UP], P[HP_THUMB_UP], 0, 2, 5);
        // ease towards the target (fast enough to follow presses, smooth between poses)
        JointPose *cur = gCtrlHand[h];
        if (!gCtrlHandInit[h]) { for (int j = 0; j < XR_HAND_JOINT_COUNT_EXT; j++) cur[j] = tgt[j]; gCtrlHandInit[h] = true; }
        else blendJoints(cur, cur, tgt, std::min(1.f, dt * 22.f), 0, XR_HAND_JOINT_COUNT_EXT - 1);
    }
}

static V3 ctrlHandJointWorld(int h, int j) {
    const Hand &hd = G.hands[h];
    V3 cp; Q4 cq;
    ctrlFrame(hd, h, cp, cq);
    return add(cp, qrot(cq, gCtrlHand[h][j].p));
}

// drawn on the controller model's own placement (the poses are in its space), not the grip pose
static void drawControllerHands(const M4 &vp, V3 eye, float alpha, float style) {
    if (!gHandPosesOk || alpha <= 0.01f) return;
    beginHandDraw(vp, eye, alpha, style);
    M4 skin[XR_HAND_JOINT_COUNT_EXT];
    for (int h = 0; h < 2; h++) {
        const Hand &hd = G.hands[h];
        TrackedHand &t = HT[h];
        if (!gCtrlHandInit[h] || !hd.gripValid || !hd.ctrlAimValid || !t.meshOk) continue;
        V3 cp; Q4 cq;
        ctrlFrame(hd, h, cp, cq);
        M4 ctrl = trs(cp, cq, v3(1, 1, 1));
        for (int j = 0; j < XR_HAND_JOINT_COUNT_EXT; j++)
            skin[j] = mmul(mmul(ctrl, trs(gCtrlHand[h][j].p, gCtrlHand[h][j].q, v3(1, 1, 1))), t.invBind[j]);
        TrackedHand withPinch = t;
        withPinch.pinchStrength = 0;
        drawHandPasses(withPinch, skin, style < 0.5f ? 0.0015f : 0.0025f, h);
    }
    endHandDraw();
}
