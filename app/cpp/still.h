// The 3D picture of a paused game (Still.java). A game that runs as its own app stands still while Metulas is open; Metulas then shows what the headset's
// screen showed last, for each eye. That picture is bent for the lenses, and turned the way the panels sit. Which place of the screen shows which direction
// is measured once: a grid of dots is drawn, photographed, and the places of the dots are looked up in the photo.
// That picture ends where you looked at that moment. What lies beside it comes from pictures that were taken while you played (Around.java): they are laid into
// one cube for each eye, on top of soft colours for the directions nobody looked in, and that cube stands around everything.
#pragma once
#include <android/hardware_buffer_jni.h>

struct StillState {
    std::mutex mx;
    // the grid
    bool grid = false; int gridFrames = 0;
    float eyes[2][11] = {};                 // each eye: tangents of left, right, up, down; its turn against the head (4) and its place (3)
    bool eyesOk = false;
    // the picture, on its way to the graphics chip
    std::vector<uint8_t> pic; int w = 0, h = 0, rows = 0; std::vector<float> mesh; int nx = 0, ny = 0;
    bool fresh = false, drop = false;
    // drawn
    GLuint tex = 0, texNew = 0, prog = 0, vao[2] = {0, 0}, vbo[2] = {0, 0}, ibo = 0, gridProg = 0;
    GLint uVP = -1, uTex = -1, uDim = -1, uTan = -1;
    int count[2] = {0, 0}; bool on = false; Q4 head = {0, 0, 0, 1}; bool headOk = false; float alpha = 0;
};
static StillState gStill;

struct AroundState {
    struct Pic { AHardwareBuffer *b; Q4 q; };
    // on its way (gStill.mx)
    struct Set { std::vector<Pic> todo; std::vector<uint8_t> fill; int fw = 0, fh = 0; bool come = false; } next;
    Q4 shot = {0, 0, 0, 1}; bool shotOk = false;           // the head in the world of those pictures, when the one in front was taken
    // drawn
    Set now; GLuint cube[2] = {0, 0}, fbo = 0, fillTex = 0, vao = 0, backProg = 0, picProg = 0, skyProg = 0;
    int step = -1; bool done = false; float alpha = 0; Q4 base = {0, 0, 0, 1};          // from that world to this one
    // how the head was turned, for the motion sensor's place in the headset
    struct Pose { int64_t t; Q4 q; }; std::vector<Pose> poses; bool wanted = false;
};
static AroundState gAround;
static constexpr int AROUND_SIZE = 1024;
// a cube's sides: which way each looks, and which way its picture goes to the right and up
static const float AROUND_SIDE[6][9] = {{1,0,0, 0,0,-1, 0,-1,0}, {-1,0,0, 0,0,1, 0,-1,0}, {0,1,0, 1,0,0, 0,0,1}, {0,-1,0, 1,0,0, 0,0,-1}, {0,0,1, 1,0,0, 0,-1,0}, {0,0,-1, -1,0,0, 0,-1,0}};
static const char *AROUND_BACK_VS = R"(#version 300 es
uniform vec3 uM, uS, uT; out vec3 vD;
void main() { vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0; gl_Position = vec4(p, 0.0, 1.0); vD = uM + uS * p.x + uT * p.y; })";
static const char *AROUND_BACK_FS = R"(#version 300 es
precision highp float;
in vec3 vD; uniform sampler2D uTex; uniform vec2 uTexel; out vec4 o;
void main() {
  vec3 d = normalize(vD); vec2 p = vec2(atan(d.x, -d.z) / 6.2831853, asin(clamp(d.y, -1.0, 1.0)) / 3.1415927 + 0.5);
  vec3 c = vec3(0.0); for (int y = -1; y <= 1; y++) for (int x = -1; x <= 1; x++) c += textureLod(uTex, p + vec2(float(x), float(y)) * uTexel * 0.8, 0.0).rgb * float((2 - abs(x)) * (2 - abs(y))) / 16.0;
  o = vec4(c, 1.0); })";
static const char *AROUND_PIC_VS = R"(#version 300 es
layout(location=0) in vec3 aDir; layout(location=1) in vec2 aR; layout(location=2) in vec2 aG; layout(location=3) in vec2 aB; layout(location=4) in float aFade;
uniform vec3 uM, uS, uT; uniform vec4 uQ; out vec2 vR; out vec2 vG; out vec2 vB; out float vFade;
void main() { vec3 d = aDir + 2.0 * cross(uQ.xyz, cross(uQ.xyz, aDir) + uQ.w * aDir); gl_Position = vec4(dot(uS, d), dot(uT, d), 0.0, dot(uM, d)); vR = aR; vG = aG; vB = aB; vFade = aFade; })";
static const char *AROUND_PIC_FS = R"(#version 300 es
precision highp float;
in vec2 vR; in vec2 vG; in vec2 vB; in float vFade; uniform sampler2D uTex; uniform float uLin; out vec4 o;
void main() { vec3 c = vec3(texture(uTex, vR).r, texture(uTex, vG).g, texture(uTex, vB).b); if (uLin > 0.5) c = mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(0.04045, c)); o = vec4(c, smoothstep(0.0, 1.0, vFade)); })";
static const char *AROUND_SKY_VS = R"(#version 300 es
uniform vec4 uTan; uniform vec4 uQ; out vec3 vD;
void main() { vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)); gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); vec3 a = vec3(mix(uTan.x, uTan.y, p.x), mix(uTan.w, uTan.z, p.y), -1.0); vD = a + 2.0 * cross(uQ.xyz, cross(uQ.xyz, a) + uQ.w * a); })";
static const char *AROUND_SKY_FS = R"(#version 300 es
precision highp float;
in vec3 vD; uniform samplerCube uTex; uniform float uDim; out vec4 o; void main() { o = vec4(textureLod(uTex, vD, 0.0).rgb * uDim, 1.0); })";

static void aroundDrop() {                                  // gStill.mx, render thread
    AroundState &a = gAround;
    for (auto &p : a.now.todo) AHardwareBuffer_release(p.b);
    a.now = {}; a.step = -1; a.done = false; a.alpha = 0;
    if (a.cube[0]) { glDeleteTextures(2, a.cube); a.cube[0] = a.cube[1] = 0; }
    if (a.fillTex) { glDeleteTextures(1, &a.fillTex); a.fillTex = 0; }
}
/** One picture as a texture, without copying it. */
static GLuint aroundTex(AHardwareBuffer *b, EGLImageKHR *image) {
    static auto client = (PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC) eglGetProcAddress("eglGetNativeClientBufferANDROID");
    static auto create = (PFNEGLCREATEIMAGEKHRPROC) eglGetProcAddress("eglCreateImageKHR");
    static auto target = (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC) eglGetProcAddress("glEGLImageTargetTexture2DOES");
    if (!client || !create || !target) return 0;
    const EGLint at[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
    *image = create(eglGetCurrentDisplay(), EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, client(b), at);
    if (*image == EGL_NO_IMAGE_KHR) return 0;
    GLuint t; glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t); target(GL_TEXTURE_2D, *image);
    for (GLenum k : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER}) glTexParameteri(GL_TEXTURE_2D, k, GL_LINEAR);
    for (GLenum k : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T}) glTexParameteri(GL_TEXTURE_2D, k, GL_CLAMP_TO_EDGE);
    return t;
}
/** One step of laying the pictures around you: first the soft colours, then one picture in each frame, the oldest first. */
static void tickAround(float dt) {                          // gStill.mx
    AroundState &a = gAround; StillState &s = gStill;
    if (!s.on || !s.headOk) return;
    if (a.next.come) { aroundDrop(); a.now = std::move(a.next); a.next = {}; }
    if (!a.now.come) return;
    if (a.done) { a.alpha = std::min(1.f, a.alpha + dt / 0.3f); return; }
    GLint fb = 0, vp[4]; glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fb); glGetIntegerv(GL_VIEWPORT, vp);
    if (!a.fbo) { glGenFramebuffers(1, &a.fbo); glGenVertexArrays(1, &a.vao); }
    glBindFramebuffer(GL_FRAMEBUFFER, a.fbo); glViewport(0, 0, AROUND_SIZE, AROUND_SIZE);
    glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_SCISSOR_TEST); glDisable(GL_BLEND); glDepthMask(GL_FALSE); glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE); glActiveTexture(GL_TEXTURE0);
    const auto side = [](GLuint prog, int i) { const char *n[3] = {"uM", "uS", "uT"}; for (int k = 0; k < 3; k++) glUniform3fv(glGetUniformLocation(prog, n[k]), 1, AROUND_SIDE[i] + k * 3); };
    if (a.step < 2) {
        if (a.step < 0) {
            a.step = 0; glGenTextures(2, a.cube);
            glGenTextures(1, &a.fillTex); glBindTexture(GL_TEXTURE_2D, a.fillTex); glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            glTexImage2D(GL_TEXTURE_2D, 0, G.srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, a.now.fw, a.now.fh, 0, GL_RGBA, GL_UNSIGNED_BYTE, a.now.fill.data());
            for (GLenum k : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER}) glTexParameteri(GL_TEXTURE_2D, k, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        const int e = a.step++;
        glBindTexture(GL_TEXTURE_CUBE_MAP, a.cube[e]); glTexStorage2D(GL_TEXTURE_CUBE_MAP, 1, G.srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, AROUND_SIZE, AROUND_SIZE);
        for (GLenum k : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER}) glTexParameteri(GL_TEXTURE_CUBE_MAP, k, GL_LINEAR);
        for (GLenum k : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T}) glTexParameteri(GL_TEXTURE_CUBE_MAP, k, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_CUBE_MAP, 0);
        if (!a.backProg) a.backProg = program(AROUND_BACK_VS, AROUND_BACK_FS);
        glUseProgram(a.backProg); glUniform1i(glGetUniformLocation(a.backProg, "uTex"), 0); glUniform2f(glGetUniformLocation(a.backProg, "uTexel"), 1.f / a.now.fw, 1.f / a.now.fh);
        glBindTexture(GL_TEXTURE_2D, a.fillTex); glBindVertexArray(a.vao);
        for (int i = 0; i < 6; i++) { glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, a.cube[e], 0); side(a.backProg, i); glDrawArrays(GL_TRIANGLES, 0, 3); }
    } else if (!a.now.todo.empty()) {
        const AroundState::Pic p = a.now.todo.front(); a.now.todo.erase(a.now.todo.begin());
        EGLImageKHR image = EGL_NO_IMAGE_KHR; const GLuint t = aroundTex(p.b, &image);
        if (t) {
            if (!a.picProg) a.picProg = program(AROUND_PIC_VS, AROUND_PIC_FS);
            glUseProgram(a.picProg); glUniform1i(glGetUniformLocation(a.picProg, "uTex"), 0); glUniform1f(glGetUniformLocation(a.picProg, "uLin"), G.srgb ? 1.f : 0.f);
            glEnable(GL_BLEND); glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            for (int e = 0; e < 2; e++) {
                const Q4 q = qmul(p.q, {s.eyes[e][4], s.eyes[e][5], s.eyes[e][6], s.eyes[e][7]}); glUniform4f(glGetUniformLocation(a.picProg, "uQ"), q.x, q.y, q.z, q.w);
                glBindVertexArray(s.vao[e]);
                for (int i = 0; i < 6; i++) { glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, a.cube[e], 0); side(a.picProg, i); glDrawElements(GL_TRIANGLES, s.count[e], GL_UNSIGNED_INT, (void *) (e ? (size_t) s.count[0] * 4 : 0)); }
            }
            glDisable(GL_BLEND); glBindTexture(GL_TEXTURE_2D, 0); glDeleteTextures(1, &t);
        }
        if (image != EGL_NO_IMAGE_KHR) { static auto destroy = (PFNEGLDESTROYIMAGEKHRPROC) eglGetProcAddress("eglDestroyImageKHR"); if (destroy) destroy(eglGetCurrentDisplay(), image); }
        AHardwareBuffer_release(p.b);
    } else { a.done = true; glDeleteTextures(1, &a.fillTex); a.fillTex = 0; std::vector<uint8_t>().swap(a.now.fill); }
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
    glBindVertexArray(0); glBindTexture(GL_TEXTURE_2D, 0); glBindFramebuffer(GL_FRAMEBUFFER, (GLuint) fb); glViewport(vp[0], vp[1], vp[2], vp[3]); glEnable(GL_DEPTH_TEST); glDepthMask(GL_TRUE);
}
static constexpr float STILL_STEP = 0.1f;             // between the dots, as a tangent

static const char *STILL_VS = R"(#version 300 es
layout(location=0) in vec3 aDir; layout(location=1) in vec2 aR; layout(location=2) in vec2 aG; layout(location=3) in vec2 aB; layout(location=4) in float aFade;
uniform mat4 uVP; out vec2 vR; out vec2 vG; out vec2 vB; out float vFade;
void main() { gl_Position = uVP * vec4(aDir * 50.0, 1.0); vR = aR; vG = aG; vB = aB; vFade = aFade; })";
static const char *STILL_FS = R"(#version 300 es
precision highp float;
in vec2 vR; in vec2 vG; in vec2 vB; in float vFade; uniform sampler2D uTex; uniform float uDim; out vec4 o;
void main() { o = vec4(vec3(texture(uTex, vR).r, texture(uTex, vG).g, texture(uTex, vB).b) * uDim, smoothstep(0.0, 1.0, vFade)); })";
// White dots on black where both tangents are a multiple of the step. Three thick ones tell where the middle is, and which way is right and up.
static const char *GRID_FS = R"(#version 300 es
precision highp float;
in vec2 vUV; uniform vec4 uTan; uniform float uStep; out vec4 o;
void main() {
  vec2 t = vec2(mix(uTan.x, uTan.y, vUV.x), mix(uTan.w, uTan.z, vUV.y));
  vec2 n = round(t / uStep); float d = length(t - n * uStep);
  bool big = (n.x == 0.0 && n.y == 0.0) || (n.x == 3.0 && n.y == 0.0) || (n.x == 0.0 && n.y == 2.0);
  float r = uStep * (big ? 0.26 : 0.12), px = fwidth(t.x);
  o = vec4(vec3(1.0 - smoothstep(r - px, r + px, d)), 1.0);
})";
static const char *GRID_VS = R"(#version 300 es
out vec2 vUV; void main() { vUV = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)); gl_Position = vec4(vUV * 2.0 - 1.0, 0.0, 1.0); })";

/** Over everything in this eye's picture. */
static void drawStillGrid(const XrFovf &f) {
    StillState &s = gStill;
    if (!s.gridProg) { s.gridProg = program(GRID_VS, GRID_FS); s.uTan = glGetUniformLocation(s.gridProg, "uTan"); }
    static GLuint empty = 0; if (!empty) glGenVertexArrays(1, &empty);
    glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glDisable(GL_CULL_FACE); glDisable(GL_SCISSOR_TEST); glDepthMask(GL_FALSE); glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glUseProgram(s.gridProg);
    glUniform4f(s.uTan, tanf(f.angleLeft), tanf(f.angleRight), tanf(f.angleUp), tanf(f.angleDown));
    glUniform1f(glGetUniformLocation(s.gridProg, "uStep"), STILL_STEP);
    glBindVertexArray(empty); glDrawArrays(GL_TRIANGLES, 0, 3); glBindVertexArray(0);
    glEnable(GL_DEPTH_TEST); glDepthMask(GL_TRUE);
}

/** Each frame, before the eyes: takes over a new picture or lets the old one go. */
static void tickStill(const Q4 &head, bool tracked, int64_t when, float dt) {
    StillState &s = gStill;
    std::lock_guard<std::mutex> lk(s.mx);
    if (gAround.wanted && tracked && gAround.poses.size() < 512) gAround.poses.push_back({when, head});
    if (s.drop) {
        s.drop = false; s.on = false; s.headOk = false; s.alpha = 0;
        aroundDrop();
        if (s.tex) { glDeleteTextures(1, &s.tex); s.tex = 0; }
        if (s.texNew) { glDeleteTextures(1, &s.texNew); s.texNew = 0; }
        s.rows = 0;
        if (!s.fresh) { std::vector<uint8_t>().swap(s.pic); }
    }
    if (s.fresh) {
        if (!s.texNew) {
            glGenTextures(1, &s.texNew); glBindTexture(GL_TEXTURE_2D, s.texNew);
            glTexStorage2D(GL_TEXTURE_2D, 1, G.srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, s.w, s.h);
            for (GLenum k : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER}) glTexParameteri(GL_TEXTURE_2D, k, GL_LINEAR);
            for (GLenum k : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T}) glTexParameteri(GL_TEXTURE_2D, k, GL_CLAMP_TO_EDGE);
            s.rows = 0;
        }
        glBindTexture(GL_TEXTURE_2D, s.texNew); glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        const int n = std::min(s.h - s.rows, 736);              // a third of it in one frame, so that nothing jerks
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, s.rows, s.w, n, GL_RGBA, GL_UNSIGNED_BYTE, s.pic.data() + (size_t) s.rows * s.w * 4);
        s.rows += n;
        if (s.rows >= s.h) {
            const int per = s.nx * s.ny;
            if (!s.ibo) glGenBuffers(1, &s.ibo);
            std::vector<uint32_t> ix; int from[2] = {0, 0};
            for (int e = 0; e < 2; e++) {
                from[e] = (int) ix.size();
                const float *m = s.mesh.data() + (size_t) e * per * 10;
                for (int y = 0; y + 1 < s.ny; y++) for (int x = 0; x + 1 < s.nx; x++) {
                    const uint32_t a = y * s.nx + x, q[4] = {a, a + 1, a + (uint32_t) s.nx, a + 1 + (uint32_t) s.nx};
                    bool ok = true; for (uint32_t v : q) ok = ok && m[v * 10 + 9] >= 0;
                    if (ok) for (int k : {0, 1, 2, 2, 1, 3}) ix.push_back(q[k]);
                }
                s.count[e] = (int) ix.size() - from[e];
                if (!s.vao[e]) { glGenVertexArrays(1, &s.vao[e]); glGenBuffers(1, &s.vbo[e]); }
                glBindVertexArray(s.vao[e]); glBindBuffer(GL_ARRAY_BUFFER, s.vbo[e]);
                glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr) per * 40, m, GL_STATIC_DRAW);
                const int size[5] = {3, 2, 2, 2, 1}; size_t at = 0;
                for (int k = 0; k < 5; k++) { glEnableVertexAttribArray(k); glVertexAttribPointer(k, size[k], GL_FLOAT, GL_FALSE, 40, (void *) at); at += size[k] * 4; }
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s.ibo);
            }
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr) ix.size() * 4, ix.data(), GL_STATIC_DRAW);
            glBindVertexArray(0);
            if (s.tex) glDeleteTextures(1, &s.tex);
            s.tex = s.texNew; s.texNew = 0; s.fresh = false; s.on = true; s.headOk = false; s.alpha = 0;
            std::vector<uint8_t>().swap(s.pic);
        }
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    if (s.on && !s.headOk && tracked) {                      // it stands where you looked when the menu opened, as upright as it was in the game
        s.head = head; s.headOk = true; gAround.base = head;
        if (gAround.shotOk) {
            const Q4 d = qmul(head, qconj(gAround.shot)); const float l = sqrtf(d.y * d.y + d.w * d.w);
            if (l > 0.1f) { gAround.base = {0, d.y / l, 0, d.w / l}; s.head = qmul(gAround.base, gAround.shot); }
        }
    }
    if (s.on && s.headOk) s.alpha = std::min(1.f, s.alpha + dt / 0.12f);
    tickAround(dt);
}
static bool stillOn() { return gStill.on && gStill.headOk; }

/** The game around you, as far away as the sky; the menu is in front of it. */
static void drawStill(int e, const XrView &v, float strength) {
    StillState &s = gStill;
    if (!stillOn() || !s.count[e]) return;
    if (!s.prog) { s.prog = program(STILL_VS, STILL_FS); s.uVP = glGetUniformLocation(s.prog, "uVP"); s.uTex = glGetUniformLocation(s.prog, "uTex"); s.uDim = glGetUniformLocation(s.prog, "uDim"); }
    // the eye turns with the head; at this distance only the difference to the moment of the picture counts
    const Q4 now = {v.pose.orientation.x, v.pose.orientation.y, v.pose.orientation.z, v.pose.orientation.w}, eye = {s.eyes[e][4], s.eyes[e][5], s.eyes[e][6], s.eyes[e][7]};
    const Q4 then = qmul(s.head, eye);
    const M4 vp = mmul(projFov(v.fov.angleLeft, v.fov.angleRight, v.fov.angleUp, v.fov.angleDown, 0.1f, 200.f), viewFromPose(v3(0, 0, 0), qmul(qconj(then), now)));
    glDisable(GL_DEPTH_TEST); glDepthMask(GL_FALSE); glDisable(GL_BLEND); glDisable(GL_CULL_FACE); glActiveTexture(GL_TEXTURE0);
    AroundState &a = gAround;
    if (!a.vao) glGenVertexArrays(1, &a.vao);
    if (!a.skyProg) a.skyProg = program(AROUND_SKY_VS, AROUND_SKY_FS);
    const Q4 at = qmul(qconj(a.base), now);
    glUseProgram(a.skyProg); glUniform1i(glGetUniformLocation(a.skyProg, "uTex"), 0); glUniform1f(glGetUniformLocation(a.skyProg, "uDim"), a.done ? strength * a.alpha * s.alpha : 0.f);
    glUniform4f(glGetUniformLocation(a.skyProg, "uTan"), tanf(v.fov.angleLeft), tanf(v.fov.angleRight), tanf(v.fov.angleUp), tanf(v.fov.angleDown)); glUniform4f(glGetUniformLocation(a.skyProg, "uQ"), at.x, at.y, at.z, at.w);
    glBindTexture(GL_TEXTURE_CUBE_MAP, a.done ? a.cube[e] : 0); glBindVertexArray(a.vao); glDrawArrays(GL_TRIANGLES, 0, 3); glBindTexture(GL_TEXTURE_CUBE_MAP, 0);
    glEnable(GL_BLEND); glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(s.prog); glUniformMatrix4fv(s.uVP, 1, GL_FALSE, vp.m); glUniform1i(s.uTex, 0); glUniform1f(s.uDim, strength * s.alpha);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, s.tex);
    glBindVertexArray(s.vao[e]);
    size_t from = e ? (size_t) s.count[0] * 4 : 0;
    glDrawElements(GL_TRIANGLES, s.count[e], GL_UNSIGNED_INT, (void *) from);
    glBindVertexArray(0); glBindTexture(GL_TEXTURE_2D, 0);
    glEnable(GL_DEPTH_TEST); glDepthMask(GL_TRUE);
}

extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeStillGrid(JNIEnv *, jclass, jboolean on) {
    std::lock_guard<std::mutex> lk(gStill.mx); gStill.grid = on; gStill.gridFrames = 0;
}
/** Both eyes (11 numbers each), then how many frames the grid has been shown. */
extern "C" JNIEXPORT jint JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeStillEyes(JNIEnv *env, jclass, jfloatArray out) {
    std::lock_guard<std::mutex> lk(gStill.mx);
    if (!gStill.eyesOk || env->GetArrayLength(out) < 22) return -1;
    env->SetFloatArrayRegion(out, 0, 22, &gStill.eyes[0][0]);
    return gStill.gridFrames;
}
/** A picture (RGBA, both eyes beside each other) with the nets that say what is where: direction, place for red, green and blue, strength. Null takes it away. */
extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeStill(JNIEnv *env, jclass, jobject rgba, jint w, jint h, jfloatArray mesh, jint nx, jint ny) {
    std::lock_guard<std::mutex> lk(gStill.mx);
    const uint8_t *p = rgba ? (const uint8_t *) env->GetDirectBufferAddress(rgba) : nullptr;
    if (!p) { gStill.fresh = false; gStill.drop = true; for (auto &o : gAround.next.todo) AHardwareBuffer_release(o.b); gAround.next = {}; return; }
    if (env->GetDirectBufferCapacity(rgba) < (jlong) w * h * 4 || env->GetArrayLength(mesh) < nx * ny * 20) return;
    if (gStill.texNew) gStill.drop = true;                  // one was still on its way
    gStill.pic.assign(p, p + (size_t) w * h * 4); gStill.w = w; gStill.h = h; gStill.nx = nx; gStill.ny = ny;
    gStill.mesh.resize((size_t) nx * ny * 20); env->GetFloatArrayRegion(mesh, 0, nx * ny * 20, gStill.mesh.data());
    gStill.rows = 0; gStill.fresh = true;
}
/** How the head was turned when the picture that comes now was taken, in the world of the pictures around it; null when nobody knows. Before nativeStill. */
extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeAroundFrom(JNIEnv *env, jclass, jfloatArray q) {
    std::lock_guard<std::mutex> lk(gStill.mx);
    float f[4] = {0, 0, 0, 1}; gAround.shotOk = q && env->GetArrayLength(q) >= 4;
    if (gAround.shotOk) env->GetFloatArrayRegion(q, 0, 4, f);
    gAround.shot = {f[0], f[1], f[2], f[3]};
}
/** What lies around: soft colours for every direction (RGBA), and pictures from old to new, each with the way the head was turned (4 numbers). */
extern "C" JNIEXPORT void JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeAround(JNIEnv *env, jclass, jbyteArray fill, jint w, jint h, jobjectArray pics, jfloatArray turns) {
    std::lock_guard<std::mutex> lk(gStill.mx);
    if (env->GetArrayLength(fill) < w * h * 4) return;
    AroundState::Set &a = gAround.next;
    for (auto &o : a.todo) AHardwareBuffer_release(o.b);
    a = {}; a.fill.resize((size_t) w * h * 4); env->GetByteArrayRegion(fill, 0, w * h * 4, (jbyte *) a.fill.data()); a.fw = w; a.fh = h;
    const int n = pics ? env->GetArrayLength(pics) : 0;
    for (int i = 0; i < n; i++) {
        jobject o = env->GetObjectArrayElement(pics, i); if (!o) continue;
        AHardwareBuffer *b = AHardwareBuffer_fromHardwareBuffer(env, o); env->DeleteLocalRef(o); if (!b) continue;
        float f[4]; env->GetFloatArrayRegion(turns, i * 4, 4, f);
        AHardwareBuffer_acquire(b); a.todo.push_back({b, {f[0], f[1], f[2], f[3]}});
    }
    a.come = true;
}
/** How the head was turned in each frame since the last call: time (ns) and turn, 5 numbers each. Null: no longer needed. */
extern "C" JNIEXPORT jint JNICALL Java_com_stormwiwormpi_metulas_MainActivity_nativeHeadPoses(JNIEnv *env, jclass, jdoubleArray out) {
    std::lock_guard<std::mutex> lk(gStill.mx);
    if (!out) { gAround.wanted = false; std::vector<AroundState::Pose>().swap(gAround.poses); return 0; }
    gAround.wanted = true;
    const int n = std::min((int) gAround.poses.size(), (int) env->GetArrayLength(out) / 5);
    for (int i = 0; i < n; i++) { const auto &p = gAround.poses[i]; const jdouble d[5] = {(double) p.t, p.q.x, p.q.y, p.q.z, p.q.w}; env->SetDoubleArrayRegion(out, i * 5, 5, d); }
    gAround.poses.clear();
    return n;
}
