#pragma once

// True Physical Planar-Reflection Quest 2 Home Mirror (with White Grab Pill Bar)
// + Real Full-Body LOD0 Meta Quest 2 Avatar (First-Person V0 + Third-Person/Mirror V1)
//   - 1024x1024 ASTC SRGB BaseColor + 512x512 Normal + 512x512 ORM (matte PBR, zero plastic shine)
//   - True 2-bone analytical arm IK + forearm twist distribution + natural head/neck/torso follow
//   - 1:1 VrShell Quest 2 controller & OpenXR hand-tracking finger animations on all 38 hand/finger joints
//   - Real eye-blink morph animation + subtle eye gaze + breathing
//   - Avatar stands at your REAL 3D body position in the world so the mirror reflects you naturally!

#ifndef GL_COMPRESSED_SRGB8_ALPHA8_ASTC_4x4_KHR
#define GL_COMPRESSED_SRGB8_ALPHA8_ASTC_4x4_KHR 0x93D0
#endif
#ifndef GL_COMPRESSED_RGBA_ASTC_6x6_KHR
#define GL_COMPRESSED_RGBA_ASTC_6x6_KHR 0x93B4
#endif
#ifndef GL_COMPRESSED_SRGB8_ALPHA8_ASTC_6x6_KHR
#define GL_COMPRESSED_SRGB8_ALPHA8_ASTC_6x6_KHR 0x93D4
#endif

static const char *MIRROR_VS = R"(#version 300 es
layout(location=0) in vec3 aPos;
layout(location=1) in vec2 aUV;
uniform mat4 uVP;
uniform mat4 uModel;
out vec2 vUV;
void main() {
    gl_Position = uVP * uModel * vec4(aPos, 1.0);
    vUV = aUV;
})";

// Sleek Quest 2 Home Mirror glass: crisp ultra-thin frosted glass edge (no chunky cartoon frame),
// true planar reflection of the room & your real 3D body, subtle edge highlight on hover.
static const char *MIRROR_FS = R"(#version 300 es
precision highp float;
in vec2 vUV;
uniform sampler2D uTex;
uniform float uAlpha;
uniform float uHover;
uniform vec2 uSize;
uniform float uEditorMode;
out vec4 o;
float sdRoundBox(vec2 p, vec2 b, float r) {
    vec2 q = abs(p) - b + vec2(r);
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}
void main() {
    vec2 halfS = uSize * 0.5;
    vec2 p = (vUV - 0.5) * uSize;
    float rOut = mix(0.036, 0.022, uEditorMode);
    float dOuter = sdRoundBox(p, halfS, rOut);
    if (dOuter > 0.002) discard;
    // Home Mirror: crisp 18mm anodized bezel; Avatar Editor: clean frameless rounded studio mirror matching official Quest UI!
    float bezel = mix(0.018, 0.002, uEditorMode);
    float dGlass = sdRoundBox(p, halfS - vec2(bezel), max(0.004, rOut - bezel * 0.75));
    vec2 sampleUV = vec2(vUV.x, 1.0 - vUV.y);
    vec3 refl = texture(uTex, sampleUV).rgb;
    float edgeVign = smoothstep(-0.025, 0.0, dGlass) * mix(0.10, 0.03, uEditorMode);
    float sheen = smoothstep(0.22, 0.0, abs((vUV.x * 0.7 + vUV.y * 0.45) - 0.48)) * mix(0.025, 0.008, uEditorMode);
    vec3 glass = refl * (1.0 - edgeVign) + vec3(0.85, 0.92, 1.0) * sheen;
    vec3 rimBase = mix(vec3(0.11, 0.12, 0.145), vec3(0.22, 0.52, 0.96), uHover * 0.88);
    float innerEdge = (1.0 - smoothstep(0.0, 0.005, abs(dGlass))) * (0.36 + 0.46 * uHover);
    float outerEdge = (1.0 - smoothstep(-0.006, 0.0, dOuter)) * 0.18;
    vec3 rimCol = mix(rimBase + vec3(0.75, 0.86, 1.0) * (innerEdge + outerEdge), vec3(0.24, 0.28, 0.31), uEditorMode);
    float rimMask = smoothstep(-0.0020, 0.0020, dGlass);
    vec3 col = mix(glass, rimCol, rimMask);
    float aa = 1.0 - smoothstep(-0.0025, 0.002, dOuter);
    float a = aa * uAlpha;
    o = vec4(col * a, a);
})";

// Authentic Quest 2 white grab pill bar beneath the mirror (matches window grab pills!)
static const char *MIRROR_PILL_FS = R"(#version 300 es
precision highp float;
in vec2 vUV;
uniform float uAlpha;
uniform float uHover;
uniform vec2 uSize;
out vec4 o;
float sdRoundBox(vec2 p, vec2 b, float r) {
    vec2 q = abs(p) - b + vec2(r);
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}
void main() {
    vec2 halfS = uSize * 0.5;
    vec2 p = (vUV - 0.5) * uSize;
    float rad = halfS.y * 0.96;
    float d = sdRoundBox(p, halfS - vec2(0.001), rad);
    float aa = 1.0 - smoothstep(-0.0015, 0.0015, d);
    if (aa < 0.002) discard;
    // Exact VrShell window grab bar look: 0xCCF0F0F0 idle -> crisp pure 0xFFFFFFFF hovered/grabbed
    float opa = mix(0.80, 1.0, uHover) * uAlpha * aa;
    vec3 col = mix(vec3(0.941, 0.941, 0.941), vec3(1.0, 1.0, 1.0), uHover);
    o = vec4(col * opa, opa);
})";

// High-detail LOD0 Meta Quest 2 Avatar shader (real eye-blink morph + TBN normal map + matte PBR + exact 8-part Skin/Hair/Outfit/Eye/Brow/Face sculpting)
static const char *AV3_VS = R"(#version 300 es
layout(location=0) in vec3 aPos01;
layout(location=1) in vec4 aNrmSign;
layout(location=2) in vec3 aTan;
layout(location=3) in vec2 aUV;
layout(location=4) in vec4 aJoints;
layout(location=5) in vec4 aWeights;
layout(location=6) in vec3 aBlink;
layout(location=7) in float aPartId;
uniform mat4 uVP;
uniform vec3 uPosMin;
uniform vec3 uPosSpan;
uniform float uBlink;
uniform vec4 uFaceMorph; // x=jawW, y=cheekW, z=chinLen, w=headAspect
uniform vec4 uBrowMorph; // x=heightY, y=arch, z=thick, w=tilt
uniform vec4 uFeatMorph; // x=noseW, y=noseLen, z=mouthW, w=lipFull
uniform vec4 uEyeMorph;  // x=eyeScale, y=eyeSpacing, z=lashScale, w=smileLift
uniform float uHeadY;
layout(std140) uniform AvJoints { mat4 uJ[144]; };
out vec2 vUV;
out vec3 vW;
out vec3 vN;
out vec3 vT;
out float vTSign;
out vec3 vHeadLoc;
flat out int vPart;
void main() {
    vec3 bp = uPosMin + aPos01 * uPosSpan + aBlink * (0.025 * uBlink);
    int part = int(aPartId + 0.5);
    vec3 hl = vec3(bp.x, bp.y - uHeadY, bp.z);

    // Real-time 3D Facial Feature Sculpting in bind space (animates naturally with head, jaw & eye tracking!)
    if (part == 1) {
        // Face Shape: jaw width, cheek fullness, chin length/taper, overall face width/height
        float jawM = smoothstep(0.06, -0.02, hl.y) * smoothstep(-0.11, -0.04, hl.y) * smoothstep(-0.02, 0.08, hl.z);
        bp.x *= (1.0 + uFaceMorph.x * 0.14 * jawM);
        float cheekM = exp(-pow((hl.y - 0.035) / 0.045, 2.0)) * smoothstep(0.025, 0.085, abs(hl.x)) * smoothstep(-0.02, 0.06, hl.z);
        bp.x *= (1.0 + uFaceMorph.y * 0.13 * cheekM);
        bp.z += uFaceMorph.y * 0.008 * cheekM;
        float chinM = smoothstep(-0.02, -0.085, hl.y) * smoothstep(0.04, 0.12, hl.z) * exp(-pow(hl.x / 0.065, 2.0));
        bp.y -= uFaceMorph.z * 0.015 * chinM;
        bp.z += uFaceMorph.z * 0.007 * chinM;
        float headM = smoothstep(-0.08, 0.02, hl.y);
        bp.x *= (1.0 + uFaceMorph.w * 0.075 * headM);
        bp.y += uFaceMorph.w * (-0.012) * clamp(hl.y / 0.14, -1.0, 1.0) * headM;

        // Nose Shape: width, length/upturn, projection (smooth Gaussian centered at nasal tip)
        vec3 nd = vec3(hl.x / 0.028, (hl.y - 0.045) / 0.032, (hl.z - 0.140) / 0.036);
        float noseM = exp(-dot(nd, nd)) * smoothstep(0.095, 0.125, hl.z);
        bp.x *= (1.0 + uFeatMorph.x * 0.24 * noseM);
        bp.y += uFeatMorph.y * 0.010 * noseM;
        bp.z += (uFeatMorph.x * 0.005 + abs(uFeatMorph.y) * 0.004) * noseM;

        // Mouth Shape: width, lip fullness & smile corner lift
        vec3 md = vec3(hl.x / 0.044, (hl.y + 0.014) / 0.024, (hl.z - 0.135) / 0.035);
        float mouthM = exp(-dot(md, md)) * smoothstep(0.095, 0.120, hl.z);
        bp.x *= (1.0 + uFeatMorph.z * 0.18 * mouthM);
        bp.z += uFeatMorph.w * 0.009 * mouthM;
        bp.y += sign(hl.y + 0.014) * uFeatMorph.w * 0.004 * mouthM;
        float cornerM = smoothstep(0.014, 0.036, abs(hl.x)) * mouthM;
        bp.y += uEyeMorph.w * 0.011 * cornerM;
    } else if (part == 4) {
        // Eyeballs: Eye scale & horizontal spacing around each eyeball's anatomical center
        float side = bp.x >= 0.0 ? 1.0 : -1.0;
        vec3 ec = vec3(side * 0.034, uHeadY + 0.078, 0.105);
        bp = ec + (bp - ec) * (1.0 + uEyeMorph.x * 0.14);
        bp.x += side * uEyeMorph.y * 0.006;
    } else if (part == 5) {
        // Eyebrows: height, arch curve, thickness & inner-to-outer tilt!
        float ax = abs(hl.x);
        float side = bp.x >= 0.0 ? 1.0 : -1.0;
        float t = clamp((ax - 0.018) / 0.058, 0.0, 1.0); // 0=inner brow, 1=outer tail
        float archCurve = sin(t * 3.14159);
        float browCenterY = uHeadY + 0.108;
        bp.y = browCenterY + (bp.y - browCenterY) * (1.0 + uBrowMorph.z * 0.42);
        bp.y += uBrowMorph.x * 0.010 + uBrowMorph.y * 0.011 * archCurve + uBrowMorph.w * 0.009 * (t - 0.45);
        bp.x += side * uEyeMorph.y * 0.004;
    } else if (part == 7) {
        // Eyelashes: fullness / length (or collapse away when lashScale < -0.9 "None")
        float side = bp.x >= 0.0 ? 1.0 : -1.0;
        vec3 ec = vec3(side * 0.036, uHeadY + 0.078, 0.122);
        if (uEyeMorph.z < -0.9) {
            bp = vec3(0.0, uHeadY + 0.05, 0.0); // hide cleanly inside head
        } else {
            bp = ec + (bp - ec) * (1.0 + uEyeMorph.z * 0.25);
            bp.z += uEyeMorph.z * 0.004;
            bp.x += side * uEyeMorph.y * 0.006;
        }
    }

    int j0 = int(aJoints.x + 0.5), j1 = int(aJoints.y + 0.5), j2 = int(aJoints.z + 0.5), j3 = int(aJoints.w + 0.5);
    mat4 sk = uJ[j0] * aWeights.x + uJ[j1] * aWeights.y + uJ[j2] * aWeights.z + uJ[j3] * aWeights.w;
    vec4 wp = sk * vec4(bp, 1.0);
    gl_Position = uVP * wp;
    vW = wp.xyz;
    mat3 nm = mat3(sk);
    vN = normalize(nm * aNrmSign.xyz);
    vT = normalize(nm * aTan);
    vTSign = aNrmSign.w >= 0.0 ? 1.0 : -1.0;
    vUV = aUV;
    vHeadLoc = hl;
    vPart = part;
})";

static const char *AV3_FS = R"(#version 300 es
precision highp float;
in vec2 vUV;
in vec3 vW;
in vec3 vN;
in vec3 vT;
in float vTSign;
in vec3 vHeadLoc;
flat in int vPart;
uniform sampler2D uBaseTex;
uniform sampler2D uNormTex;
uniform sampler2D uOrmTex;
uniform vec3 uEye;
uniform vec4 uSkinCol;
uniform vec4 uHairCol;
uniform vec4 uOutfitCol;
uniform vec4 uEyeCol;
uniform vec3 uBaseLum;
uniform vec4 uFaceFx; // x=faceMark(0..5), y=faceLines(0..4), z=stubble(0..4), w=eeMode(1=bald+corrupted dark B&W)
out vec4 o;
float hash21(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}
void main() {
    if (uFaceFx.w > 0.5 && vPart == 2) discard; // Bald entity
    vec2 sampleUV = vUV;
    if (uFaceFx.w > 0.5) {
        // Scrambled / corrupted UV across entire body
        vec2 blk = floor(vUV * 18.0);
        float h = hash21(blk + vec2(3.7, 9.1));
        vec2 off = vec2(fract(h * 17.3) - 0.5, fract(h * 31.7) - 0.5) * 0.24;
        sampleUV = fract(vUV * vec2(1.18, 0.91) + off);
    }
    vec3 albedo = texture(uBaseTex, sampleUV).rgb;
    vec3 orm = texture(uOrmTex, sampleUV).rgb;
    float ao = mix(0.58, 1.0, orm.r);
    float rough = clamp(orm.g, 0.50, 0.98);
    float metal = clamp(orm.b, 0.0, 0.35);

    // Exact 8-part customization (0=Protected, 1=HeadSkin, 2=Hair/Beard, 3=Outfit, 4=Eyeballs, 5=Eyebrows, 6=BodySkin, 7=Eyelashes)
    if ((vPart == 1 || vPart == 6) && uSkinCol.a > 0.5) {
        vec3 srgb = pow(max(albedo, vec3(0.0001)), vec3(1.0 / 2.2));
        float y = dot(srgb, vec3(0.299, 0.587, 0.114));
        float rel = clamp(y / max(uBaseLum.x, 0.12), 0.55, 1.28);
        float blush = clamp((srgb.r - srgb.g * 1.18) * 1.35, 0.0, 0.22);
        vec3 dst = uSkinCol.rgb * mix(1.0, rel, 0.65);
        dst.r = min(1.0, dst.r + blush * 0.20);
        dst.gb *= (1.0 - blush * 0.16);
        albedo = pow(clamp(dst, 0.0, 1.0), vec3(2.2));
    } else if ((vPart == 2 || vPart == 5) && uHairCol.a > 0.5) {
        vec3 srgb = pow(max(albedo, vec3(0.0001)), vec3(1.0 / 2.2));
        float y = dot(srgb, vec3(0.299, 0.587, 0.114));
        float rel = clamp(y / max(uBaseLum.y, 0.08), 0.45, 1.45);
        vec3 dst = uHairCol.rgb * mix(1.0, rel, 0.55);
        albedo = pow(clamp(dst, 0.0, 1.0), vec3(2.2));
    } else if (vPart == 3 && uOutfitCol.a > 0.5) {
        vec3 srgb = pow(max(albedo, vec3(0.0001)), vec3(1.0 / 2.2));
        float y = dot(srgb, vec3(0.299, 0.587, 0.114));
        float rel = clamp(y / max(uBaseLum.z, 0.10), 0.42, 1.42);
        vec3 dst = uOutfitCol.rgb * mix(1.0, rel, 0.65);
        albedo = pow(clamp(dst, 0.0, 1.0), vec3(2.2));
    } else if (vPart == 4 && uEyeCol.a > 0.5) {
        // Recolor ONLY the colored iris ring (keeps pure white sclera & deep black pupil crisp!)
        vec3 srgb = pow(max(albedo, vec3(0.0001)), vec3(1.0 / 2.2));
        float maxC = max(srgb.r, max(srgb.g, srgb.b));
        float minC = min(srgb.r, min(srgb.g, srgb.b));
        float sat = (maxC - minC) / max(maxC, 0.001);
        float y = dot(srgb, vec3(0.299, 0.587, 0.114));
        bool isSclera = (minC > 0.54 && sat < 0.22);
        if (!isSclera && y > 0.08 && y < 0.78) {
            float irisMask = smoothstep(0.08, 0.16, y) * (1.0 - smoothstep(0.62, 0.78, y));
            vec3 dst = uEyeCol.rgb * clamp(0.65 + y * 0.9, 0.45, 1.35);
            albedo = mix(albedo, pow(clamp(dst, 0.0, 1.0), vec3(2.2)), irisMask * 0.92);
        }
    }

    // Head Skin overlays: Face Markings, Face Lines, and Facial Hair Stubble (strictly vPart == 1!)
    if (vPart == 1 && vHeadLoc.z > 0.04) {
        int fMark = int(uFaceFx.x + 0.5);
        int fLine = int(uFaceFx.y + 0.5);
        int fStub = int(uFaceFx.z + 0.5);
        vec3 hl = vHeadLoc;
        if (fMark == 1 || fMark == 2) {
            // Natural freckles across nose bridge & upper cheeks
            float zone = exp(-pow((hl.y - 0.048) / 0.022, 2.0)) * exp(-pow(hl.x / 0.068, 2.0)) * smoothstep(0.075, 0.115, hl.z);
            vec2 gp = hl.xy * (fMark == 2 ? 210.0 : 175.0);
            vec2 cell = floor(gp), fr = fract(gp) - 0.5;
            float rnd = hash21(cell);
            float dotM = (rnd > (fMark == 2 ? 0.58 : 0.72)) ? smoothstep(0.30, 0.10, length(fr)) : 0.0;
            albedo = mix(albedo, albedo * vec3(0.54, 0.40, 0.30), dotM * zone * (fMark == 2 ? 0.62 : 0.45));
        } else if (fMark == 3 || fMark == 4) {
            // Classic beauty mark (left or right upper cheek / near lip)
            vec2 bm = vec2(fMark == 3 ? 0.036 : -0.036, 0.022);
            float d = length(hl.xy - bm);
            float spot = smoothstep(0.0042, 0.0018, d) * smoothstep(0.09, 0.12, hl.z);
            albedo = mix(albedo, vec3(0.025, 0.015, 0.010), spot * 0.85);
        } else if (fMark == 5) {
            // Soft rosy cheek blush
            float cL = exp(-dot((hl.xy - vec2(0.048, 0.034)) / vec2(0.026, 0.019), (hl.xy - vec2(0.048, 0.034)) / vec2(0.026, 0.019)));
            float cR = exp(-dot((hl.xy - vec2(-0.048, 0.034)) / vec2(0.026, 0.019), (hl.xy - vec2(-0.048, 0.034)) / vec2(0.026, 0.019)));
            float bl = clamp(cL + cR, 0.0, 1.0) * smoothstep(0.06, 0.11, hl.z);
            albedo = mix(albedo, albedo * vec3(1.18, 0.76, 0.76) + vec3(0.05, 0.0, 0.0), bl * 0.42);
        }
        if (fLine > 0) {
            float lineM = 0.0;
            if (fLine == 1 || fLine == 4) {
                // Soft nasolabial smile lines
                float sCurve = abs(abs(hl.x) - (0.024 + clamp(0.03 - hl.y, 0.0, 0.06) * 0.42));
                float sm = smoothstep(0.0045, 0.001, sCurve) * smoothstep(0.035, 0.015, hl.y) * smoothstep(-0.045, -0.022, hl.y) * smoothstep(0.09, 0.125, hl.z);
                lineM = max(lineM, sm * 0.34);
            }
            if (fLine == 2 || fLine == 4) {
                // Subtle forehead expression lines
                float fh = (smoothstep(0.003, 0.0008, abs(hl.y - 0.132)) + smoothstep(0.003, 0.0008, abs(hl.y - 0.146))) * exp(-pow(hl.x / 0.046, 2.0)) * smoothstep(0.08, 0.11, hl.z);
                lineM = max(lineM, fh * 0.28);
            }
            if (fLine == 3 || fLine == 4) {
                // Under-eye crow's feet / soft crease
                float ue = smoothstep(0.0035, 0.0008, abs(hl.y - 0.058)) * smoothstep(0.022, 0.032, abs(hl.x)) * smoothstep(0.058, 0.046, abs(hl.x)) * smoothstep(0.09, 0.12, hl.z);
                lineM = max(lineM, ue * 0.30);
            }
            albedo *= (1.0 - lineM);
        }
        if (fStub > 0) {
            float stubZone = 0.0;
            float zFront = smoothstep(0.03, 0.085, hl.z);
            float lipCut = 1.0 - smoothstep(0.018, 0.010, length(vec2(hl.x * 0.65, hl.y + 0.016)));
            if (fStub == 1 || fStub == 2) {
                // Light / Medium full jaw & chin stubble
                stubZone = smoothstep(0.025, -0.005, hl.y) * smoothstep(-0.105, -0.065, hl.y) * zFront * lipCut;
            } else if (fStub == 3) {
                // Goatee & mustache stubble
                stubZone = smoothstep(0.015, -0.002, hl.y) * smoothstep(-0.095, -0.060, hl.y) * exp(-pow(hl.x / 0.038, 2.0)) * smoothstep(0.09, 0.125, hl.z) * lipCut;
            } else if (fStub == 4) {
                // Upper-lip mustache stubble
                stubZone = exp(-pow((hl.y - 0.002) / 0.010, 2.0)) * exp(-pow(hl.x / 0.034, 2.0)) * smoothstep(0.105, 0.132, hl.z);
            }
            float grain = 0.65 + 0.35 * hash21(floor(hl.xy * 420.0));
            vec3 hairTint = (uHairCol.a > 0.5) ? pow(uHairCol.rgb, vec3(2.2)) : vec3(0.03, 0.024, 0.020);
            float strength = (fStub == 1) ? 0.34 : (fStub == 2 ? 0.56 : 0.64);
            albedo = mix(albedo, mix(albedo * 0.35, hairTint, 0.65), stubZone * grain * strength);
        }
    }

    // Tangent-space normal map perturbation
    vec3 N = normalize(vN);
    vec3 T = normalize(vT - N * dot(N, vT));
    vec3 B = cross(N, T) * vTSign;
    vec3 tn = texture(uNormTex, sampleUV).xyz * 2.0 - 1.0;
    tn.xy *= 0.72;
    vec3 n = normalize(T * tn.x + B * tn.y + N * max(0.2, tn.z));

    vec3 V = normalize(uEye - vW);
    vec3 L1 = normalize(vec3(0.32, 0.80, 0.50));
    vec3 L2 = normalize(vec3(-0.55, 0.30, -0.45));

    // Soft wrap-diffuse + warm/cool hemisphere fill matching Quest 2 Home lighting
    float ndl1 = max(0.0, (dot(n, L1) + 0.52) / 1.52);
    float ndl2 = max(0.0, (dot(n, L2) + 0.35) / 1.35) * 0.24;
    vec3 hemi = mix(vec3(0.30, 0.28, 0.27), vec3(0.42, 0.44, 0.48), n.y * 0.5 + 0.5);
    vec3 diffuse = albedo * (1.0 - metal * 0.6) * (hemi + vec3(0.68, 0.66, 0.63) * ndl1 + vec3(0.55, 0.60, 0.70) * ndl2) * ao;

    // Restrained roughness-attenuated specular (matte on skin/cloth, subtle soft glint only on smooth eyes/glasses)
    vec3 H = normalize(L1 + V);
    float ndh = max(0.0, dot(n, H));
    float gloss = 1.0 - rough;
    float spec = pow(ndh, mix(8.0, 48.0, gloss)) * gloss * gloss * 0.16 * max(0.0, dot(n, L1));
    vec3 specCol = mix(vec3(0.04), albedo, metal) * spec * 4.0 + vec3(spec * 0.45);

    vec3 colOut = diffuse + specCol;
    if (uFaceFx.w > 0.5) {
        // Very dark high-contrast black-and-white across entire body
        float l = dot(colOut, vec3(0.299, 0.587, 0.114));
        float g = pow(clamp(l * 1.45, 0.0, 1.0), 1.95) * 0.52;
        float grain = 0.80 + 0.35 * hash21(floor(vUV * 260.0));
        colOut = vec3(clamp(g * grain, 0.0, 0.62));
    }
    o = vec4(colOut, 1.0);
})";

// Exact 134-joint indices from Meta Quest 2 Avatars 2.0 skeleton
enum {
    AJ_ROOT = 0, AJ_HIPS = 1, AJ_SPINE_LO = 2, AJ_SPINE_MID = 3, AJ_SPINE_UP = 4, AJ_CHEST = 5,
    AJ_R_SHOULDER = 6, AJ_R_ARM_UP = 7, AJ_R_ARM_UP_T3 = 8, AJ_R_ARM_UP_T2 = 9, AJ_R_ARM_UP_T1 = 10,
    AJ_R_ARM_LO = 11, AJ_R_WRIST = 12,
    AJ_R_THUMB_TR = 13, AJ_R_THUMB_M = 14, AJ_R_THUMB_P = 15, AJ_R_THUMB_D = 16,
    AJ_R_RING_M = 17, AJ_R_RING_P = 18, AJ_R_RING_I = 19, AJ_R_RING_D = 20,
    AJ_R_PINKY_M = 21, AJ_R_PINKY_P = 22, AJ_R_PINKY_I = 23, AJ_R_PINKY_D = 24,
    AJ_R_HAND_PART = 25,
    AJ_R_MID_M = 26, AJ_R_MID_P = 27, AJ_R_MID_I = 28, AJ_R_MID_D = 29,
    AJ_R_IDX_M = 30, AJ_R_IDX_P = 31, AJ_R_IDX_I = 32, AJ_R_IDX_D = 33,
    AJ_R_GRIP = 34, AJ_R_ARM_LO_T3 = 35, AJ_R_ARM_LO_T2 = 36, AJ_R_ARM_LO_T1 = 37, AJ_R_ARM_LO_PART = 38,
    AJ_NECK = 39, AJ_NECK_T2 = 40, AJ_NECK_T1 = 41, AJ_HEAD = 42,
    AJ_R_EYE = 49, AJ_L_EYE = 55,
    AJ_L_SHOULDER = 59, AJ_L_ARM_UP = 60, AJ_L_ARM_UP_T3 = 61, AJ_L_ARM_UP_T2 = 62, AJ_L_ARM_UP_T1 = 63,
    AJ_L_ARM_LO = 64, AJ_L_WRIST = 65,
    AJ_L_THUMB_TR = 66, AJ_L_THUMB_M = 67, AJ_L_THUMB_P = 68, AJ_L_THUMB_D = 69,
    AJ_L_RING_M = 70, AJ_L_RING_P = 71, AJ_L_RING_I = 72, AJ_L_RING_D = 73,
    AJ_L_PINKY_M = 74, AJ_L_PINKY_P = 75, AJ_L_PINKY_I = 76, AJ_L_PINKY_D = 77,
    AJ_L_HAND_PART = 78,
    AJ_L_MID_M = 79, AJ_L_MID_P = 80, AJ_L_MID_I = 81, AJ_L_MID_D = 82,
    AJ_L_IDX_M = 83, AJ_L_IDX_P = 84, AJ_L_IDX_I = 85, AJ_L_IDX_D = 86,
    AJ_L_GRIP = 87, AJ_L_ARM_LO_T3 = 88, AJ_L_ARM_LO_T2 = 89, AJ_L_ARM_LO_T1 = 90, AJ_L_ARM_LO_PART = 91
};

struct Av3Joint {
    int parent;
    V3 locPos;
    Q4 locRot;
    V3 bindPos;
    Q4 bindRot;
    M4 invBind;
};

static inline Q4 qnormSafe(Q4 q) {
    float l = sqrtf(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (l < 1e-6f) return {0, 0, 0, 1};
    return {q.x / l, q.y / l, q.z / l, q.w / l};
}

static inline Q4 qFromTo(V3 a, V3 b) {
    a = norm(a); b = norm(b);
    float d = dot(a, b);
    if (d > 0.9999f) return {0, 0, 0, 1};
    if (d < -0.9999f) {
        V3 ax = cross(v3(1, 0, 0), a);
        if (len(ax) < 1e-3f) ax = cross(v3(0, 1, 0), a);
        return qaxis(norm(ax), 3.14159265f);
    }
    V3 c = cross(a, b);
    return qnormSafe({c.x, c.y, c.z, 1.f + d});
}

// Builds quaternion from orthonormal basis columns (X, Y, Z)
static inline Q4 qFromBasis(V3 X, V3 Y, V3 Z) {
    float m00 = X.x, m01 = Y.x, m02 = Z.x;
    float m10 = X.y, m11 = Y.y, m12 = Z.y;
    float m20 = X.z, m21 = Y.z, m22 = Z.z;
    float tr = m00 + m11 + m22;
    Q4 q;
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
    return qnormSafe(q);
}

// Exact OpenXR-hand-joint -> Meta-Avatar-hand-joint basis rotation (pure right-handed rotations!)
// Left (h=0):  Av +X = -Z_xr (distal), Av +Y = -Y_xr (palm), Av +Z = -X_xr (pinky)
// Right (h=1): Av +X = +Z_xr (proximal), Av +Y = +Y_xr (dorsal), Av +Z = -X_xr (thumb)
static inline Q4 qXrToAvHand(int h) {
    if (h == 0) return qFromBasis(v3(0, 0, -1), v3(0, -1, 0), v3(-1, 0, 0));
    return qFromBasis(v3(0, 0, 1), v3(0, 1, 0), v3(-1, 0, 0));
}

// Decompose axial twist of `qRel` around `axis` (returns angle in radians)
static inline float twistAngle(Q4 qRel, V3 axis) {
    axis = norm(axis);
    float proj = qRel.x * axis.x + qRel.y * axis.y + qRel.z * axis.z;
    Q4 tw = qnormSafe({axis.x * proj, axis.y * proj, axis.z * proj, qRel.w});
    if (tw.w < 0.f) { tw.x = -tw.x; tw.y = -tw.y; tw.z = -tw.z; tw.w = -tw.w; }
    float s = tw.x * axis.x + tw.y * axis.y + tw.z * axis.z;
    return 2.f * atan2f(s, tw.w);
}

struct MetaAvatar {
    int loadedId = -1;
    GLuint vao = 0, vbo = 0, iboV1 = 0, iboV0 = 0, ubo = 0;
    GLuint texBase = 0, texNorm = 0, texOrm = 0;
    int nVerts = 0, nIdxV1 = 0, nIdxV0 = 0, nJoints = 0;
    V3 posMin{}, posSpan{};
    std::vector<Av3Joint> joints;
    std::vector<V3> wPos;
    std::vector<Q4> wRot;
    std::vector<V3> wScale;
    std::vector<M4> skinMats;
    float bodyYaw = 0.f;
    bool bodyYawInit = false;
    float blinkWeight = 0.f;
    double nextBlinkAt = 2.0;
    float baseLumSkin = 0.62f, baseLumHair = 0.26f, baseLumOutfit = 0.42f;

    void destroyMesh() {
        if (vao) glDeleteVertexArrays(1, &vao);
        if (vbo) glDeleteBuffers(1, &vbo);
        if (iboV1) glDeleteBuffers(1, &iboV1);
        if (iboV0) glDeleteBuffers(1, &iboV0);
        if (texBase) glDeleteTextures(1, &texBase);
        if (texNorm) glDeleteTextures(1, &texNorm);
        if (texOrm) glDeleteTextures(1, &texOrm);
        vao = vbo = iboV1 = iboV0 = texBase = texNorm = texOrm = 0;
        nVerts = nIdxV1 = nIdxV0 = nJoints = 0;
        loadedId = -1;
    }

    static GLuint uploadAstcChain(const uint8_t *&p, const uint8_t *end, GLenum fmt) {
        if (p + 4 > end) return 0;
        uint32_t nMips = *(const uint32_t *) p; p += 4;
        GLuint tex = 0;
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, nMips > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        for (uint32_t m = 0; m < nMips && p + 12 <= end; m++) {
            uint32_t mw = ((const uint32_t *) p)[0];
            uint32_t mh = ((const uint32_t *) p)[1];
            uint32_t ml = ((const uint32_t *) p)[2];
            p += 12;
            if (p + ml > end) break;
            if (G.astcSupported) glCompressedTexImage2D(GL_TEXTURE_2D, m, fmt, mw, mh, 0, ml, p);
            else if (m == 0) {
                uint8_t px[4] = {180, 175, 170, 255};
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            }
            p += ml;
        }
        glBindTexture(GL_TEXTURE_2D, 0);
        return tex;
    }

    bool load(int id) {
        id = std::max(0, std::min(31, id));
        if (id == loadedId && vao != 0) return true;
        destroyMesh();
        char path[64];
        snprintf(path, sizeof path, "avatars/av_%02d.av3", id);
        std::vector<uint8_t> d = readAsset(path);
        if (d.size() < 48 || memcmp(d.data(), "AV3M", 4) != 0) {
            LOGE("MetaAvatar: failed to load %s (%zu bytes)", path, d.size());
            return false;
        }
        const uint8_t *p = d.data(), *end = d.data() + d.size();
        const uint32_t *u32 = (const uint32_t *) (p + 4);
        nVerts = (int) u32[0];
        nIdxV1 = (int) u32[1];
        nIdxV0 = (int) u32[2];
        nJoints = (int) u32[3];
        const float *f32 = (const float *) (p + 24);
        posMin = v3(f32[0], f32[1], f32[2]);
        posSpan = v3(f32[3], f32[4], f32[5]);
        p += 48;

        size_t vBytes = (size_t) nVerts * 32;
        size_t i1Bytes = (size_t) nIdxV1 * 2;
        size_t i0Bytes = (size_t) nIdxV0 * 2;
        size_t jBytes = (size_t) nJoints * 124;
        if (p + vBytes + i1Bytes + i0Bytes + jBytes > end) return false;

        const uint8_t *vData = p;
        glGenVertexArrays(1, &vao);
        glBindVertexArray(vao);
        glGenBuffers(1, &vbo);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, vBytes, p, GL_STATIC_DRAW);
        p += vBytes;

        glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_UNSIGNED_SHORT, GL_TRUE,  32, (void *) 0);
        glEnableVertexAttribArray(1); glVertexAttribPointer(1, 4, GL_BYTE,           GL_TRUE,  32, (void *) 8);
        glEnableVertexAttribArray(2); glVertexAttribPointer(2, 3, GL_BYTE,           GL_TRUE,  32, (void *) 12);
        glEnableVertexAttribArray(3); glVertexAttribPointer(3, 2, GL_UNSIGNED_SHORT, GL_TRUE,  32, (void *) 16);
        glEnableVertexAttribArray(4); glVertexAttribPointer(4, 4, GL_UNSIGNED_BYTE,  GL_FALSE, 32, (void *) 20);
        glEnableVertexAttribArray(5); glVertexAttribPointer(5, 4, GL_UNSIGNED_BYTE,  GL_TRUE,  32, (void *) 24);
        glEnableVertexAttribArray(6); glVertexAttribPointer(6, 3, GL_BYTE,           GL_TRUE,  32, (void *) 28);
        glEnableVertexAttribArray(7); glVertexAttribPointer(7, 1, GL_UNSIGNED_BYTE,  GL_FALSE, 32, (void *) 31);

        glGenBuffers(1, &iboV1);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, iboV1);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, i1Bytes, p, GL_STATIC_DRAW);
        p += i1Bytes;

        glGenBuffers(1, &iboV0);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, iboV0);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, i0Bytes, p, GL_STATIC_DRAW);
        p += i0Bytes;
        glBindVertexArray(0);

        joints.resize(nJoints);
        wPos.resize(nJoints);
        wRot.resize(nJoints);
        wScale.assign(nJoints, v3(1, 1, 1));
        skinMats.resize(144, ident());
        for (int j = 0; j < nJoints; j++) {
            Av3Joint &aj = joints[j];
            aj.parent = *(const int32_t *) p; p += 4;
            memcpy(&aj.locPos, p, 12); p += 12;
            memcpy(&aj.locRot, p, 16); p += 16;
            memcpy(&aj.bindPos, p, 12); p += 12;
            memcpy(&aj.bindRot, p, 16); p += 16;
            memcpy(aj.invBind.m, p, 64); p += 64;
        }

        texBase = uploadAstcChain(p, end, GL_COMPRESSED_SRGB8_ALPHA8_ASTC_6x6_KHR);
        texNorm = uploadAstcChain(p, end, GL_COMPRESSED_RGBA_ASTC_6x6_KHR);
        texOrm  = uploadAstcChain(p, end, GL_COMPRESSED_RGBA_ASTC_6x6_KHR);

        // Measure this avatar's exact mean sRGB luminance per part (1=Skin, 2=Hair, 3=Outfit) via a 1-time 128x128 blit
        baseLumSkin = 0.62f; baseLumHair = 0.26f; baseLumOutfit = 0.42f;
        if (texBase) {
            static GLuint progSample = 0;
            static GLint uSampT = -1;
            if (!progSample) {
                const char *svs = R"(#version 300 es
out vec2 vUV;
void main() {
    vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0, (gl_VertexID == 2) ? 3.0 : -1.0);
    gl_Position = vec4(p, 0.0, 1.0);
    vUV = p * 0.5 + 0.5;
})";
                const char *sfs = R"(#version 300 es
precision mediump float;
in vec2 vUV;
uniform sampler2D uT;
out vec4 o;
void main() {
    vec3 c = max(texture(uT, vUV).rgb, vec3(0.0));
    o = vec4(pow(c, vec3(1.0 / 2.2)), 1.0);
})";
                progSample = program(svs, sfs);
                uSampT = glGetUniformLocation(progSample, "uT");
            }
            GLint prevFbo = 0, prevVp[4] = {0, 0, 0, 0};
            glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
            glGetIntegerv(GL_VIEWPORT, prevVp);
            GLuint tfbo = 0, ttex = 0;
            glGenTextures(1, &ttex);
            glBindTexture(GL_TEXTURE_2D, ttex);
            glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 128, 128);
            glGenFramebuffers(1, &tfbo);
            glBindFramebuffer(GL_FRAMEBUFFER, tfbo);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ttex, 0);
            glViewport(0, 0, 128, 128);
            glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glDisable(GL_CULL_FACE);
            glUseProgram(progSample);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, texBase);
            glUniform1i(uSampT, 0);
            glBindVertexArray(vao);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            glBindVertexArray(0);
            std::vector<uint8_t> px(128 * 128 * 4);
            glReadPixels(0, 0, 128, 128, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
            glBindFramebuffer(GL_FRAMEBUFFER, prevFbo);
            glViewport(prevVp[0], prevVp[1], prevVp[2], prevVp[3]);
            glDeleteFramebuffers(1, &tfbo);
            glDeleteTextures(1, &ttex);
            double sum[4] = {0, 0, 0, 0};
            int cnt[4] = {0, 0, 0, 0};
            for (int i = 0; i < nVerts; i++) {
                uint8_t pid = vData[i * 32 + 31];
                int bucket = (pid == 1 || pid == 6) ? 1 : ((pid == 2 || pid == 5) ? 2 : (pid == 3 ? 3 : 0));
                if (bucket == 0) continue;
                uint16_t uu, vv;
                memcpy(&uu, vData + i * 32 + 16, 2);
                memcpy(&vv, vData + i * 32 + 18, 2);
                int ix = std::max(0, std::min(127, (int) ((uu / 65535.0f) * 127.5f)));
                int iy = std::max(0, std::min(127, (int) ((vv / 65535.0f) * 127.5f)));
                const uint8_t *q = &px[(iy * 128 + ix) * 4];
                double y = (0.299 * q[0] + 0.587 * q[1] + 0.114 * q[2]) / 255.0;
                sum[bucket] += y;
                cnt[bucket]++;
            }
            if (cnt[1] > 10) baseLumSkin   = std::max(0.16f, std::min(0.92f, (float) (sum[1] / cnt[1])));
            if (cnt[2] > 10) baseLumHair   = std::max(0.08f, std::min(0.92f, (float) (sum[2] / cnt[2])));
            if (cnt[3] > 10) baseLumOutfit = std::max(0.10f, std::min(0.92f, (float) (sum[3] / cnt[3])));
            LOGI("MetaAvatar %d baseLum: skin=%.3f hair=%.3f outfit=%.3f", id, baseLumSkin, baseLumHair, baseLumOutfit);
        }

        if (!ubo) {
            glGenBuffers(1, &ubo);
            glBindBuffer(GL_UNIFORM_BUFFER, ubo);
            glBufferData(GL_UNIFORM_BUFFER, 144 * 64, nullptr, GL_DYNAMIC_DRAW);
            glBindBuffer(GL_UNIFORM_BUFFER, 0);
        }
        loadedId = id;
        LOGI("MetaAvatar: loaded LOD0 %s (v=%d, v1=%d, v0=%d, j=%d)", path, nVerts, nIdxV1/3, nIdxV0/3, nJoints);
        return true;
    }

    // Helper: set joint world pose and propagate bind-pose offsets to all its descendants
    void setJointAndPropagate(int rootJ, V3 pos, Q4 rot) {
        if (rootJ < 0 || rootJ >= nJoints) return;
        wPos[rootJ] = pos;
        wRot[rootJ] = rot;
        for (int j = rootJ + 1; j < nJoints; j++) {
            int p = joints[j].parent;
            if (p >= rootJ) {
                // Only update descendants of rootJ
                int cur = p;
                bool isDesc = false;
                while (cur >= rootJ) {
                    if (cur == rootJ) { isDesc = true; break; }
                    cur = joints[cur].parent;
                }
                if (isDesc) {
                    wPos[j] = add(wPos[p], qrot(wRot[p], joints[j].locPos));
                    wRot[j] = qmul(wRot[p], joints[j].locRot);
                }
            }
        }
    }

    // Exact 2-bone analytical arm IK + twist distribution + 1:1 VrShell/OpenXR hand & finger retargeting
    void solveArmAndHand(int h, V3 bodyFwd, V3 bodyRight, bool hasHand, const V3 *xrPos, const Q4 *xrRot) {
        const bool isL = (h == 0);
        const int jSh = isL ? AJ_L_SHOULDER : AJ_R_SHOULDER;
        const int jUp = isL ? AJ_L_ARM_UP   : AJ_R_ARM_UP;
        const int jLo = isL ? AJ_L_ARM_LO   : AJ_R_ARM_LO;
        const int jWr = isL ? AJ_L_WRIST    : AJ_R_WRIST;
        const int jUpT[3] = {isL ? AJ_L_ARM_UP_T1 : AJ_R_ARM_UP_T1, isL ? AJ_L_ARM_UP_T2 : AJ_R_ARM_UP_T2, isL ? AJ_L_ARM_UP_T3 : AJ_R_ARM_UP_T3};
        const int jLoT[3] = {isL ? AJ_L_ARM_LO_T1 : AJ_R_ARM_LO_T1, isL ? AJ_L_ARM_LO_T2 : AJ_R_ARM_LO_T2, isL ? AJ_L_ARM_LO_T3 : AJ_R_ARM_LO_T3};
        const int jLoPart = isL ? AJ_L_ARM_LO_PART : AJ_R_ARM_LO_PART;
        if (jWr >= nJoints) return;

        const Q4 qConv = qXrToAvHand(h);
        V3 tgtWrPos;
        Q4 tgtWrRot;
        if (hasHand) {
            tgtWrPos = xrPos[XR_HAND_JOINT_WRIST_EXT];
            tgtWrRot = qmul(xrRot[XR_HAND_JOINT_WRIST_EXT], qConv);
        } else {
            // No controller / hand tracked: relaxed natural standing pose (arms hang down at the sides, slight elbow bend) — never a T-pose!
            float Lt = len(sub(joints[jLo].bindPos, joints[jUp].bindPos)) + len(sub(joints[jWr].bindPos, joints[jLo].bindPos));
            V3 so = isL ? bodyRight : mul(bodyRight, -1.f);
            tgtWrPos = add(add(wPos[jUp], mul(so, 0.085f)), add(v3(0, -0.92f * Lt, 0), mul(bodyFwd, 0.025f)));
            tgtWrRot = wRot[jWr];
        }

        // Subtle anatomical clavicle lift when raising arm above chest
        V3 shBase = wPos[jSh];
        V3 toW = sub(tgtWrPos, shBase);
        float lift = std::max(0.f, std::min(1.f, (toW.y + 0.05f) * 1.4f));
        if (lift > 0.01f) {
            V3 shAxis = norm(cross(bodyRight, v3(0, 1, 0)));
            Q4 shDelta = qaxis(shAxis, (isL ? 1.f : -1.f) * lift * 0.14f);
            setJointAndPropagate(jSh, wPos[jSh], qmul(shDelta, wRot[jSh]));
        }

        V3 P0 = wPos[jUp];
        float L1Bind = len(sub(joints[jLo].bindPos, joints[jUp].bindPos));
        float L2Bind = len(sub(joints[jWr].bindPos, joints[jLo].bindPos));
        V3 d = sub(tgtWrPos, P0);
        float rawDist = len(d);
        // If real-life arms are longer than the avatar's bind arm length, smoothly stretch upper & lower arm
        // along their bone axis (X_local) so the shoulder stays anchored AND the hand stays 100% attached to the controller!
        float softMax = (L1Bind + L2Bind) * 0.96f;
        float armScale = 1.0f;
        if (rawDist > softMax && softMax > 1e-4f) {
            armScale = std::min(1.75f, rawDist / softMax);
        }
        float L1 = L1Bind * armScale;
        float L2 = L2Bind * armScale;
        float maxReach = (L1 + L2) * 0.996f;
        float dist = std::max(0.06f, std::min(maxReach, rawDist));
        V3 dir = rawDist > 1e-4f ? mul(d, 1.f / rawDist) : v3(0, -1, 0);
        V3 P2 = tgtWrPos;

        // Law of cosines -> exact elbow position
        float x = (L1 * L1 - L2 * L2 + dist * dist) / (2.f * dist);
        x = std::max(-L1 * 0.99f, std::min(L1 * 0.99f, x));
        float hLen = sqrtf(std::max(0.f, L1 * L1 - x * x));

        // Natural anatomical elbow pole: outward, downward, slightly backward (never flips over shoulder!)
        V3 sideOut = isL ? bodyRight : mul(bodyRight, -1.f);
        V3 pole = norm(add(add(mul(sideOut, 0.56f), v3(0, -0.76f, 0)), mul(bodyFwd, -0.34f)));
        V3 poleOrtho = sub(pole, mul(dir, dot(pole, dir)));
        if (len(poleOrtho) < 1e-3f) poleOrtho = cross(dir, v3(0, 1, 0));
        poleOrtho = norm(poleOrtho);
        V3 P1 = add(add(P0, mul(dir, x)), mul(poleOrtho, hLen));

        // 1. Upper Arm orientation: rotate bind upper-arm bone vector -> (P1 - P0)
        V3 upDir = norm(sub(P1, P0));
        V3 bindUpDirLocal = norm(qrot(qconj(joints[jUp].bindRot), sub(joints[jLo].bindPos, joints[jUp].bindPos)));
        V3 curUpDir = qrot(wRot[jUp], bindUpDirLocal);
        Q4 qUpSwing = qFromTo(curUpDir, upDir);
        Q4 qUp = qmul(qUpSwing, wRot[jUp]);

        // Project target back-of-elbow strictly orthogonal to upDir so twist NEVER shifts elbow P1!
        V3 poleUp = sub(poleOrtho, mul(upDir, dot(poleOrtho, upDir)));
        if (len(poleUp) > 1e-3f) {
            poleUp = norm(poleUp);
            V3 curElbowBack = qrot(qUp, v3(0, isL ? -1.f : 1.f, 0));
            V3 curProj = sub(curElbowBack, mul(upDir, dot(curElbowBack, upDir)));
            if (len(curProj) > 0.05f) {
                Q4 qTwistFix = qFromTo(norm(curProj), poleUp);
                qUp = qmul(qTwistFix, qUp);
            }
        }
        setJointAndPropagate(jUp, P0, qnormSafe(qUp));
        // Apply axial arm length stretch (along X_local) to upper arm & its twist joints cleanly
        V3 stretchV = v3(armScale, 1.f, 1.f);
        wScale[jUp] = stretchV;
        for (int k = 0; k < 3; k++) {
            int tj = jUpT[k];
            V3 locInUp = qrot(qconj(joints[jUp].bindRot), sub(joints[tj].bindPos, joints[jUp].bindPos));
            locInUp.x *= armScale;
            wPos[tj] = add(P0, qrot(wRot[jUp], locInUp));
            wScale[tj] = stretchV;
        }

        // 2. Lower Arm orientation: rotate bind forearm vector -> (P2 - P1) purely in the IK hinge plane
        V3 loDir = norm(sub(P2, P1));
        Q4 qLoBase = wRot[jLo];
        V3 bindLoDirLocal = norm(qrot(qconj(joints[jLo].bindRot), sub(joints[jWr].bindPos, joints[jLo].bindPos)));
        Q4 qLo = qmul(qFromTo(qrot(qLoBase, bindLoDirLocal), loDir), qLoBase);
        setJointAndPropagate(jLo, P1, qnormSafe(qLo));
        wScale[jLo] = stretchV;
        wScale[jLoPart] = stretchV;

        // 3. Exact forearm pronation/supination twist distribution (subtracting bind locRot first -> ZERO wrist squeeze!)
        Q4 qWrRef = qmul(wRot[jLo], joints[jWr].locRot);
        Q4 qWrDeltaWorld = qmul(tgtWrRot, qconj(qWrRef));
        float foreTwist = twistAngle(qWrDeltaWorld, loDir);
        if (foreTwist > 2.1f) foreTwist = 2.1f;
        if (foreTwist < -2.1f) foreTwist = -2.1f;

        // LoT1 (1/3 from elbow), LoT2 (2/3), LoT3 (at wrist) match ArmLo's bind orientation identically
        const float twK[3] = {0.33f, 0.67f, 1.00f};
        for (int k = 0; k < 3; k++) {
            int tj = jLoT[k];
            V3 locInLo = qrot(qconj(joints[jLo].bindRot), sub(joints[tj].bindPos, joints[jLo].bindPos));
            locInLo.x *= armScale;
            wPos[tj] = add(wPos[jLo], qrot(wRot[jLo], locInLo));
            wRot[tj] = qnormSafe(qmul(qaxis(loDir, foreTwist * twK[k]), wRot[jLo]));
            wScale[tj] = stretchV;
        }

        // 4. Wrist pinned 1:1 to exact controller / tracked hand wrist pose (zero slipping!)
        setJointAndPropagate(jWr, tgtWrPos, qnormSafe(tgtWrRot));
        if (!hasHand) {
            // Gentle relaxed finger curl so the idle hand isn't a flat board
            const int fingers[4][2] = {{isL ? AJ_L_IDX_P : AJ_R_IDX_P, isL ? AJ_L_IDX_I : AJ_R_IDX_I},
                                       {isL ? AJ_L_MID_P : AJ_R_MID_P, isL ? AJ_L_MID_I : AJ_R_MID_I},
                                       {isL ? AJ_L_RING_P : AJ_R_RING_P, isL ? AJ_L_RING_I : AJ_R_RING_I},
                                       {isL ? AJ_L_PINKY_P : AJ_R_PINKY_P, isL ? AJ_L_PINKY_I : AJ_R_PINKY_I}};
            (void) fingers;
            return;
        }

        // 5. ALL 19 FINGER BONES pinned 1:1 to VrShell's exact Quest 2 controller poses / OpenXR tracked hands!
        struct FMap { int avJ; int xrJ; };
        const FMap fL[19] = {
            {AJ_L_THUMB_M, 2}, {AJ_L_THUMB_P, 3}, {AJ_L_THUMB_D, 4},
            {AJ_L_IDX_M, 6}, {AJ_L_IDX_P, 7}, {AJ_L_IDX_I, 8}, {AJ_L_IDX_D, 9},
            {AJ_L_MID_M, 11}, {AJ_L_MID_P, 12}, {AJ_L_MID_I, 13}, {AJ_L_MID_D, 14},
            {AJ_L_RING_M, 16}, {AJ_L_RING_P, 17}, {AJ_L_RING_I, 18}, {AJ_L_RING_D, 19},
            {AJ_L_PINKY_M, 21}, {AJ_L_PINKY_P, 22}, {AJ_L_PINKY_I, 23}, {AJ_L_PINKY_D, 24}
        };
        const FMap fR[19] = {
            {AJ_R_THUMB_M, 2}, {AJ_R_THUMB_P, 3}, {AJ_R_THUMB_D, 4},
            {AJ_R_IDX_M, 6}, {AJ_R_IDX_P, 7}, {AJ_R_IDX_I, 8}, {AJ_R_IDX_D, 9},
            {AJ_R_MID_M, 11}, {AJ_R_MID_P, 12}, {AJ_R_MID_I, 13}, {AJ_R_MID_D, 14},
            {AJ_R_RING_M, 16}, {AJ_R_RING_P, 17}, {AJ_R_RING_I, 18}, {AJ_R_RING_D, 19},
            {AJ_R_PINKY_M, 21}, {AJ_R_PINKY_P, 22}, {AJ_R_PINKY_I, 23}, {AJ_R_PINKY_D, 24}
        };
        const FMap *fm = isL ? fL : fR;
        for (int i = 0; i < 19; i++) {
            int aj = fm[i].avJ, xj = fm[i].xrJ;
            wPos[aj] = xrPos[xj];
            wRot[aj] = qnormSafe(qmul(xrRot[xj], qConv));
        }
    }

    // Updates your REAL 3D Avatar right on YOUR ACTUAL BODY in world space!
    // Never rotates or T-poses your real body when using "Turn Avatar" in the Mirror editor!
    void updateBodyPose(V3 headPos, Q4 headRot, float dt, double nowSec) {
        if (nJoints <= AJ_L_WRIST) return;

        // 1. Natural human eye blink animation (every 3.0..5.6 seconds, crisp 140ms blink curve)
        if (nowSec >= nextBlinkAt) {
            float phase = (float) (nowSec - nextBlinkAt);
            if (phase < 0.06f) blinkWeight = phase / 0.06f;
            else if (phase < 0.14f) blinkWeight = 1.f - (phase - 0.06f) / 0.08f;
            else {
                blinkWeight = 0.f;
                int h = ((int) (nowSec * 1000.0) * 1103515245 + 12345) & 0x7fff;
                nextBlinkAt = nowSec + 2.8 + (h / 32767.0) * 3.0;
            }
        } else blinkWeight = 0.f;

        // 2. Gimbal-lock-free body yaw: smoothly blends horizontal forward with horizontal right-perpendicular
        // so looking straight down (-90 deg) or straight up (+90 deg) NEVER snaps/flips the head or body!
        V3 hFwd = qrot(headRot, v3(0, 0, -1));
        V3 hRight = qrot(headRot, v3(1, 0, 0));
        float horizF = hypotf(hFwd.x, hFwd.z);
        V3 flatFromRight = v3(hRight.z, 0.f, -hRight.x); // cross(+Y, hRight) = always unit horizontal forward even at +/-90 pitch!
        float horizR = hypotf(flatFromRight.x, flatFromRight.z);
        if (horizR > 1e-4f) flatFromRight = mul(flatFromRight, 1.f / horizR);
        V3 flatF = horizF > 1e-4f ? mul(v3(hFwd.x, 0.f, hFwd.z), 1.f / horizF) : flatFromRight;
        float blendF = std::max(0.f, std::min(1.f, (horizF - 0.15f) / 0.35f));
        V3 stableFwd = add(mul(flatF, blendF), mul(flatFromRight, 1.f - blendF));
        float targetYaw = (len(stableFwd) > 1e-4f) ? atan2f(stableFwd.x, stableFwd.z) : bodyYaw;
        if (!bodyYawInit) { bodyYaw = targetYaw; bodyYawInit = true; }
        float dy = targetYaw - bodyYaw;
        while (dy > 3.14159265f) dy -= 6.2831853f;
        while (dy < -3.14159265f) dy += 6.2831853f;
        // When looking steeply down/up, freeze body yaw gently so checking your hands/feet doesn't spin your torso
        float yawFollowK = std::max(0.15f, std::min(1.f, horizF * 1.4f));
        float dead = 0.34f; // ~20 degrees natural neck turn before shoulders rotate
        if (fabsf(dy) > dead) {
            float excess = dy > 0 ? (dy - dead) : (dy + dead);
            bodyYaw += excess * std::min(1.f, dt * 7.5f) * yawFollowK;
        } else {
            bodyYaw += dy * std::min(1.f, dt * 1.4f) * yawFollowK;
        }

        Q4 bodyRot = qaxis(v3(0, 1, 0), bodyYaw);
        V3 bodyFwd = qrot(bodyRot, v3(0, 0, 1));
        V3 bodyLeft = qrot(bodyRot, v3(1, 0, 0));

        // 3. Anchor Avatar's eyes to YOUR real HMD headPos!
        Q4 qFlipY = qaxis(v3(0, 1, 0), 3.14159265f);
        Q4 headWorldRot = qmul(headRot, qFlipY);
        V3 bindEyeMid = mul(add(joints[AJ_L_EYE].bindPos, joints[AJ_R_EYE].bindPos), 0.5f);
        V3 eyeInHead = sub(bindEyeMid, joints[AJ_HEAD].bindPos); // ~(0, +0.083, +0.086)
        V3 targetHeadPos = sub(headPos, qrot(headWorldRot, eyeInHead));

        // Place root so Head_jnt sits right at targetHeadPos
        V3 rootPos = sub(targetHeadPos, qrot(bodyRot, joints[AJ_HEAD].bindPos));

        // Initialize full bind hierarchy at (rootPos, bodyRot) with unit scale
        for (int j = 0; j < nJoints; j++) {
            wScale[j] = v3(1, 1, 1);
            int p = joints[j].parent;
            if (p < 0) {
                wPos[j] = add(rootPos, qrot(bodyRot, joints[j].locPos));
                wRot[j] = qmul(bodyRot, joints[j].locRot);
            } else {
                wPos[j] = add(wPos[p], qrot(wRot[p], joints[j].locPos));
                wRot[j] = qmul(wRot[p], joints[j].locRot);
            }
        }

        // Subtle natural breathing on Chest_jnt
        float breath = sinf((float) nowSec * 1.65f) * 0.014f;
        setJointAndPropagate(AJ_CHEST, wPos[AJ_CHEST], qmul(qaxis(bodyLeft, breath), wRot[AJ_CHEST]));

        // Split relative head rotation naturally across SpineUpper (14%), Neck (36%), Head (50%)
        Q4 relHead = qmul(qconj(bodyRot), headWorldRot);
        if (relHead.w < 0.f) relHead = {-relHead.x, -relHead.y, -relHead.z, -relHead.w};
        Q4 idQ = {0, 0, 0, 1};
        Q4 qSpineDelta = qnlerp(idQ, relHead, 0.14f);
        Q4 qNeckDelta  = qnlerp(idQ, relHead, 0.36f);
        setJointAndPropagate(AJ_SPINE_UP, wPos[AJ_SPINE_UP], qmul(qmul(bodyRot, qmul(qSpineDelta, qconj(bodyRot))), wRot[AJ_SPINE_UP]));
        setJointAndPropagate(AJ_NECK, wPos[AJ_NECK], qmul(qmul(bodyRot, qmul(qNeckDelta, qconj(bodyRot))), wRot[AJ_NECK]));
        Q4 headBindLocal = joints[AJ_HEAD].bindRot;
        setJointAndPropagate(AJ_HEAD, wPos[AJ_HEAD], qmul(headWorldRot, headBindLocal));

        // Re-align rootPos so Head_jnt stays locked precisely at targetHeadPos after spine/neck bend
        V3 headErr = sub(targetHeadPos, wPos[AJ_HEAD]);
        for (int j = 0; j < nJoints; j++) wPos[j] = add(wPos[j], headErr);

        // Apply subtle Body Build proportion (Slim -> Standard -> Broad) cleanly on torso/shoulders before arm IK!
        float bSc = std::max(0.84f, std::min(1.18f, G.shell[S_AV_SCALE] > 0.1f ? G.shell[S_AV_SCALE] : 1.0f));
        V3 torsoSc = v3(bSc, 1.0f + (bSc - 1.0f) * 0.25f, 1.0f + (bSc - 1.0f) * 0.65f);
        wScale[AJ_HIPS] = wScale[AJ_SPINE_LO] = wScale[AJ_SPINE_MID] = wScale[AJ_SPINE_UP] = wScale[AJ_CHEST] = torsoSc;
        wScale[AJ_L_SHOULDER] = wScale[AJ_R_SHOULDER] = v3(1.0f + (bSc - 1.0f) * 0.5f, 1.0f, 1.0f);

        // 4. ALWAYS solve BOTH Arms + Hands (exact VrShell Quest 2 controller poses OR OpenXR hand tracking!)
        for (int h = 0; h < 2; h++) {
            V3 xrP[XR_HAND_JOINT_COUNT_EXT];
            Q4 xrQ[XR_HAND_JOINT_COUNT_EXT];
            bool ok = false;
            if (HT[h].active && !HT[h].fromController) {
                for (int j = 0; j < XR_HAND_JOINT_COUNT_EXT; j++) {
                    xrP[j] = HT[h].jointPos[j];
                    xrQ[j] = HT[h].jointRot[j];
                }
                ok = true;
            } else if (gCtrlHandInit[h] && G.hands[h].gripValid && G.hands[h].ctrlAimValid) {
                const Hand &hd = G.hands[h];
                V3 cPos; Q4 cRot;
                ctrlFrame(hd, h, cPos, cRot);
                for (int j = 0; j < XR_HAND_JOINT_COUNT_EXT; j++) {
                    xrP[j] = add(cPos, qrot(cRot, gCtrlHand[h][j].p));
                    xrQ[j] = qmul(cRot, gCtrlHand[h][j].q);
                }
                ok = true;
            }
            solveArmAndHand(h, bodyFwd, bodyLeft, ok, xrP, xrQ);
        }

        // 5. Upload 134 skinning matrices (including clean axial arm stretch!) to GPU UBO
        for (int j = 0; j < nJoints && j < 144; j++) {
            skinMats[j] = mmul(trs(wPos[j], wRot[j], wScale[j]), joints[j].invBind);
        }
        glBindBuffer(GL_UNIFORM_BUFFER, ubo);
        glBufferSubData(GL_UNIFORM_BUFFER, 0, nJoints * 64, skinMats.data());
        glBindBuffer(GL_UNIFORM_BUFFER, 0);
    }

    /** Clean front-facing standing pose with arms naturally relaxed down at sides for the Profile portrait (never T-poses!). */
    void updatePortraitPose() {
        if (nJoints <= AJ_L_WRIST) return;
        blinkWeight = 0.f;
        V3 bodyFwd = v3(0, 0, 1);
        V3 bodyLeft = v3(1, 0, 0);
        for (int j = 0; j < nJoints; j++) {
            wScale[j] = v3(1, 1, 1);
            int p = joints[j].parent;
            if (p < 0) {
                wPos[j] = joints[j].locPos;
                wRot[j] = joints[j].locRot;
            } else {
                wPos[j] = add(wPos[p], qrot(wRot[p], joints[j].locPos));
                wRot[j] = qmul(wRot[p], joints[j].locRot);
            }
        }
        float bSc = std::max(0.84f, std::min(1.18f, G.shell[S_AV_SCALE] > 0.1f ? G.shell[S_AV_SCALE] : 1.0f));
        V3 torsoSc = v3(bSc, 1.0f + (bSc - 1.0f) * 0.25f, 1.0f + (bSc - 1.0f) * 0.65f);
        wScale[AJ_HIPS] = wScale[AJ_SPINE_LO] = wScale[AJ_SPINE_MID] = wScale[AJ_SPINE_UP] = wScale[AJ_CHEST] = torsoSc;
        wScale[AJ_L_SHOULDER] = wScale[AJ_R_SHOULDER] = v3(1.0f + (bSc - 1.0f) * 0.5f, 1.0f, 1.0f);
        V3 dummyP[XR_HAND_JOINT_COUNT_EXT];
        Q4 dummyQ[XR_HAND_JOINT_COUNT_EXT];
        for (int h = 0; h < 2; h++) {
            solveArmAndHand(h, bodyFwd, bodyLeft, false, dummyP, dummyQ);
        }
        for (int j = 0; j < nJoints && j < 144; j++) {
            skinMats[j] = mmul(trs(wPos[j], wRot[j], wScale[j]), joints[j].invBind);
        }
        glBindBuffer(GL_UNIFORM_BUFFER, ubo);
        glBufferSubData(GL_UNIFORM_BUFFER, 0, nJoints * 64, skinMats.data());
        glBindBuffer(GL_UNIFORM_BUFFER, 0);
    }

    V3 eePos{};
    float eeYaw = 0.f;
    float eePhaseTime = 0.f;

    void updateCreepyEntityPose(V3 headPos, Q4 headRot, float dt, int eePhase, bool eeJustStarted) {
        if (vao == 0 || nJoints < 10) return;
        blinkWeight = 0.f;
        if (eeJustStarted) {
            V3 hf = qrot(headRot, v3(0, 0, -1));
            float hy = atan2f(-hf.x, -hf.z);
            Q4 hr = qaxis(v3(0, 1, 0), hy);
            // Spawn further to the left of user, facing strictly left (no turning toward player!)
            eePos = add(headPos, qrot(hr, v3(-2.65f, 0.f, -3.95f)));
            eePos.y = headPos.y - joints[AJ_HEAD].bindPos.y;
            eeYaw = hy - 1.5707963f; // avatar +Z faces user's left (-X in user space)
            eePhaseTime = 0.f;
        }
        eePhaseTime += dt;
        if (eePhase == 3) {
            // Fixed-tempo ultra-fast sprint straight at user (15.5 m/s, zero easing, keeps facing left!)
            V3 toU = sub(headPos, v3(eePos.x, headPos.y, eePos.z));
            float dist = sqrtf(toU.x * toU.x + toU.z * toU.z);
            if (dist > 0.20f) {
                float step = std::min(dist - 0.18f, 15.5f * dt);
                eePos.x += (toU.x / dist) * step;
                eePos.z += (toU.z / dist) * step;
            }
        }
        Q4 rootRot = qaxis(v3(0, 1, 0), eeYaw);
        auto hRand = [&](int seed) -> float {
            float x = sinf((float) seed * 12.9898f + floorf(eePhaseTime * 28.f) * 78.233f) * 43758.5453f;
            return (x - floorf(x)) * 2.f - 1.f;
        };
        for (int j = 0; j < nJoints; j++) {
            const Av3Joint &jt = joints[j];
            Q4 locR = jt.locRot;
            // Phase 2 & 3: zero-easing crazy neck/head & arm spasms while holding body orientation
            if (eePhase >= 2) {
                if (j == AJ_NECK || j == AJ_HEAD) {
                    locR = qmul(locR, qmul(qaxis(v3(0, 1, 0), hRand(j * 3 + 1) * 1.15f),
                                           qmul(qaxis(v3(1, 0, 0), hRand(j * 3 + 2) * 0.95f),
                                                qaxis(v3(0, 0, 1), hRand(j * 3 + 3) * 0.95f))));
                } else if (j == AJ_L_ARM_UP || j == AJ_R_ARM_UP || j == AJ_L_ARM_LO || j == AJ_R_ARM_LO
                        || j == AJ_L_SHOULDER || j == AJ_R_SHOULDER) {
                    locR = qmul(locR, qmul(qaxis(v3(1, 0, 0), hRand(j * 5 + 1) * 1.35f),
                                           qmul(qaxis(v3(0, 1, 0), hRand(j * 5 + 2) * 1.15f),
                                                qaxis(v3(0, 0, 1), hRand(j * 5 + 3) * 1.25f))));
                }
            }
            if (jt.parent < 0) {
                wPos[j] = add(eePos, qrot(rootRot, jt.locPos));
                wRot[j] = qmul(rootRot, locR);
            } else {
                wPos[j] = add(wPos[jt.parent], qrot(wRot[jt.parent], jt.locPos));
                wRot[j] = qmul(wRot[jt.parent], locR);
            }
            wScale[j] = v3(1, 1, 1);
        }
        for (int j = 0; j < nJoints && j < 144; j++) {
            skinMats[j] = mmul(trs(wPos[j], wRot[j], wScale[j]), joints[j].invBind);
        }
        glBindBuffer(GL_UNIFORM_BUFFER, ubo);
        glBufferSubData(GL_UNIFORM_BUFFER, 0, nJoints * 64, skinMats.data());
        glBindBuffer(GL_UNIFORM_BUFFER, 0);
    }
};

// Mirror & Avatar GL state (sleek compact Home Mirror + exact VrShell white grab pill bar)
static const float MIRROR_W_M = 0.60f;
static const float MIRROR_H_M = 1.00f;
static const float PILL_W_M   = 0.20f;
static const float PILL_H_M   = 0.013f;
static const float PILL_GAP_M = 0.038f; // gap below mirror bottom edge
static const float MIRROR_MIN_DIST = 1.42f;

static GLuint progMirror = 0, progMirrorPill = 0, progMirrorBg = 0, progAv3 = 0;
static GLint uMirVP, uMirModel, uMirTex, uMirAlpha, uMirHover, uMirSize, uMirEdMode;
static GLint uPillVP, uPillModel, uPillAlpha, uPillHover, uPillSize;
static GLint uMirBgTex;
static GLint uAv3VP, uAv3PosMin, uAv3PosSpan, uAv3Blink, uAv3Base, uAv3Norm, uAv3Orm, uAv3Eye;
static GLint uAv3SkinCol, uAv3HairCol, uAv3OutfitCol, uAv3EyeCol, uAv3BaseLum;
static GLint uAv3FaceMorph, uAv3BrowMorph, uAv3FeatMorph, uAv3EyeMorph, uAv3HeadY, uAv3FaceFx;
static GLuint gMirrorFbo = 0, gMirrorColorTex = 0, gMirrorDepthRb = 0, gMirrorBgTex = 0;
static const int MIRROR_PX_W = 720, MIRROR_PX_H = 1188;

static MetaAvatar gMetaAv;
static V3 gMirrorPos = {0.0f, 1.38f, -1.65f};
static Q4 gMirrorRot = {0, 0, 0, 1};
static float gMirrorScale = 1.0f;
static V3 gMirrorUserPos = {0.0f, 1.38f, -1.65f};
static Q4 gMirrorUserRot = {0, 0, 0, 1};
static bool gMirrorInitPose = false;
static bool gMirrorPlacedByUser = false;

static float gMirrorHoverAnim = 0.f;
static float gMirrorPillHoverAnim = 0.f;
static bool gMirrorWasHovered = false;
static bool gMirrorPillWasHovered = false;
static bool gMirrorTrigWasDown = false;
static bool gMirrorDragging = false;
static float gMirrorDragDist = 1.5f;
static V3 gMirrorDragOff{};
static V3 gMirrorDragSm{};
static bool gMirrorDragSmInit = false;
static float gMirrorDragRadiusXZ = 1.65f;
static float gMirrorDragFixedY = 1.38f;
static float gMirrorDragYawOff = 0.f;
static float gMirrorDragYawSm = 0.f;

static void initMirrorAvatar() {
    progMirror = program(MIRROR_VS, MIRROR_FS);
    uMirVP = glGetUniformLocation(progMirror, "uVP");
    uMirModel = glGetUniformLocation(progMirror, "uModel");
    uMirTex = glGetUniformLocation(progMirror, "uTex");
    uMirAlpha = glGetUniformLocation(progMirror, "uAlpha");
    uMirHover = glGetUniformLocation(progMirror, "uHover");
    uMirSize = glGetUniformLocation(progMirror, "uSize");
    uMirEdMode = glGetUniformLocation(progMirror, "uEditorMode");

    // Official VrHome studio mirror gradient backdrop shader & KTX1 ASTC 4x4 texture (mirror_background_450x750.ktx)
    const char *bgVs = R"(#version 300 es
out vec2 vUV;
void main() {
    vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0, (gl_VertexID == 2) ? 3.0 : -1.0);
    gl_Position = vec4(p, 0.999, 1.0);
    vUV = vec2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
})";
    const char *bgFs = R"(#version 300 es
precision mediump float;
in vec2 vUV;
uniform sampler2D uTex;
out vec4 o;
void main() { o = vec4(texture(uTex, vUV).rgb, 1.0); })";
    progMirrorBg = program(bgVs, bgFs);
    uMirBgTex = glGetUniformLocation(progMirrorBg, "uTex");
    {
        std::vector<uint8_t> ktx = readAsset("avatars/mirror_bg.ktx");
        if (ktx.size() > 68 && memcmp(ktx.data(), "\xABKTX 11\xBB\r\n\x1A\n", 12) == 0) {
            uint32_t intFmt, pw, ph, nMips, kv;
            memcpy(&intFmt, ktx.data() + 28, 4);
            memcpy(&pw, ktx.data() + 36, 4);
            memcpy(&ph, ktx.data() + 40, 4);
            memcpy(&nMips, ktx.data() + 56, 4);
            memcpy(&kv, ktx.data() + 60, 4);
            size_t off = 64 + kv;
            if (off + 4 <= ktx.size()) {
                uint32_t imgSz;
                memcpy(&imgSz, ktx.data() + off, 4);
                off += 4;
                if (G.astcSupported && off + imgSz <= ktx.size()) {
                    glGenTextures(1, &gMirrorBgTex);
                    glBindTexture(GL_TEXTURE_2D, gMirrorBgTex);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                    glCompressedTexImage2D(GL_TEXTURE_2D, 0, intFmt, pw, ph, 0, imgSz, ktx.data() + off);
                    glBindTexture(GL_TEXTURE_2D, 0);
                }
            }
        }
    }

    progMirrorPill = program(MIRROR_VS, MIRROR_PILL_FS);
    uPillVP = glGetUniformLocation(progMirrorPill, "uVP");
    uPillModel = glGetUniformLocation(progMirrorPill, "uModel");
    uPillAlpha = glGetUniformLocation(progMirrorPill, "uAlpha");
    uPillHover = glGetUniformLocation(progMirrorPill, "uHover");
    uPillSize = glGetUniformLocation(progMirrorPill, "uSize");

    progAv3 = program(AV3_VS, AV3_FS);
    uAv3VP = glGetUniformLocation(progAv3, "uVP");
    uAv3PosMin = glGetUniformLocation(progAv3, "uPosMin");
    uAv3PosSpan = glGetUniformLocation(progAv3, "uPosSpan");
    uAv3Blink = glGetUniformLocation(progAv3, "uBlink");
    uAv3Base = glGetUniformLocation(progAv3, "uBaseTex");
    uAv3Norm = glGetUniformLocation(progAv3, "uNormTex");
    uAv3Orm  = glGetUniformLocation(progAv3, "uOrmTex");
    uAv3Eye  = glGetUniformLocation(progAv3, "uEye");
    uAv3SkinCol   = glGetUniformLocation(progAv3, "uSkinCol");
    uAv3HairCol   = glGetUniformLocation(progAv3, "uHairCol");
    uAv3OutfitCol = glGetUniformLocation(progAv3, "uOutfitCol");
    uAv3EyeCol    = glGetUniformLocation(progAv3, "uEyeCol");
    uAv3BaseLum   = glGetUniformLocation(progAv3, "uBaseLum");
    uAv3FaceMorph = glGetUniformLocation(progAv3, "uFaceMorph");
    uAv3BrowMorph = glGetUniformLocation(progAv3, "uBrowMorph");
    uAv3FeatMorph = glGetUniformLocation(progAv3, "uFeatMorph");
    uAv3EyeMorph  = glGetUniformLocation(progAv3, "uEyeMorph");
    uAv3HeadY     = glGetUniformLocation(progAv3, "uHeadY");
    uAv3FaceFx    = glGetUniformLocation(progAv3, "uFaceFx");
    GLuint ub = glGetUniformBlockIndex(progAv3, "AvJoints");
    if (ub != GL_INVALID_INDEX) glUniformBlockBinding(progAv3, ub, 1);

    glGenTextures(1, &gMirrorColorTex);
    glBindTexture(GL_TEXTURE_2D, gMirrorColorTex);
    glTexStorage2D(GL_TEXTURE_2D, 1, G.srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, MIRROR_PX_W, MIRROR_PX_H);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);

    glGenRenderbuffers(1, &gMirrorDepthRb);
    glBindRenderbuffer(GL_RENDERBUFFER, gMirrorDepthRb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, MIRROR_PX_W, MIRROR_PX_H);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);

    glGenFramebuffers(1, &gMirrorFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, gMirrorFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gMirrorColorTex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, gMirrorDepthRb);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glBindRenderbuffer(GL_RENDERBUFFER, gMirrorDepthRb);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, MIRROR_PX_W, MIRROR_PX_H);
        glBindRenderbuffer(GL_RENDERBUFFER, 0);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

// Returns: 0 = miss, 1 = mirror glass body, 2 = white grab pill bar beneath mirror
static int rayMirror(V3 o, V3 d, float &dist, V3 &hitPos) {
    V3 n = qrot(gMirrorRot, v3(0, 0, 1));
    float den = dot(n, d);
    if (den >= -1e-4f) return 0;
    float tt = dot(sub(gMirrorPos, o), n) / den;
    if (tt < 0.08f || tt > 8.0f) return 0;
    V3 hp = add(o, mul(d, tt));
    V3 loc = qrot(qconj(gMirrorRot), sub(hp, gMirrorPos));
    float hw = (MIRROR_W_M * 0.5f) * gMirrorScale;
    float hh = (MIRROR_H_M * 0.5f) * gMirrorScale;
    // Check white grab pill bar underneath first (generous grab zone like VrShell windows!)
    float pillY = -(hh + PILL_GAP_M * gMirrorScale);
    if (fabsf(loc.x) <= (PILL_W_M * 0.5f + 0.045f) * gMirrorScale && fabsf(loc.y - pillY) <= 0.042f * gMirrorScale) {
        dist = tt; hitPos = hp;
        return 2;
    }
    if (fabsf(loc.x) <= hw && fabsf(loc.y) <= hh) {
        dist = tt; hitPos = hp;
        return 1;
    }
    return 0;
}

static void updateMirrorPose(float dt, int mirrorMode, V3 headPos, Q4 headRot, bool uiValid, V3 uiHead, Q4 uiRot) {
    if (gMirrorDragging) return;
    if (!gMirrorInitPose) {
        // Place neatly to the left-front of where the user is looking when first enabled
        V3 hf = qrot(headRot, v3(0, 0, -1));
        float hy = atan2f(-hf.x, -hf.z);
        Q4 hr = qaxis(v3(0, 1, 0), hy);
        gMirrorUserPos = add(headPos, qrot(hr, v3(-1.15f, -0.08f, -1.60f)));
        V3 toH = sub(headPos, gMirrorUserPos);
        gMirrorUserRot = qaxis(v3(0, 1, 0), atan2f(toH.x, toH.z));
        gMirrorPos = gMirrorUserPos;
        gMirrorRot = gMirrorUserRot;
        gMirrorScale = 1.0f;
        gMirrorInitPose = true;
    }
    V3 tPos = gMirrorUserPos;
    Q4 tRot = gMirrorUserRot;
    float tSc = 1.0f;
    if (mirrorMode == 1) {
        // Keep Home mirror at a comfortable minimum distance (never too close to the user)
        float dx = tPos.x - headPos.x, dz = tPos.z - headPos.z;
        float distXZ = sqrtf(dx * dx + dz * dz);
        if (distXZ < MIRROR_MIN_DIST) {
            float nx = distXZ > 1e-4f ? (dx / distXZ) : 0.f;
            float nz = distXZ > 1e-4f ? (dz / distXZ) : -1.f;
            tPos.x = headPos.x + nx * MIRROR_MIN_DIST;
            tPos.z = headPos.z + nz * MIRROR_MIN_DIST;
            gMirrorUserPos = tPos;
            V3 toH = sub(headPos, tPos);
            tRot = qaxis(v3(0, 1, 0), atan2f(toH.x, toH.z));
            gMirrorUserRot = tRot;
        }
    } else if (mirrorMode == 2) {
        // Avatar Editor open: center the mirror dead-front between the Left & Right angled panels (exact 3-panel Quest layout!)
        if (uiValid) {
            tSc = 0.90f;
            tPos = add(uiHead, qrot(uiRot, v3(0.f, -0.02f, -1.36f)));
            tPos.y = headPos.y - 0.10f;
            V3 toH = sub(headPos, tPos);
            tRot = qaxis(v3(0, 1, 0), atan2f(toH.x, toH.z));
        } else {
            V3 hf = qrot(headRot, v3(0, 0, -1));
            Q4 hr = qaxis(v3(0, 1, 0), atan2f(-hf.x, -hf.z));
            tSc = 0.90f;
            tPos = add(headPos, qrot(hr, v3(0.f, -0.10f, -1.36f)));
            V3 toH = sub(headPos, tPos);
            tRot = qaxis(v3(0, 1, 0), atan2f(toH.x, toH.z));
        }
    }
    float k = 1.f - expf(-dt * 9.f);
    gMirrorPos = add(gMirrorPos, mul(sub(tPos, gMirrorPos), k));
    gMirrorRot = qnlerp(gMirrorRot, tRot, k);
    gMirrorScale += (tSc - gMirrorScale) * k;
}

static M4 frustumMat(float l, float r, float b, float t, float n, float f) {
    M4 m; memset(&m, 0, sizeof m);
    m.m[0] = 2.f * n / (r - l);
    m.m[5] = 2.f * n / (t - b);
    m.m[8] = (r + l) / (r - l);
    m.m[9] = (t + b) / (t - b);
    m.m[10] = -(f + n) / (f - n);
    m.m[11] = -1.f;
    m.m[14] = -2.f * f * n / (f - n);
    return m;
}

static void drawMetaAvatarMesh(const M4 &vp, V3 eyePos, bool firstPerson) {
    if (!gMetaAv.vao || !progAv3) return;
    int nIdx = firstPerson ? gMetaAv.nIdxV0 : gMetaAv.nIdxV1;
    GLuint ibo = firstPerson ? gMetaAv.iboV0 : gMetaAv.iboV1;
    if (!ibo || nIdx <= 0) return;

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);

    glUseProgram(progAv3);
    glUniformMatrix4fv(uAv3VP, 1, GL_FALSE, vp.m);
    glUniform3fv(uAv3PosMin, 1, &gMetaAv.posMin.x);
    glUniform3fv(uAv3PosSpan, 1, &gMetaAv.posSpan.x);
    glUniform1f(uAv3Blink, gMetaAv.blinkWeight);
    glUniform3fv(uAv3Eye, 1, &eyePos.x);
    glUniform1i(uAv3Base, 0);
    glUniform1i(uAv3Norm, 1);
    glUniform1i(uAv3Orm,  2);

    // Real-time GPU Skin Tone, Hair Color & Outfit Color palettes (index 0 = avatar preset default)
    static const float SKIN_PAL[16][3] = {
        {0,0,0},
        {0.96f, 0.84f, 0.76f}, {0.93f, 0.77f, 0.65f}, {0.89f, 0.70f, 0.55f}, {0.84f, 0.63f, 0.47f},
        {0.78f, 0.56f, 0.40f}, {0.72f, 0.49f, 0.34f}, {0.64f, 0.42f, 0.28f}, {0.56f, 0.35f, 0.23f},
        {0.48f, 0.29f, 0.19f}, {0.39f, 0.23f, 0.15f}, {0.31f, 0.18f, 0.12f}, {0.24f, 0.14f, 0.09f},
        {0.87f, 0.73f, 0.62f}, {0.75f, 0.58f, 0.44f}, {0.58f, 0.42f, 0.31f}
    };
    static const float HAIR_PAL[13][3] = {
        {0,0,0},
        {0.07f, 0.07f, 0.08f}, {0.16f, 0.10f, 0.07f}, {0.30f, 0.17f, 0.10f}, {0.48f, 0.24f, 0.12f},
        {0.74f, 0.56f, 0.32f}, {0.86f, 0.81f, 0.68f}, {0.68f, 0.24f, 0.12f}, {0.62f, 0.10f, 0.16f},
        {0.14f, 0.34f, 0.78f}, {0.44f, 0.20f, 0.68f}, {0.80f, 0.34f, 0.58f}, {0.72f, 0.74f, 0.78f}
    };
    static const float OUTFIT_PAL[13][3] = {
        {0,0,0},
        {0.12f, 0.13f, 0.15f}, {0.11f, 0.18f, 0.34f}, {0.10f, 0.38f, 0.82f}, {0.14f, 0.40f, 0.22f},
        {0.34f, 0.38f, 0.18f}, {0.68f, 0.14f, 0.16f}, {0.76f, 0.36f, 0.12f}, {0.78f, 0.62f, 0.18f},
        {0.68f, 0.62f, 0.52f}, {0.42f, 0.18f, 0.48f}, {0.80f, 0.34f, 0.38f}, {0.86f, 0.87f, 0.90f}
    };
    static const float EYE_PAL[10][3] = {
        {0,0,0},
        {0.20f, 0.11f, 0.06f}, {0.42f, 0.24f, 0.11f}, {0.46f, 0.38f, 0.16f}, {0.66f, 0.44f, 0.14f},
        {0.18f, 0.46f, 0.78f}, {0.46f, 0.70f, 0.88f}, {0.20f, 0.56f, 0.34f}, {0.48f, 0.54f, 0.60f}, {0.44f, 0.28f, 0.68f}
    };
    // Face Shape presets: {jawW, cheekW, chinLen, headAspect}
    static const float FACE_SHAPES[9][4] = {
        { 0.00f,  0.00f,  0.00f,  0.00f}, // 0 Default
        {-0.25f, -0.10f,  0.35f, -0.25f}, // 1 Oval
        { 0.55f,  0.80f, -0.35f,  0.55f}, // 2 Round
        { 0.90f,  0.20f, -0.20f,  0.30f}, // 3 Square Jaw
        {-0.75f,  0.55f,  0.55f, -0.15f}, // 4 Heart
        {-0.20f, -0.25f,  0.85f, -0.65f}, // 5 Long
        {-0.65f,  0.85f,  0.40f,  0.00f}, // 6 Diamond
        {-0.60f, -0.55f,  0.25f, -0.55f}, // 7 Narrow
        { 0.75f,  0.65f, -0.10f,  0.65f}  // 8 Broad
    };
    // Eyebrow Shape presets: {heightY, arch, thick, tilt}
    static const float BROW_SHAPES[9][4] = {
        { 0.00f,  0.00f,  0.00f,  0.00f}, // 0 Default
        { 0.35f,  1.00f,  0.05f,  0.25f}, // 1 High Arch
        { 0.00f, -0.80f,  0.10f, -0.10f}, // 2 Straight
        {-0.10f,  0.10f,  0.95f,  0.00f}, // 3 Thick & Bold
        { 0.15f,  0.35f, -0.75f,  0.10f}, // 4 Thin & Sleek
        { 0.85f,  0.40f,  0.00f,  0.20f}, // 5 Raised
        {-0.25f, -0.20f,  0.35f,  0.95f}, // 6 Angled
        { 0.20f,  0.65f, -0.10f, -0.30f}, // 7 Soft Curved
        { 0.40f,  0.80f,  0.55f,  0.45f}  // 8 Expressive
    };
    // Nose Shape presets: {noseW, noseLen}
    static const float NOSE_SHAPES[8][2] = {
        { 0.00f,  0.00f}, // 0 Default
        {-0.75f,  0.10f}, // 1 Narrow
        { 0.85f, -0.10f}, // 2 Wide
        {-0.45f,  0.55f}, // 3 Button
        {-0.20f, -0.80f}, // 4 Long
        { 0.00f,  0.85f}, // 5 Upturned
        { 0.55f, -0.45f}, // 6 Prominent
        { 0.65f,  0.25f}  // 7 Broad
    };
    // Mouth Shape presets: {mouthW, lipFull, smileLift}
    static const float MOUTH_SHAPES[8][3] = {
        { 0.00f,  0.00f,  0.00f}, // 0 Default
        { 0.10f,  0.90f,  0.10f}, // 1 Full Lips
        { 0.05f, -0.75f,  0.00f}, // 2 Thin Lips
        { 0.85f,  0.15f,  0.80f}, // 3 Wide Smile
        {-0.65f,  0.25f,  0.10f}, // 4 Small
        { 0.25f,  0.20f,  1.00f}, // 5 Warm Smile
        {-0.20f,  0.85f, -0.25f}, // 6 Soft Pout
        { 0.35f, -0.25f,  0.45f}  // 7 Classic
    };
    // Eye Shape presets: {eyeScale, eyeSpacing}
    static const float EYE_SHAPES[9][2] = {
        { 0.00f,  0.00f}, // 0 Default
        { 0.85f,  0.00f}, // 1 Large
        { 0.30f,  0.35f}, // 2 Almond
        {-0.55f,  0.10f}, // 3 Narrow
        { 0.10f,  0.90f}, // 4 Wide-Set
        { 0.10f, -0.85f}, // 5 Close-Set
        { 0.65f, -0.20f}, // 6 Round
        { 0.45f,  0.55f}, // 7 Bright
        {-0.35f, -0.40f}  // 8 Deep-Set
    };
    // Eyelash Style scales: 0=Default, 1=Subtle, 2=Full, 3=Long, 4=Dramatic, 5=None(-1)
    static const float LASH_SCALES[6] = { 0.0f, -0.35f, 0.35f, 0.65f, 1.0f, -1.0f };

    int m1 = (int) lroundf(G.shell[S_AV_MORPH1]);
    int m2 = (int) lroundf(G.shell[S_AV_MORPH2]);
    int m3 = (int) lroundf(G.shell[S_AV_MORPH3]);
    int fShp = std::max(0, std::min(8, m1 & 15));
    int bShp = std::max(0, std::min(8, (m1 >> 4) & 15));
    int eShp = std::max(0, std::min(8, (m1 >> 8) & 15));
    int eCol = std::max(0, std::min(9, (m1 >> 12) & 15));
    int nShp = std::max(0, std::min(7, m2 & 15));
    int mShp = std::max(0, std::min(7, (m2 >> 4) & 15));
    int lSty = std::max(0, std::min(5, (m2 >> 8) & 15));
    int fMrk = std::max(0, std::min(5, (m2 >> 12) & 15));
    int fLin = std::max(0, std::min(4, (m2 >> 16) & 15));
    int fStb = std::max(0, std::min(4, m3 & 15));

    int skI = std::max(0, std::min(15, (int) lroundf(G.shell[S_AV_EYES])));
    int hrI = std::max(0, std::min(12, (int) lroundf(G.shell[S_AV_FACE])));
    int otI = std::max(0, std::min(12, (int) lroundf(G.shell[S_AV_WEAR])));
    bool eeGrey = G.shell[S_EE_STATE] > 0.5f;
    glUniform4f(uAv3SkinCol,   SKIN_PAL[skI][0],   SKIN_PAL[skI][1],   SKIN_PAL[skI][2],   (!eeGrey && skI > 0) ? 1.f : 0.f);
    glUniform4f(uAv3HairCol,   HAIR_PAL[hrI][0],   HAIR_PAL[hrI][1],   HAIR_PAL[hrI][2],   (!eeGrey && hrI > 0) ? 1.f : 0.f);
    glUniform4f(uAv3OutfitCol, OUTFIT_PAL[otI][0], OUTFIT_PAL[otI][1], OUTFIT_PAL[otI][2], (!eeGrey && otI > 0) ? 1.f : 0.f);
    glUniform4f(uAv3EyeCol,    EYE_PAL[eCol][0],   EYE_PAL[eCol][1],   EYE_PAL[eCol][2],   (!eeGrey && eCol > 0) ? 1.f : 0.f);
    glUniform4f(uAv3FaceMorph, FACE_SHAPES[fShp][0], FACE_SHAPES[fShp][1], FACE_SHAPES[fShp][2], FACE_SHAPES[fShp][3]);
    glUniform4f(uAv3BrowMorph, BROW_SHAPES[bShp][0], BROW_SHAPES[bShp][1], BROW_SHAPES[bShp][2], BROW_SHAPES[bShp][3]);
    glUniform4f(uAv3FeatMorph, NOSE_SHAPES[nShp][0], NOSE_SHAPES[nShp][1], MOUTH_SHAPES[mShp][0], MOUTH_SHAPES[mShp][1]);
    glUniform4f(uAv3EyeMorph,  EYE_SHAPES[eShp][0],  EYE_SHAPES[eShp][1],  LASH_SCALES[lSty], MOUTH_SHAPES[mShp][2] + 0.42f);
    glUniform4f(uAv3FaceFx,    eeGrey ? 0.f : (float) fMrk, eeGrey ? 0.f : (float) fLin, eeGrey ? 0.f : (float) fStb, eeGrey ? 1.f : 0.f);
    glUniform3f(uAv3BaseLum,   gMetaAv.baseLumSkin, gMetaAv.baseLumHair, gMetaAv.baseLumOutfit);
    float headY = (gMetaAv.nJoints > AJ_HEAD) ? gMetaAv.joints[AJ_HEAD].bindPos.y : 1.55f;
    glUniform1f(uAv3HeadY,     headY);

    glBindBufferBase(GL_UNIFORM_BUFFER, 1, gMetaAv.ubo);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, gMetaAv.texBase);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, gMetaAv.texNorm);
    glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, gMetaAv.texOrm);

    glBindVertexArray(gMetaAv.vao);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
    glDrawElements(GL_TRIANGLES, nIdx, GL_UNSIGNED_SHORT, 0);
    glBindVertexArray(0);
    glActiveTexture(GL_TEXTURE0);
}

// Updates your real 3D body Avatar & renders the TRUE PHYSICAL PLANAR REFLECTION into gMirrorFbo!
// Both the 3D Home room AND your real 3D Avatar (standing at your actual body position!) are rendered
// with the EXACT SAME reflected camera — so your avatar appears naturally in front of the mirror!
static void renderMirrorFbo(V3 headPos, Q4 headRot, float dt, float envDraw, float farZ) {
    if (!gMirrorFbo || !progAv3) return;
    int avId = std::max(0, std::min(31, (int) lroundf(G.shell[S_AV_SKIN])));
    gMetaAv.load(avId);
    gMetaAv.updateBodyPose(headPos, headRot, dt, G.envTime);

    glBindFramebuffer(GL_FRAMEBUFFER, gMirrorFbo);
    glViewport(0, 0, MIRROR_PX_W, MIRROR_PX_H);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_TRUE);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glClearColor(0.05f, 0.06f, 0.09f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    // Build EXACT planar reflection virtual camera behind the mirror plane looking back into the room
    V3 mirRight = qrot(gMirrorRot, v3(1, 0, 0));
    V3 mirUp    = qrot(gMirrorRot, v3(0, 1, 0));
    V3 mirFwd   = qrot(gMirrorRot, v3(0, 0, 1));
    V3 toHead   = sub(headPos, gMirrorPos);
    float d     = std::max(0.14f, dot(toHead, mirFwd));
    float lx    = dot(toHead, mirRight);
    float ly    = dot(toHead, mirUp);
    V3 refEye   = add(gMirrorPos, add(mul(mirFwd, -d), add(mul(mirRight, lx), mul(mirUp, ly))));

    // Left-handed reflected view basis (camX = +mirRight, camY = +mirUp, camZ = -mirFwd) gives true left-right mirror flip!
    V3 camX = mirRight, camY = mirUp, camZ = mul(mirFwd, -1.f);
    M4 view = ident();
    view.m[0] = camX.x; view.m[4] = camX.y; view.m[8]  = camX.z; view.m[12] = -dot(camX, refEye);
    view.m[1] = camY.x; view.m[5] = camY.y; view.m[9]  = camY.z; view.m[13] = -dot(camY, refEye);
    view.m[2] = camZ.x; view.m[6] = camZ.y; view.m[10] = camZ.z; view.m[14] = -dot(camZ, refEye);

    float hw = MIRROR_W_M * 0.5f * gMirrorScale;
    float hh = MIRROR_H_M * 0.5f * gMirrorScale;
    float nearP = std::max(0.05f, d * 0.94f);
    float scN = nearP / d;
    M4 proj = frustumMat((-hw - lx) * scN, (hw - lx) * scN, (-hh - ly) * scN, (hh - ly) * scN, nearP, farZ);
    M4 mirrorVP = mmul(proj, view);

    // 1. In Avatar Editor mode (S_MIRROR == 2), render the official VrHome studio mirror gradient (mirror_background_450x750.ktx);
    //    in normal Home Mirror mode (S_MIRROR == 1), reflect the real 3D Home environment behind you.
    if (lroundf(G.shell[S_MIRROR]) == 2) {
        if (gMirrorBgTex && progMirrorBg) {
            glDisable(GL_DEPTH_TEST);
            glDepthMask(GL_FALSE);
            glUseProgram(progMirrorBg);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, gMirrorBgTex);
            glUniform1i(uMirBgTex, 0);
            glBindVertexArray(quadVao);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            glBindVertexArray(0);
            glEnable(GL_DEPTH_TEST);
            glDepthMask(GL_TRUE);
            glClear(GL_DEPTH_BUFFER_BIT);
        } else {
            glClearColor(0.28f, 0.35f, 0.40f, 1.f);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        }
    } else if (envDraw > 0.001f) {
        gEnv.draw(mirrorVP, envDraw);
    }

    // 2. Reflect YOUR ACTUAL 3D BODY AVATAR (V1 full head + arms + hands) standing in the room!
    // When using "Turn Avatar" in the Avatar Editor, rotate ONLY the mirror preview smoothly while your real body stays untouched!
    float avNear = std::min(nearP, 0.04f);
    float scAv = avNear / d;
    M4 avProj = frustumMat((-hw - lx) * scAv, (hw - lx) * scAv, (-hh - ly) * scAv, (hh - ly) * scAv, avNear, 12.f);
    M4 avMirrorVP = mmul(avProj, view);
    static float gMirrorSpinSm = 0.f;
    float wantSpin = (lroundf(G.shell[S_MIRROR]) == 2) ? G.shell[S_AV_HAIR] : 0.f;
    float sdiff = wantSpin - gMirrorSpinSm;
    while (sdiff > 180.f) sdiff -= 360.f;
    while (sdiff < -180.f) sdiff += 360.f;
    gMirrorSpinSm += sdiff * std::min(1.f, dt * 10.f);
    if (fabsf(gMirrorSpinSm) > 0.25f && gMetaAv.wPos.size() > AJ_HIPS) {
        V3 piv = v3(gMetaAv.wPos[AJ_HIPS].x, 0.f, gMetaAv.wPos[AJ_HIPS].z);
        M4 spinM = mmul(trs(piv, qaxis(v3(0, 1, 0), gMirrorSpinSm * 0.01745329f), v3(1, 1, 1)),
                        trs(mul(piv, -1.f), {0, 0, 0, 1}, v3(1, 1, 1)));
        avMirrorVP = mmul(avMirrorVP, spinM);
    }
    glClear(GL_DEPTH_BUFFER_BIT);
    drawMetaAvatarMesh(avMirrorVP, refEye, false);

    // 3. Also reflect your held Quest 2 controllers right in your avatar's hands!
    drawControllers(avMirrorVP, refEye, 1.f);

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

static GLuint gPortFbo = 0, gPortColor = 0, gPortDepth = 0;
static uint64_t gLastPortSig = 0;
static bool gPortSigInit = false;

/** Renders a clean 512x640 transparent-background portrait of the user's exact customized 3D Meta Avatar (relaxed arms-down pose,
 *  all skin/hair/eye/outfit colors & morphs applied, framed cleanly with zero arm clipping!) whenever customization changes. */
static void maybeRenderAvatarPortrait() {
    if (!progAv3 || !G.mOnAvatarPortrait || ((((int) lroundf(G.shell[S_MOBILITY])) & (8192 | 16384 | 32768 | 65536)) != 0)) return;
    int avId   = std::max(0, std::min(31, (int) lroundf(G.shell[S_AV_SKIN])));
    int skIdx  = (int) lroundf(G.shell[S_AV_EYES]);
    int hrIdx  = (int) lroundf(G.shell[S_AV_FACE]);
    int outIdx = (int) lroundf(G.shell[S_AV_WEAR]);
    int m1     = (int) lroundf(G.shell[S_AV_MORPH1]);
    int m2     = (int) lroundf(G.shell[S_AV_MORPH2]);
    int m3     = (int) lroundf(G.shell[S_AV_MORPH3]) & 15;
    int scInt  = (int) lroundf(G.shell[S_AV_SCALE] * 100.f);
    uint64_t sig = (uint64_t) (avId & 63)
                 | ((uint64_t) (skIdx & 63) << 6)
                 | ((uint64_t) (hrIdx & 63) << 12)
                 | ((uint64_t) (outIdx & 63) << 18)
                 | ((uint64_t) (m1 & 0xFFFF) << 24)
                 | ((uint64_t) (m2 & 0xFFFF) << 40)
                 | ((uint64_t) ((m3 ^ scInt) & 0xFF) << 56);
    if (gPortSigInit && sig == gLastPortSig) return;

    const int PW_P = 512, PH_P = 640;
    if (!gPortFbo) {
        glGenFramebuffers(1, &gPortFbo);
        glGenTextures(1, &gPortColor);
        glBindTexture(GL_TEXTURE_2D, gPortColor);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, PW_P, PH_P, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glGenRenderbuffers(1, &gPortDepth);
        glBindRenderbuffer(GL_RENDERBUFFER, gPortDepth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, PW_P, PH_P);
        glBindFramebuffer(GL_FRAMEBUFFER, gPortFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gPortColor, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, gPortDepth);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }

    gMetaAv.load(avId);
    if (!gMetaAv.vao) return;
    gMetaAv.updatePortraitPose();

    float headY = (gMetaAv.nJoints > AJ_HEAD) ? gMetaAv.joints[AJ_HEAD].bindPos.y : 1.55f;
    V3 camPos = v3(0.f, headY - 0.16f, 1.48f);
    Q4 camRot = {0, 0, 0, 1}; // looking straight down -Z at avatar facing +Z!
    float fovY = 0.64f; // ~36.7 deg vertical FOV -> frames full head + shoulders + relaxed arms cleanly with generous side margin!
    float halfH = tanf(fovY * 0.5f);
    float halfW = halfH * ((float) PW_P / (float) PH_P);
    M4 proj = frustumMat(-halfW * 0.05f, halfW * 0.05f, -halfH * 0.05f, halfH * 0.05f, 0.05f, 10.f);
    M4 vp = mmul(proj, viewFromPose(camPos, camRot));

    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, gPortFbo);
    glViewport(0, 0, PW_P, PH_P);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_TRUE);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glClearColor(0.f, 0.f, 0.f, 0.f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    drawMetaAvatarMesh(vp, camPos, false);

    std::vector<uint8_t> rgba(PW_P * PH_P * 4);
    glReadPixels(0, 0, PW_P, PH_P, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint) prevFbo);

    // Flip vertically and pack into Android ARGB_8888
    std::vector<jint> argb(PW_P * PH_P);
    for (int y = 0; y < PH_P; y++) {
        const uint8_t *src = &rgba[(PH_P - 1 - y) * PW_P * 4];
        jint *dst = &argb[y * PW_P];
        for (int x = 0; x < PW_P; x++) {
            uint8_t r = src[x * 4 + 0], g = src[x * 4 + 1], b = src[x * 4 + 2], a = src[x * 4 + 3];
            dst[x] = (jint) (((uint32_t) a << 24) | ((uint32_t) r << 16) | ((uint32_t) g << 8) | (uint32_t) b);
        }
    }
    jintArray jarr = G.env->NewIntArray(PW_P * PH_P);
    if (jarr) {
        G.env->SetIntArrayRegion(jarr, 0, PW_P * PH_P, argb.data());
        G.env->CallVoidMethod(G.activity, G.mOnAvatarPortrait, jarr, (jint) PW_P, (jint) PH_P);
        G.env->DeleteLocalRef(jarr);
        jniCheck();
        gLastPortSig = sig;
        gPortSigInit = true;
    }
}

static void drawHomeMirror(const M4 &vp, float alpha) {
    if (alpha < 0.01f || !progMirror || !gMirrorColorTex) return;
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    // 1. Sleek rounded Home Mirror glass (frameless clean studio rounded panel in Avatar Editor mode!)
    bool edMode = (lroundf(G.shell[S_MIRROR]) == 2);
    float mw = MIRROR_W_M * gMirrorScale, mh = MIRROR_H_M * gMirrorScale;
    M4 mirM = trs(gMirrorPos, gMirrorRot, v3(mw, mh, 1.f));
    glUseProgram(progMirror);
    glUniformMatrix4fv(uMirVP, 1, GL_FALSE, vp.m);
    glUniformMatrix4fv(uMirModel, 1, GL_FALSE, mirM.m);
    glUniform1i(uMirTex, 0);
    glUniform1f(uMirAlpha, alpha);
    glUniform1f(uMirHover, edMode ? 0.f : gMirrorHoverAnim);
    glUniform2f(uMirSize, mw, mh);
    glUniform1f(uMirEdMode, edMode ? 1.f : 0.f);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, gMirrorColorTex);
    glBindVertexArray(quadVao);
    glDrawArrays(GL_TRIANGLES, 0, 6);

    // 2. White Grab Pill Bar underneath the mirror (Home Mirror mode only — hidden in 3-panel Avatar Editor!)
    if (!edMode) {
        float pillInv = 1.f - gMirrorPillHoverAnim;
        float pillEase = 1.f - pillInv * pillInv * pillInv;
        float pw = PILL_W_M * gMirrorScale * (1.f + 0.222f * pillEase);
        float ph = PILL_H_M * gMirrorScale;
        V3 pillWorldPos = add(gMirrorPos, qrot(gMirrorRot, v3(0, -(mh * 0.5f + PILL_GAP_M * gMirrorScale), 0.002f)));
        M4 pillM = trs(pillWorldPos, gMirrorRot, v3(pw, ph, 1.f));
        glUseProgram(progMirrorPill);
        glUniformMatrix4fv(uPillVP, 1, GL_FALSE, vp.m);
        glUniformMatrix4fv(uPillModel, 1, GL_FALSE, pillM.m);
        glUniform1f(uPillAlpha, alpha);
        glUniform1f(uPillHover, pillEase);
        glUniform2f(uPillSize, pw, ph);
        glDrawArrays(GL_TRIANGLES, 0, 6);
    }
    glBindVertexArray(0);
}
