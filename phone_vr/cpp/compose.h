// Puts the pictures of a VR game on the phone's screen: one view, or two behind the lenses of a phone viewer.
// Every layer is one pass over the eye's part of the screen; the shader follows each pixel's line of sight into the layer. The same shader and the
// same 192 bytes of numbers serve OpenGL ES and Vulkan.
#pragma once
#include "../../app/cpp/xmath.h"

struct Pose { V3 p{0, 0, 0}; Q4 q{0, 0, 0, 1}; };
static inline Pose pmul(const Pose &a, const Pose &b) { return {add(a.p, qrot(a.q, b.p)), qmul(a.q, b.q)}; }
static inline Pose pinv(const Pose &a) { Q4 c = qconj(a.q); return {qrot(c, mul(a.p, -1.f)), c}; }

struct Optics { bool on = false; float ipdMm = 63, k1 = .14f, k2 = .04f, scale = 1, vert = 0, shape = .55f, eyeFov = .82f; };

struct U {                  // std140
    float row[3][4];        // turns a line of sight from the eye into the layer; w: where the eye is, seen from the layer
    float disp[4];          // tangent of half the view, across and up; lenses on; kind of layer
    float lens[4];          // shift across, up; k1, k2
    float lens2[4];         // scale, shape, aspect, side
    float a[4];             // view: tan left, right, up, down | quad: w, h | cylinder: radius, angle, height | sphere: radius, angle, up, down
    float rect[4];          // part of the picture: x, y, w, h
    float scale[4], bias[4];
    float how[4];           // blend, alpha not multiplied in, linear numbers, picture upside down
    float more[4];          // page of the picture
};
static_assert(sizeof(U) == 192, "std140");
enum { L_VIEW, L_QUAD, L_CYLINDER, L_SPHERE };

#define COMPOSE_BODY R"(
void main() {
  vec2 p = vUV * 2.0 - 1.0;
  float mask = 1.0;
  if (u.disp.z > 0.5) {
    p += u.lens.xy;
    vec2 ps = p / max(0.55, u.lens2.x);
    float asp = max(0.75, u.lens2.z), shape = clamp(u.lens2.y, 0.0, 1.0);
    vec2 pa = vec2(ps.x * asp, ps.y);
    vec2 b = vec2(mix(0.86, 0.92 * asp, shape), mix(0.86, 0.90, shape));
    float rad = mix(min(b.x, b.y), 0.16, shape);
    vec2 q = abs(pa) - (b - vec2(rad));
    float sd = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - rad;
    mask = 1.0 - smoothstep(-0.018, 0.018, sd);
    if (mask <= 0.002) { o = vec4(0.0, 0.0, 0.0, 1.0); return; }
    float r2 = dot(ps, ps);
    p = ps * (1.0 + u.lens.z * r2 + u.lens.w * r2 * r2);
  }
  vec3 d = vec3(p * u.disp.xy, -1.0);
  vec3 r = vec3(dot(u.row[0].xyz, d), dot(u.row[1].xyz, d), dot(u.row[2].xyz, d));
  vec3 e = vec3(u.row[0].w, u.row[1].w, u.row[2].w);
  vec2 uv = vec2(-1.0);
  int kind = int(u.disp.w + 0.5);
  if (kind == 0) {
    if (r.z < 0.0) { vec2 t = r.xy / -r.z; uv = (t - vec2(u.a.x, u.a.w)) / vec2(u.a.y - u.a.x, u.a.z - u.a.w); }
  } else if (kind == 1) {
    float t = -e.z / r.z;
    if (t > 0.0) uv = (e.xy + t * r.xy) / u.a.xy + 0.5;
  } else if (kind == 2) {
    float A = dot(r.xz, r.xz), B = dot(e.xz, r.xz), C = dot(e.xz, e.xz) - u.a.x * u.a.x, D = B * B - A * C;
    if (D > 0.0) { float t = (-B + sqrt(D)) / A; vec3 h = e + t * r; if (t > 0.0) uv = vec2(atan(h.x, -h.z) / u.a.y, h.y / u.a.z) + 0.5; }
  } else {
    vec3 h = r;
    if (u.a.x > 0.0) { float A = dot(r, r), B = dot(e, r), C = dot(e, e) - u.a.x * u.a.x, D = B * B - A * C; if (D > 0.0) h = e + (-B + sqrt(D)) / A * r; }
    uv = vec2(atan(h.x, -h.z) / u.a.y + 0.5, (asin(clamp(h.y / length(h), -1.0, 1.0)) - u.a.w) / (u.a.z - u.a.w));
  }
  bool out_ = uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0;
  if (out_) { o = kind == 0 && u.how.x < 0.5 ? vec4(0.0, 0.0, 0.0, 1.0) : vec4(0.0); return; }
  if (u.how.w > 0.5) uv.y = 1.0 - uv.y;
  uv = u.rect.xy + uv * u.rect.zw;
  vec4 c = FETCH;
  c = c * u.scale + u.bias;
  if (u.how.z > 0.5) c.rgb = mix(c.rgb * 12.92, 1.055 * pow(max(c.rgb, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055, step(0.0031308, c.rgb));
  if (u.how.x < 0.5) c.a = 1.0;
  else if (u.how.y > 0.5) c.rgb *= c.a;
  if (u.disp.z > 0.5) c.rgb *= mask * (1.0 - smoothstep(0.68, 1.08, length(p * vec2(u.lens2.z, 1.0))) * 0.16);
  o = c;
}
)"
#define COMPOSE_BLOCK "{ vec4 row[3]; vec4 disp; vec4 lens; vec4 lens2; vec4 a; vec4 rect; vec4 scale; vec4 bias; vec4 how; vec4 more; } u;\n"
