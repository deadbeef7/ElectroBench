#version 300 es
// Android GLES 3.00 port of master shaders/pole/object_frag.glsl.
//
// The shading model is unchanged:
//   * GGX direct sun with Smith-Schlick visibility (k = alpha/2) and a Schlick
//     Fresnel whose F0 is the material's;
//   * ambient from the scene's own sky, so a galvanised pole reflects the
//     orange horizon rather than a hand-picked constant;
//   * a sun shadow map with normal offset, slope-scaled bias and a rotated
//     Vogel-disk PCF kernel;
//   * wet asphalt with a water Fresnel and roughness-driven sky reflection, and
//     aerial perspective into the sky colour at that azimuth.
//
// ES 3.00 keeps the Android path on the same shader language as scene 1. The
// pixel footprint used to gate the octave detail is derived from view distance
// (same octaveRes() cutoffs), textureLod() gives the cube lookup its mip level,
// and the shadow map stores depth packed into RGBA8 (see shadow_frag.glsl).
precision highp float;
precision highp int;

in highp vec3 vWorld;
in highp vec3 vNormal;
in highp vec3 vColor;
flat in highp float vMat;
in highp float vAlpha;

out vec4 fragColor;

uniform highp vec3  uEyePos;
uniform highp vec3  uSunDir;
uniform highp float uTime;
uniform float uRoadX;
uniform float uHdrOut;

uniform highp samplerCube uSkyEnvTex;
uniform float uEnvMaxLod;
uniform float uEnvCube;      // 1 = sample the cube, 0 = analytic dusk sky

uniform highp sampler2D uShadowMap;   // cascade 0: light-space x < 0.5
uniform highp sampler2D uShadowMapB;  // cascade 1: light-space x > 0.5
uniform mat4  uLightVP;
uniform vec2  uShadowTexel;
uniform float uShadowBias;
uniform float uShadowNoffset;
uniform float uShadowEnabled;
uniform float uShadowSplit;
uniform float uShadowRange;

const float kMatPaint     = 0.0;
const float kMatWood      = 1.0;
const float kMatGround    = 2.0;
const float kMatRoad      = 3.0;
const float kMatLine      = 4.0;
const float kMatCable     = 5.0;
const float kMatCeramic   = 6.0;
const float kMatMetal     = 7.0;
const float kMatWall      = 8.0;
const float kMatRoof      = 9.0;
const float kMatGlass     = 10.0;
const float kMatLeaf      = 11.0;
const float kMatShadow    = 12.0;
const float kMatGlow      = 13.0;
const float kMatSteel     = 14.0;
const float kMatKerb      = 15.0;
const float kMatConcrete  = 16.0;
const float kMatPaving    = 17.0;
const float kMatBark      = 18.0;
const float kMatEnamel    = 19.0;
const float kMatPoleConcrete = 20.0;
const float kMatPoleWood  = 21.0;

const float PI = 3.14159265359;

vec3 finite3(vec3 v) {
    bvec3 bad = bvec3(isnan(v.x) || isinf(v.x), isnan(v.y) || isinf(v.y),
                      isnan(v.z) || isinf(v.z));
    return mix(v, vec3(0.0), bad);
}

// --------------------------------------------------------------------- noise
float hash21(vec2 p) {
    vec3 q = fract(vec3(p.x, p.y, p.x) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}
float vnoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}
// Detail octaves fade out once their own wavelength is down to a few pixels:
// foot is metres per pixel, so foot * freq is cycles per pixel. Fading from
// about five pixels a cycle to under two keeps the finest aggregate and grain
// from turning a kerb top or a wall into a band of white-and-black confetti at
// the distances this corridor is shot from.
float octaveRes(float foot, float freq) {
    return 1.0 - smoothstep(0.18, 0.55, foot * freq);
}

// Bump from a procedural height field, evaluated per pixel. The surface
// gradient is reconstructed from the screen-space derivatives of the world
// position (Mikkelsen's unparameterised bump mapping), so it works on geometry
// with no tangents and no UVs, and it stays correct at the grazing angles
// where a hand-rolled tangent basis falls apart. h is a height in metres.
// All derivatives are taken by the caller before any branch: a derivative
// evaluated inside a non-uniform branch returns undefined values on AMD GPUs
// and shows up as flickering patches along every material boundary.
vec3 bumpNormal(vec3 N, vec3 dpdx, vec3 dpdy, float hdx, float hdy) {
    vec3 r1 = cross(dpdy, N);
    vec3 r2 = cross(N, dpdx);
    float det = dot(dpdx, r1);
    float adet = max(abs(det), 1e-7);
    // Confidence in the reconstruction: the footprint's area projected on the
    // normal, as a fraction of its own area. Face-on it is 1; as the surface
    // turns edge-on to the eye the footprint collapses and the split inverts,
    // so a one-pixel step of the gradient becomes a tilt of tens of degrees.
    // Left unweighted that tilt is enough to turn a wall that is almost
    // parallel to a low sun between fully lit and fully unlit from pixel to
    // pixel, which reads as a strip of white confetti along the corner of a
    // house. Fading the relief out on edge-on surfaces keeps the bump where it
    // can be trusted and leaves the silhouette clean.
    float conf = smoothstep(0.06, 0.35, adet / (length(dpdx) * length(dpdy) + 1e-9));
    if (conf <= 0.0) return N;
    vec3 grad = sign(det == 0.0 ? 1.0 : det) * (hdx * r1 + hdy * r2);
    // Slope in world units. The unparameterised reconstruction is singular at
    // grazing angles, where a one-pixel step covers metres of surface; cap the
    // slope so a noisy gradient cannot tip a ground plane into the sky.
    vec3 slope = grad / adet;
    float sl = length(slope);
    slope *= min(sl, 0.55) / max(sl, 1e-6);
    return normalize(N - slope * conf);
}

// ------------------------------------------------------------------ sky lookup
// The v0.6 sky after its amber dusk grade, evaluated analytically. Used on the
// Vita, whose cubemap has no mip chain; `lod` blurs toward the mean radiance the
// way the cube's mips would.
vec3 analyticDuskSky(vec3 d, float lod) {
    vec3 n = normalize(d);
    float h = clamp(n.y, 0.0, 1.0);
    vec3 horizon = vec3(0.62, 0.255, 0.075);
    vec3 mid     = vec3(0.28, 0.115, 0.045);
    vec3 zenith  = vec3(0.085, 0.032, 0.012);
    vec3 c = mix(horizon, mid, smoothstep(0.0, 0.10, h));
    c = mix(c, zenith, smoothstep(0.08, 0.65, h));
    float sunAmt = max(dot(n, normalize(uSunDir)), 0.0);
    c += vec3(0.55, 0.22, 0.07) * pow(sunAmt, 10.0)
       * (1.0 - smoothstep(0.0, 0.35, h));
    vec3 mean = vec3(dot(c, vec3(0.333)));
    c = mix(c, mean, clamp(lod / 14.0, 0.0, 0.85));
    // The graded sky's linear radiance is about this much; matching it keeps
    // the port's ambient and wet-road reflections from over-exposing the frame
    // (the port feeds them straight into its HDR camera, without the cube's
    // cosine-convolved mip levels to attenuate them).
    return c * 0.55;
}

vec3 skyAt(vec3 d, float lod) {
    if (uEnvCube > 0.5) return textureLod(uSkyEnvTex, d, lod).rgb;
    return analyticDuskSky(d, lod);
}

// ------------------------------------------------------------------ shadowing
// Sun map for the whole corridor: one map built from a fixed world box and a
// fixed sun, so it cannot slide with the camera and never has to be rebuilt.
// The port stores it as RGBA8 with the depth packed into red and green (see
// shadow_frag.glsl); the desktop scene's depth-texture path is not available on
// vitaGL, and 16 bits is a few millimetres across this corridor.
float unpackShadowDepth(vec4 p) {
    return p.r + p.g / 255.0;
}

float shadowFactor(vec3 P, vec3 N, float NoL, float dist) {
    if (uShadowEnabled < 0.5) return 1.0;
    // Project with the whole-footprint matrix; its x splits the two cascades at
    // uShadowSplit (0.5). Each half is stored at full resolution, so a half map
    // is sampled with x stretched back across its own [0,1].
    vec4 lp = uLightVP * vec4(P + N * uShadowNoffset, 1.0);
    vec3 sc = lp.xyz / max(lp.w, 1e-5);
    sc = sc * 0.5 + 0.5;
    if (sc.x < 0.002 || sc.x > 0.998 || sc.y < 0.002 || sc.y > 0.998 || sc.z > 1.0)
        return 1.0;
    float cosT = clamp(NoL, 0.0, 1.0);
    float tanT = sqrt(max(1.0 - cosT * cosT, 0.0)) / max(cosT, 0.08);
    float bias = uShadowBias * (1.0 + clamp(tanT, 0.0, 12.0));

    // A 16-tap Vogel disk, rotated per pixel so the taps do not beat against the
    // map's own grid. Its radius grows with the receiver's distance: the near
    // ground keeps a firm edge, while a run forty metres out - where one texel
    // covers several pixels - is averaged over enough of them that the edge
    // reads as a gradient instead of a staircase.
    float angle = fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453)
                  * 6.2831853;
    mat2 rot = mat2(cos(angle), sin(angle), -sin(angle), cos(angle));
    const int kBlockTaps = 8;
    const int kTaps = 20;
    float radius = 2.8 + clamp(dist * 0.09, 0.0, 3.2);
    float band = uShadowTexel.x;
    float t = smoothstep(uShadowSplit - band, uShadowSplit + band, sc.x);
    float sumA = 1.0, sumB = 1.0;
    if (sc.x < uShadowSplit + band) {
        vec2 uv = vec2(clamp(sc.x * 2.0, 0.0, 1.0), sc.y);
        float blockSum = 0.0, blockCount = 0.0;
        for (int i = 0; i < kBlockTaps; i++) {
            float fi = float(i) + 0.5;
            float rb = sqrt(fi / float(kBlockTaps)) * 10.0;
            float theta = fi * 2.39996323;
            vec2 o = rot * vec2(cos(theta), sin(theta)) * rb;
            float d = unpackShadowDepth(texture(uShadowMap, uv + o * uShadowTexel));
            if (d < sc.z - bias) { blockSum += d; blockCount += 1.0; }
        }
        if (blockCount <= 0.0) {
            sumA = 1.0;
        } else {
            float blockerDist = max((sc.z - bias) - blockSum / blockCount, 0.0) * uShadowRange;
            float pen = clamp(blockerDist * 0.27, 1.3, 9.0);
            float sum = 0.0;
            for (int i = 0; i < kTaps; i++) {
                float fi = float(i) + 0.5;
                float r = sqrt(fi / float(kTaps)) * pen;
                float theta = fi * 2.39996323;
                vec2 o = rot * vec2(cos(theta), sin(theta)) * r;
                sum += step(sc.z - bias,
                            unpackShadowDepth(texture(uShadowMap, uv + o * uShadowTexel)));
            }
            sumA = sum / float(kTaps);
        }
    }
    if (sc.x > uShadowSplit - band) {
        vec2 uv = vec2(clamp((sc.x - uShadowSplit) * 2.0, 0.0, 1.0), sc.y);
        float blockSum = 0.0, blockCount = 0.0;
        for (int i = 0; i < kBlockTaps; i++) {
            float fi = float(i) + 0.5;
            float rb = sqrt(fi / float(kBlockTaps)) * 10.0;
            float theta = fi * 2.39996323;
            vec2 o = rot * vec2(cos(theta), sin(theta)) * rb;
            float d = unpackShadowDepth(texture(uShadowMapB, uv + o * uShadowTexel));
            if (d < sc.z - bias) { blockSum += d; blockCount += 1.0; }
        }
        if (blockCount <= 0.0) {
            sumB = 1.0;
        } else {
            float blockerDist = max((sc.z - bias) - blockSum / blockCount, 0.0) * uShadowRange;
            float pen = clamp(blockerDist * 0.27, 1.3, 9.0);
            float sum = 0.0;
            for (int i = 0; i < kTaps; i++) {
                float fi = float(i) + 0.5;
                float r = sqrt(fi / float(kTaps)) * pen;
                float theta = fi * 2.39996323;
                vec2 o = rot * vec2(cos(theta), sin(theta)) * r;
                sum += step(sc.z - bias,
                            unpackShadowDepth(texture(uShadowMapB, uv + o * uShadowTexel)));
            }
            sumB = sum / float(kTaps);
        }
    }
    return mix(sumA, sumB, t);
}

// ------------------------------------------------------------------ materials
struct Surface {
    vec3  albedo;
    float rough;
    float metal;
    vec3  f0;
    vec3  emission;
    float height;   // metres of procedural relief, 0 for smooth surfaces
};

Surface makeSurface(float m, vec3 P, float foot, float dayW) {
    Surface s;
    s.albedo = vColor;
    s.rough = 0.82;
    s.metal = 0.0;
    s.f0 = vec3(0.04);
    s.emission = vec3(0.0);
    s.height = 0.0;

    if (m == kMatGround) {
        float n0 = vnoise(P.xz * 0.135 + 3.7);
        float n1 = vnoise(P.xz * 0.42);
        float n2 = vnoise(P.xz * 2.10);
        float gMid = octaveRes(foot, 4.0);
        float nMid = gMid > 0.02 ? vnoise(P.xz * 4.0 + 3.0) : 0.5;
        float g3 = octaveRes(foot, 7.5);
        float n3 = g3 > 0.02 ? vnoise(P.xz * 7.5) : 0.5;

        // Verge: patchy dry grass and bare soil instead of a flat grey sheet.
        vec3 soil = vec3(0.150, 0.128, 0.098);
        vec3 grass = vec3(0.082, 0.130, 0.056);
        float gMix = smoothstep(0.36, 0.72, n0 * 0.60 + n1 * 0.40);
        vec3 base = mix(soil, grass, gMix);
        base *= 0.66 + 0.52 * n2 + 0.20 * (nMid - 0.5) * gMid
              + 0.16 * (n3 - 0.5) * g3;
        base *= mix(0.68, 1.0, smoothstep(0.15, 0.85, n0 * 0.5 + n2 * 0.5));
        // Worn dirt and gravel shoulder beside the road.
        float shoulder = exp(-pow((abs(P.x - uRoadX) - 4.15) / 1.45, 2.0));
        base = mix(base, vec3(0.215, 0.190, 0.155) * (0.75 + 0.45 * n2),
                   shoulder * 0.62);
        s.albedo = base * (0.50 + 2.9 * dot(vColor, vec3(0.3333)));
        s.height = 0.015 * (n1 - 0.5) + 0.006 * (n2 - 0.5)
                 + 0.008 * (n0 - 0.5) * octaveRes(foot, 1.2)
                 + 0.004 * (nMid - 0.5) * gMid;
        s.rough = 0.96;
    } else if (m == kMatRoad) {
        float rx = P.x - uRoadX;
        float n = vnoise(P.xz * 1.30);
        float tone = vnoise(P.xz * 0.21 + 8.0);
        s.albedo *= 0.78 + 0.34 * n + 0.26 * (tone - 0.5);

        float gLong = octaveRes(foot, 2.6);
        float nLong = gLong > 0.02
                          ? vnoise(vec2(P.x * 2.6, P.z * 0.16 + 5.0)) : 0.5;
        s.albedo *= mix(1.0, 0.72 + 0.58 * nLong, gLong);

        // Lighter polished wheel tracks either side of the crown.
        float track = exp(-pow((abs(rx) - 1.22) / 0.44, 2.0));
        s.albedo = mix(s.albedo, s.albedo * 1.16 + vec3(0.004), track * 0.55);
        // Oil drip strip down the middle of each lane.
        s.albedo *= 1.0 - 0.12 * exp(-pow(rx / 0.52, 2.0));

        // Darker, smoother tar repair patches with straight edges.
        float patchZone = abs(fract(P.z * 0.038 + P.x * 0.013 + 0.4) - 0.5) * 2.0;
        float patchMask = smoothstep(0.58, 0.66,
                                     vnoise(vec2(P.x * 0.17, P.z * 0.075) + 21.0))
                        * (1.0 - smoothstep(0.70, 0.86, patchZone));
        s.albedo = mix(s.albedo, s.albedo * 0.60, patchMask * 0.80);

        // Long hairline cracks, stretched along the carriageway. Albedo only:
        // a height step at the crack edge tilts the normal, and the damp road
        // then catches the sky as a bright line along every crack.
        float crackN = abs(vnoise(vec2(P.x * 2.9 + sin(P.z * 0.7) * 1.3,
                                      P.z * 0.22)) - 0.5);
        float crackMask = smoothstep(0.38, 0.62, vnoise(P.xz * 0.13 + 31.0))
                        * (1.0 - smoothstep(0.018, 0.055, foot));
        float crack = (1.0 - smoothstep(0.0, 0.012, crackN)) * crackMask;
        s.albedo *= 1.0 - 0.72 * crack;

        float joint = 1.0 - 0.10 * exp(-pow(fract(P.z * 0.238) / 0.05, 2.0));
        s.albedo *= joint;

        // Grime gathers along the gutter line.
        float gutter = exp(-pow((abs(rx) - 2.55) / 0.20, 2.0));
        s.albedo = mix(s.albedo, s.albedo * 0.68 + vec3(0.010, 0.009, 0.007),
                       gutter * 0.55);

        // Damp patches and standing water. Water darkens the substrate and
        // drops the roughness; it is not a separate additive sheen.
        float wp = exp(-pow((abs(rx) - 1.05) / 0.44, 2.0));
        float wpHalo = exp(-pow((abs(rx) - 1.05) / 0.95, 2.0));
        float damp = smoothstep(0.66, 0.94, vnoise(P.xz * 0.30 + 11.0));
        damp = clamp(damp * 0.42 + wpHalo * 0.22, 0.0, 1.0);
        damp = clamp(damp + 0.32 * exp(-pow((abs(rx) - 2.45) / 0.36, 2.0)), 0.0, 1.0);
        damp *= 1.0 - patchMask * 0.5;
        s.albedo *= mix(1.0, 0.60, damp);

        float gRoad = octaveRes(foot, 11.0);
        if (gRoad > 0.02)
            s.albedo += (vnoise(P.xz * 11.0) - 0.5) * 0.085 * gRoad;

        s.rough = mix(0.88, 0.24, damp) * mix(1.0, 0.76, patchMask);
        s.f0 = mix(vec3(0.035), vec3(0.014), damp);   // wet = water interface
        // Coarse aggregate and the tar patch; flattened where wet. Cracks stay
        // out of the height field so they never glow.
        s.height = (0.0032 * (n - 0.5)
                  + 0.0020 * (nLong - 0.5) * gLong
                  + 0.0016 * (vnoise(P.xz * 11.0) - 0.5) * gRoad
                  + 0.0040 * patchMask)
                 * mix(1.0, 0.15, damp);
    } else if (m == kMatLine) {
        float wear = octaveRes(foot, 6.0);
        float wearN = wear > 0.02 ? vnoise(P.xz * 6.0) : 0.5;
        s.albedo *= 0.78 + 0.34 * wearN * wear;
        s.height = 0.0006 * (wearN - 0.5) * wear;
        s.rough = 0.72;
    } else if (m == kMatWood) {
        float along = P.y * 1.15 + (P.x + P.z) * 0.06;
        float g1 = vnoise(vec2((P.x + P.z) * 6.5, along));
        float gGrain = octaveRes(foot, 19.0);
        float g2 = gGrain > 0.02 ? vnoise(vec2((P.x + P.z) * 19.0, along * 2.6)) : 0.5;
        s.albedo *= 0.80 + 0.28 * g1 + 0.16 * g2 * gGrain;
        s.albedo *= mix(0.70, 1.0, smoothstep(0.0, 1.20, P.y));
        s.height = 0.0020 * (g1 - 0.5) + 0.0011 * (g2 - 0.5) * gGrain;
        s.rough = 0.88;
    } else if (m == kMatBark) {
        // Bark: long vertical ridges broken by deep fissures, furrowed corky
        // plates, grey-green lichen and moss creeping up from the damp foot.
        // The trunk has no UVs, so the horizontal coordinate comes from world
        // x+z, warped by slow noise so the ridges wander instead of running as
        // ruler lines.
        float hcoord = P.x + P.z * 1.31;
        float warp = vnoise(vec2(hcoord * 1.9, P.y * 0.55));
        float along = P.y * 1.05 + warp * 1.6;
        float ridge = vnoise(vec2(hcoord * 7.5 + warp * 2.2, along));
        float plate = vnoise(vec2(hcoord * 3.1 + warp, P.y * 1.7 + 4.0));
        float fine = vnoise(vec2(hcoord * 21.0, P.y * 5.0));
        float gRidge = octaveRes(foot, 7.5);
        float gFine = octaveRes(foot, 21.0);
        float furrow = 1.0 - smoothstep(0.0, 0.16, abs(ridge - 0.5));
        s.albedo *= 0.80 + 0.34 * plate;
        s.albedo *= mix(1.0, 0.84 + 0.34 * ridge, gRidge * 0.9 + 0.1);
        s.albedo *= 1.0 - 0.52 * furrow * gRidge;
        s.albedo *= mix(1.0, 0.86 + 0.30 * fine, gFine);
        float lichen = smoothstep(0.62, 0.88,
                                  vnoise(vec2(hcoord * 2.7, P.y * 1.35) + 17.0));
        s.albedo = mix(s.albedo, vec3(0.150, 0.158, 0.128), lichen * 0.38);
        float mossN = vnoise(vec2(hcoord * 2.1, P.y * 0.9) + 43.0);
        float moss = smoothstep(0.50, 0.86, mossN)
                   * (1.0 - smoothstep(0.15, 1.30, P.y));
        s.albedo = mix(s.albedo, vec3(0.062, 0.092, 0.040), moss * 0.62);
        s.height = 0.016 * (ridge - 0.5) * gRidge
                 + 0.006 * (plate - 0.5) * gRidge
                 + 0.0025 * (fine - 0.5) * gFine
                 - 0.012 * furrow * gRidge;
        s.rough = 0.92 - 0.10 * moss;
    } else if (m == kMatPaint) {
        // General painted metal and timber trim: thin paint over primer, with
        // sun-faded mottling, grime streaks and small chips at exposed spots.
        float tone = vnoise(vec2((P.x + P.z) * 0.85, P.y * 0.55));
        float grime = smoothstep(0.55, 0.95, vnoise(vec2((P.x - P.z) * 5.2, P.y * 0.35)));
        float gFine = octaveRes(foot, 30.0);
        float fine = gFine > 0.02 ? vnoise(P.xz * 30.0 + P.y * 11.0) : 0.5;
        float chipN = vnoise(P.xz * 4.7 + vec2(P.y * 1.31, 7.3));
        float chip = smoothstep(0.86, 0.95, chipN)
                   * smoothstep(0.35, 0.90, vnoise(P.xz * 1.3 + P.y * 0.7));
        s.albedo *= 0.90 + 0.18 * tone;
        s.albedo = mix(s.albedo, s.albedo * 1.16 + vec3(0.012),
                       smoothstep(0.45, 0.90, tone) * 0.35);
        s.albedo = mix(s.albedo, s.albedo * 0.72, grime * 0.35);
        s.albedo = mix(s.albedo, vec3(0.130, 0.075, 0.040), chip * 0.75);
        s.height = 0.0007 * (tone - 0.5) + 0.0008 * (fine - 0.5) * gFine
                 - 0.0012 * chip;
        s.rough = mix(0.66, 0.52, tone) + 0.25 * chip;
        s.metal = chip * 0.35;
        s.f0 = mix(vec3(0.04), vec3(0.22, 0.12, 0.06), chip * 0.6);
    } else if (m == kMatEnamel) {
        // Stoved enamel on pole transformers, switchgear and junction boxes:
        // orange-peel gloss with sun fade, grime runs and chips that bleed rust.
        float hc = P.x + P.z * 0.83;
        float tone = vnoise(vec2(hc * 0.9, P.y * 0.5));
        float grime = smoothstep(0.56, 0.95, vnoise(vec2((P.x - P.z) * 6.0, P.y * 0.25)));
        float run = smoothstep(0.58, 0.92, vnoise(vec2(hc * 5.5, P.y * 0.14) + 3.0));
        float chipN = vnoise(vec2(hc * 7.5, P.y * 6.0));
        float chip = smoothstep(0.86, 0.95, chipN)
                   * smoothstep(0.35, 0.90, vnoise(vec2(hc * 1.4, P.y * 1.2) + 21.0));
        float rustHalo = smoothstep(0.78, 0.88, chipN)
                       * (1.0 - smoothstep(0.86, 0.93, chipN));
        s.albedo *= 0.90 + 0.16 * tone;
        s.albedo = mix(s.albedo, s.albedo * 1.10 + vec3(0.010),
                       smoothstep(0.50, 0.92, tone) * 0.28);
        s.albedo = mix(s.albedo, s.albedo * 0.76, grime * 0.40);
        s.albedo = mix(s.albedo, s.albedo * 0.72 + vec3(0.008, 0.006, 0.004),
                       run * 0.30);
        s.albedo = mix(s.albedo, vec3(0.150, 0.072, 0.032), rustHalo * 0.50);
        s.albedo = mix(s.albedo, vec3(0.070, 0.060, 0.052), chip);
        s.rough = mix(0.34, 0.62, grime * 0.5 + 0.15 * tone)
                + 0.42 * chip + 0.16 * rustHalo;
        s.metal = chip * 0.55;
        s.f0 = mix(vec3(0.04), vec3(0.24, 0.13, 0.06), chip * 0.6);
        s.height = 0.0008 * (tone - 0.5) - 0.0010 * chip
                 + 0.0004 * (chipN - 0.5);
    } else if (m == kMatPoleConcrete) {
        // Spun reinforced-concrete pole: pale cement skin, centrifugal casting
        // seams, rain streaks, lime bloom, pores and moss at the foot.
        float hc = P.x + P.z * 0.73;
        float tone = vnoise(vec2(hc * 0.55, P.y * 0.16));
        float wash = vnoise(vec2(hc * 2.10, P.y * 0.035));
        float drip = vnoise(vec2(hc * 3.7, P.y * 0.10 + 5.0));
        float gFine = octaveRes(foot, 70.0);
        float fine = gFine > 0.02 ? vnoise(vec2(hc * 70.0, P.y * 70.0)) : 0.5;
        s.albedo *= 0.62 + 0.56 * tone;
        s.albedo = mix(s.albedo, s.albedo * 1.24 + vec3(0.032, 0.030, 0.024),
                       smoothstep(0.50, 0.94, wash) * 0.50);
        float streak = smoothstep(0.38, 0.80, drip)
                     * (0.35 + 0.65 * smoothstep(0.15, 2.4, P.y));
        s.albedo = mix(s.albedo, vec3(0.136, 0.130, 0.118) * (0.7 + 0.5 * wash),
                       streak * 0.70);
        // Coarse pour-to-pour patches of older, darker cement.
        float patchN = vnoise(vec2(hc * 0.85 + 4.0, P.y * 0.08));
        float patchM = smoothstep(0.58, 0.86, patchN);
        s.albedo = mix(s.albedo, s.albedo * 0.78, patchM * 0.45);
        // Centrifugal casting seams every 0.8 m: dark rings, never a height
        // step that would catch the low sun.
        float seam = abs(fract(P.y * 1.25) - 0.5) * 2.0;
        float seamLine = 1.0 - smoothstep(0.02, 0.07, seam);
        s.albedo *= 1.0 - 0.30 * seamLine * (0.4 + 0.6 * smoothstep(0.3, 0.8, wash));
        if (gFine > 0.02) {
            float pores = smoothstep(0.70, 0.90, fine);
            s.albedo *= mix(1.0, 0.74 + 0.50 * fine, gFine);
            s.albedo *= 1.0 - 0.24 * pores * gFine;
        }
        // Pale lime efflorescence blooms below the bands and the joint.
        float bloom = smoothstep(0.60, 0.92, vnoise(vec2(hc * 1.9, P.y * 0.42) + 13.0));
        s.albedo = mix(s.albedo, vec3(0.560, 0.540, 0.500),
                       bloom * 0.42);
        // Road grime, moss and a few hairline cracks at the foot.
        float baseGrime = 1.0 - smoothstep(0.10, 1.55, P.y);
        s.albedo = mix(s.albedo, vec3(0.115, 0.108, 0.090),
                       baseGrime * 0.62);
        float moss = smoothstep(0.55, 0.90, vnoise(vec2(hc * 3.1, P.y * 1.1) + 7.0))
                   * baseGrime;
        s.albedo = mix(s.albedo, vec3(0.070, 0.092, 0.048), moss * 0.46);
        float crackN = abs(vnoise(vec2(hc * 1.7, P.y * 0.55)) - 0.5);
        float crack = (1.0 - smoothstep(0.0, 0.006, crackN))
                    * smoothstep(0.55, 0.80, vnoise(vec2(hc * 0.8, P.y * 0.25) + 23.0));
        s.albedo *= 1.0 - 0.50 * crack;
        s.height = 0.0045 * (tone - 0.5) + 0.0028 * (wash - 0.5)
                 + 0.0030 * (fine - 0.5) * gFine - 0.0035 * seamLine
                 + 0.0060 * crack;
        s.rough = 0.84 - 0.05 * wash + 0.06 * moss;
    } else if (m == kMatPoleWood) {
        // Creosoted timber pole: long fibrous grain, sun-silvered ridges, deep
        // drying checks and moss creeping up from the damp foot.
        float hc = P.x + P.z * 1.37;
        float warp = vnoise(vec2(hc * 1.2, P.y * 0.35));
        float grain = vnoise(vec2(hc * 8.5 + warp * 2.0, P.y * 0.22));
        float gFine = octaveRes(foot, 40.0);
        float fine = gFine > 0.02 ? vnoise(vec2(hc * 40.0 + warp, P.y * 1.1)) : 0.5;
        float checkN = vnoise(vec2(hc * 5.2 + warp, P.y * 0.16));
        float checkMask = smoothstep(0.55, 0.88,
                                     vnoise(vec2(hc * 0.42, P.y * 0.20) + 17.0));
        float check = (1.0 - smoothstep(0.0, 0.10, abs(checkN - 0.5))) * checkMask;
        s.albedo *= 0.68 + 0.52 * grain + 0.22 * (fine - 0.5) * gFine;
        s.albedo *= mix(0.80, 1.0, smoothstep(0.0, 1.4, P.y));
        float weather = smoothstep(0.42, 0.90,
                                   vnoise(vec2(hc * 2.2, P.y * 0.42) + 9.0));
        s.albedo = mix(s.albedo, vec3(0.380, 0.348, 0.300), weather * 0.45);
        s.albedo *= 1.0 - 0.82 * check;
        float moss = smoothstep(0.55, 0.90, vnoise(vec2(hc * 2.6, P.y * 0.9) + 41.0))
                   * (1.0 - smoothstep(0.2, 1.2, P.y));
        s.albedo = mix(s.albedo, vec3(0.060, 0.085, 0.042), moss * 0.52);
        s.height = 0.0030 * (grain - 0.5) + 0.0012 * (fine - 0.5) * gFine
                 - 0.0080 * check;
        s.rough = 0.90;
    } else if (m == kMatWall) {
        // Painted render / weatherboard: fine horizontal shadow lines, mottled
        // tone, rain streaks, and splash-back grime at the base only.
        float board = abs(fract(P.y * 5.5) - 0.5) * 2.0;
        float boardLine = smoothstep(0.10, 0.34, board);
        float boardTone = hash21(vec2(floor(P.y * 5.5), 3.7));
        float mott = vnoise(vec2((P.x + P.z) * 1.7, P.y * 0.8));
        float rain = vnoise(vec2((P.x - P.z) * 4.2, P.y * 0.30));
        float streak = smoothstep(0.55, 0.95, rain) * smoothstep(0.2, 3.0, P.y);
        float chipN = vnoise(vec2((P.x + P.z) * 6.5, P.y * 2.3) + 3.0);
        float chip = smoothstep(0.80, 0.93, chipN)
                   * smoothstep(0.25, 0.85, vnoise(P.xz * 1.1 + P.y * 0.5 + 9.0));
        s.albedo *= 0.86 + 0.11 * mott + 0.10 * (boardTone - 0.5);
        s.albedo *= mix(0.84, 1.0, boardLine);
        s.albedo = mix(s.albedo, s.albedo * 0.72, streak * 0.45);
        s.albedo = mix(s.albedo, s.albedo * 0.45 + vec3(0.10, 0.09, 0.075),
                       chip * 0.62);
        s.albedo = mix(s.albedo, s.albedo * 0.66 + vec3(0.022, 0.017, 0.012),
                       (1.0 - smoothstep(0.15, 0.95, P.y)) * 0.60);
        s.height = 0.0022 * (boardLine - 0.8) + 0.0007 * (mott - 0.5)
                 - 0.0012 * chip;
        s.rough = 0.86 + 0.08 * chip;
    } else if (m == kMatRoof) {
        // Interlocking clay or slate tiles: courses across the slope and a
        // per-tile tone; a little moss gathers in the lower courses.
        float course = abs(fract(P.z * 3.1) - 0.5) * 2.0;
        float courseShade = smoothstep(0.10, 0.55, course);
        float tile = vnoise(vec2(P.x * 2.7, P.z * 3.1));
        float tileTone = hash21(vec2(floor(P.x * 2.7), floor(P.z * 3.1)));
        float colN = vnoise(vec2(P.x * 13.0, P.z * 3.1));
        float gTile = octaveRes(foot, 13.0);
        s.albedo *= 0.78 + 0.26 * tile + 0.16 * (tileTone - 0.5)
                  + 0.14 * (colN - 0.5) * gTile;
        s.albedo *= 0.94 + 0.10 * vnoise(vec2(P.x * 1.4, P.z * 4.5));
        s.albedo *= mix(0.66, 1.10, courseShade);
        float moss = smoothstep(0.55, 0.9, vnoise(P.xz * 0.9 + 7.0))
                   * (1.0 - smoothstep(0.35, 0.75, courseShade));
        s.albedo = mix(s.albedo, vec3(0.075, 0.090, 0.055), moss * 0.35);
        float lichen = smoothstep(0.64, 0.92, vnoise(P.xz * 2.8 + 11.0));
        s.albedo = mix(s.albedo, vec3(0.300, 0.310, 0.240), lichen * 0.20);
        s.height = 0.006 * (courseShade - 0.8) + 0.0015 * (tile - 0.5);
        s.rough = 0.78 + 0.08 * moss;
    } else if (m == kMatGlass) {
        // Dark glazing: the sky and the street reflect off it via the env map;
        // a little grime and dust on the panes breaks the mirror finish.
        float dirt = smoothstep(0.45, 0.95, vnoise(vec2((P.x + P.z) * 4.5, P.y * 1.6) + 7.0));
        s.albedo = mix(vec3(0.020, 0.026, 0.034), vec3(0.068, 0.062, 0.050),
                       dirt * 0.35);
        s.rough = 0.05 + 0.25 * dirt;
        s.f0 = vec3(0.06);
        s.height = 0.0004 * (dirt - 0.5);
    } else if (m == kMatKerb) {
        float agg = vnoise(vec2(P.x * 41.0, P.z * 9.0));
        float cement = vnoise(vec2(P.x * 3.1, P.z * 0.85));
        float weather = vnoise(vec2(P.z * 0.6, P.y * 3.0));
        s.albedo *= 0.82 + 0.26 * cement + 0.12 * (weather - 0.5);
        // Cast kerb sections meet at a joint every 1.25 m. The joint is a
        // dark seam only; no height step, so its edge cannot catch the sky.
        float kseg = abs(fract(P.z * 0.8) - 0.5) * 2.0;
        float kjoint = 1.0 - smoothstep(0.02, 0.08, kseg);
        s.albedo *= 1.0 - 0.50 * kjoint;
        float gKerb = octaveRes(foot, 41.0);
        if (gKerb > 0.02) {
            float stones = smoothstep(0.62, 0.86, agg);
            s.albedo = mix(s.albedo, s.albedo * 1.70 + vec3(0.020),
                           stones * gKerb * 0.70);
        }
        s.height = 0.0026 * (cement - 0.5)
                 + 0.0011 * (smoothstep(0.62, 0.86, agg) - 0.3) * gKerb;
        float gz = 1.0 - clamp(P.y / 0.16, 0.0, 1.0);
        s.albedo = mix(s.albedo, vec3(0.115, 0.100, 0.080),
                       smoothstep(0.35, 1.0, gz) * 0.62);
        float wet = 0.36 * smoothstep(0.55, 0.95, gz);
        s.albedo *= mix(1.0, 0.58, wet);
        s.rough = mix(0.86, 0.14, wet);
        s.f0 = mix(vec3(0.04), vec3(0.020), wet);
    } else if (m == kMatPaving) {
        // Concrete slab footway: joint grid, mottled cement, moss in the joints.
        // The joints are dark, narrow seams with no height step, so the slab
        // edges stay dark instead of catching the low sun as bright lines.
        float jx = abs(fract(P.x * 1.15 + 0.5) - 0.5) * 2.0;
        float jz = abs(fract(P.z * 0.85) - 0.5) * 2.0;
        float joint = min(jx, jz);
        float jointLine = 1.0 - smoothstep(0.0, 0.055, joint);
        float tone = vnoise(P.xz * 0.8 + 4.0);
        float stain = vnoise(P.xz * 2.4 + 9.0);
        float gAgg = octaveRes(foot, 38.0);
        float agg = gAgg > 0.02 ? vnoise(P.xz * 38.0) : 0.5;
        s.albedo *= 0.80 + 0.26 * tone + 0.12 * (stain - 0.5);
        s.albedo = mix(s.albedo, s.albedo * 1.06 + 0.015, (agg - 0.5) * 0.6 * gAgg);
        s.albedo = mix(s.albedo, vec3(0.040, 0.048, 0.030), jointLine * 0.75);
        s.albedo = mix(s.albedo, s.albedo * 0.72 + vec3(0.012, 0.010, 0.008),
                       smoothstep(0.60, 0.95, stain) * 0.45);
        s.height = 0.0035 * (tone - 0.5);
        s.rough = 0.88;
    } else if (m == kMatLeaf) {
        // Foliage: each leaf card already carries its own tint and a crown-
        // blended normal from the vertex stage. The shader adds structure
        // below the card scale: clumps of leaf, dark pockets between clusters,
        // and a speckle of lighter sunlit tips, so a canopy built from
        // separate cards still reads as one rough leafy surface at distance.
        float big = vnoise(P.xz * 0.85 + vec2(P.y * 0.50, 3.1));
        float mid = vnoise(P.xz * 3.4 + vec2(P.y * 2.1, 7.3));
        float fine = vnoise(P.xz * 11.0 + P.y * 5.6 + 1.7);
        float gMid = octaveRes(foot, 3.4);
        float gFine = octaveRes(foot, 11.0);
        s.albedo *= 0.76 + 0.36 * big + 0.26 * (mid - 0.5) * gMid;
        float gap = smoothstep(0.30, 0.72, mid);
        s.albedo *= mix(0.66, 1.12, gap);
        s.albedo *= mix(1.0, 0.76 + 0.52 * fine, gFine);
        s.albedo = mix(s.albedo, s.albedo * 1.34 + vec3(0.020, 0.022, 0.004),
                       smoothstep(0.66, 0.95, fine) * 0.42 * gFine);
        // Waxy leaves keep a faint gloss; the shaded core stays matte.
        s.height = 0.014 * (mid - 0.5) * gMid + 0.005 * (fine - 0.5) * gFine;
        s.rough = mix(0.62, 0.84, 1.0 - gap) + 0.08 * fine;
    } else if (m == kMatCable) {
        // Rubber/PVC sheath: dark dielectric with dust and weather bloom.
        float wear = vnoise(vec2((P.x + P.z) * 12.0, P.y * 2.0));
        float dust = smoothstep(0.50, 0.90,
                                vnoise(vec2((P.x - P.z) * 3.0, P.y * 0.7) + 5.0));
        s.albedo *= 0.82 + 0.28 * wear;
        s.albedo = mix(s.albedo, s.albedo * 1.55 + vec3(0.020, 0.019, 0.017),
                       dust * 0.40);
        s.rough = mix(0.58, 0.78, dust);
        s.f0 = vec3(0.038);
        s.height = 0.0005 * (wear - 0.5);
    } else if (m == kMatCeramic) {
        // Glazed electrical porcelain: a clear glaze over a pale body. Dust
        // and iron stain gather in the shed grooves, and a few pinholes break
        // the gloss.
        float glaze = vnoise(P.xz * 18.0 + P.y * 9.0);
        float dust = smoothstep(0.50, 0.94,
                                vnoise(P.xz * 2.7 + P.y * 2.2 + 3.0));
        float stain = smoothstep(0.55, 0.94,
                                 vnoise(P.xz * 4.2 + P.y * 3.4 + 11.0));
        float gPin = octaveRes(foot, 47.0);
        float pin = smoothstep(0.80, 0.94, vnoise(P.xz * 47.0 + P.y * 23.0)) * gPin;
        s.albedo *= 0.92 + 0.12 * glaze;
        s.albedo = mix(s.albedo, s.albedo * vec3(0.80, 0.72, 0.58), dust * 0.36);
        s.albedo = mix(s.albedo, s.albedo * vec3(0.66, 0.62, 0.55), stain * 0.32);
        s.albedo *= 1.0 - 0.25 * pin;
        s.height = 0.0004 * (glaze - 0.5) - 0.0005 * pin;
        s.rough = 0.10 + 0.24 * dust + 0.10 * stain;
        s.f0 = vec3(0.050);
    } else if (m == kMatMetal) {
        // Die-cast and fabricated steel hardware: a dull oxide film over the
        // metal, brushed streaks, dark grime and rust where the plating failed.
        float brush = vnoise(vec2((P.x + P.z) * 9.0, P.y * 1.1));
        float tone = vnoise(vec2((P.x + P.z) * 1.6, P.y * 0.7));
        float grime = smoothstep(0.50, 0.92,
                                 vnoise(vec2((P.x - P.z) * 4.4, P.y * 0.6) + 5.0));
        float rustN = vnoise(vec2((P.x + P.z) * 3.4, P.y * 1.3) + 9.0);
        float low = 1.0 - smoothstep(0.25, 2.4, P.y);
        float rust = smoothstep(0.58, 0.90, rustN * (0.72 + 0.28 * low) + 0.10 * low)
                   * (0.35 + 0.65 * low);
        s.albedo *= 0.86 + 0.24 * brush + 0.14 * (tone - 0.5);
        s.albedo = mix(s.albedo, s.albedo * 0.60, grime * 0.45);
        s.albedo = mix(s.albedo, vec3(0.150, 0.072, 0.035), rust * 0.70);
        float coat = clamp(rust * 0.9 + grime * 0.18, 0.0, 1.0);
        s.metal = mix(0.92, 0.05, coat);
        s.f0 = mix(s.albedo, vec3(0.05), coat);
        s.rough = mix(0.42, 0.78, coat) + 0.08 * (brush - 0.5);
        s.height = 0.0006 * (brush - 0.5) + 0.0009 * rust;
    } else if (m == kMatSteel) {
        float streak = vnoise(vec2((P.x + P.z * 0.35) * 1.60, P.y * 0.22));
        float gSpangle = octaveRes(foot, 26.0);
        float spangle = gSpangle > 0.02
                            ? vnoise(vec2((P.x + P.z) * 26.0, P.y * 3.0)) : 0.5;
        s.albedo *= 0.80 + 0.30 * streak + 0.20 * spangle * gSpangle;
        s.albedo = mix(s.albedo, s.albedo * 1.24 + vec3(0.028, 0.029, 0.029),
                       smoothstep(0.55, 1.0, streak) * 0.55);

        // White zinc oxide blooms on old galvanising, and the water runs that
        // carry it down the surface.
        float zincN = vnoise(vec2((P.x - P.z) * 3.1, P.y * 0.55) + 31.0);
        float zinc = smoothstep(0.64, 0.94, zincN)
                   * (0.55 + 0.45 * smoothstep(0.35, 0.90, streak));
        s.albedo = mix(s.albedo, vec3(0.400, 0.412, 0.405), zinc * 0.42);

        // Creosote/rust is a dielectric coating: keep it out of the metal F0
        // and raise its roughness so it does not mirror like bare zinc.
        float rustN = vnoise(vec2((P.x + P.z) * 2.60, P.y * 0.90));
        float rust = (1.0 - smoothstep(0.25, 1.80, P.y)) * smoothstep(0.42, 0.86, rustN);
        s.albedo = mix(s.albedo, vec3(0.135, 0.060, 0.030), rust * 0.70);
        // Weathered galvanising is mostly dull oxide, not a mirror: keeping
        // the metal share low lets the grey zinc albedo show in sky-lit shade.
        float coat = clamp(rust * 0.75 + zinc * 0.30, 0.0, 1.0);
        s.metal = mix(0.36, 0.0, coat);
        s.f0 = mix(s.albedo, vec3(0.05), coat);
        s.rough = mix(0.60, 0.90, rust)
                + 0.10 * (1.0 - smoothstep(0.25, 0.85, streak))
                + 0.22 * zinc * (1.0 - rust);
        s.height = 0.0008 * (streak - 0.5) + 0.0007 * (spangle - 0.5) * gSpangle
                 + 0.0006 * (zinc - 0.5);
    } else if (m == kMatConcrete) {
        // Spun concrete, not the soot-blackened, spalled thing this used to
        // be: a pale grey shaft with a broad tone difference between pours, a
        // faint vertical rain wash, fine aggregate up close, the horizontal
        // line where the form was struck, and road grime only in the bottom
        // metre.
        float wash = vnoise(vec2((P.x + P.z * 0.45) * 1.60, P.y * 0.045));
        float tone = vnoise(vec2((P.x + P.z * 0.45) * 0.30, P.y * 0.020));
        s.albedo *= 0.90 + 0.16 * tone;
        s.albedo *= 0.95 + 0.10 * wash;

        float gAgg = octaveRes(foot, 55.0);
        float agg = gAgg > 0.02 ? vnoise(vec2((P.x + P.z) * 55.0, P.y * 55.0)) : 0.5;
        if (gAgg > 0.02)
            s.albedo *= mix(1.0, 0.88 + 0.26 * agg, gAgg);

        float form = abs(fract(P.y * 3.05) - 0.5) * 2.0;
        s.albedo *= mix(0.985, 1.015, smoothstep(0.02, 0.30, form));

        s.albedo = mix(s.albedo, s.albedo * 0.64 + vec3(0.014, 0.011, 0.007),
                       (1.0 - smoothstep(0.18, 1.60, P.y)) * 0.55);
        // Cast-in form ridges faintly proud of the surface, plus the fine
        // pitting of the aggregate showing through the cement skin.
        s.height = 0.0022 * (wash - 0.5)
                 + 0.0016 * (form - 0.5)
                 + 0.0020 * (agg - 0.5) * gAgg;
        s.rough = 0.84 - 0.06 * wash;
    } else if (m == kMatGlow) {
        // Lamps and lit windows show at dusk; in full afternoon sun they are
        // all but washed out, so the emission follows the daylight weight.
        s.albedo *= 0.9;
        s.emission = vColor * mix(3.2, 0.22, dayW);
        s.rough = 0.35;
    }
    return s;
}

// ------------------------------------------------------------------ lighting
void main() {
    float m = vMat;

    if (m == kMatShadow) {
        fragColor = vec4(0.0, 0.0, 0.0, vAlpha);
        return;
    }

    vec3 N = normalize(vNormal);
    vec3 toEye = uEyePos - vWorld;
    float dist = length(toEye);
    vec3 V = toEye / max(dist, 1e-4);
    // Double-sided thin geometry (wires, leaves, roof planes): face the eye.
    if (dot(N, V) < 0.0) N = -N;

    vec3 L = normalize(uSunDir);
    vec3 P = vWorld;
    // Daylight weight from the live sun elevation: 1 in the afternoon, 0 once
    // the sun is near the horizon.
    float sunElev = L.y;
    float dayW = smoothstep(0.06, 0.30, sunElev);
    // Lamps and lit windows fade out quickly once the sun is properly up.
    float glowDim = smoothstep(0.03, 0.18, sunElev);
    // Screen-space derivatives are taken here, in uniform control flow, before
    // any material branch or early return below.
    vec3 dPosX = dFdx(P);
    vec3 dPosY = dFdy(P);
    float foot = fwidth(P.x) + fwidth(P.z) + 0.0015;

    Surface s = makeSurface(m, P, foot, glowDim);
    // Relief fades out once a pixel covers more than a few centimetres, so
    // distant surfaces stay smooth instead of boiling with shimmer.
    float reliefLod = 1.0 - smoothstep(0.008, 0.10, foot);
    float reliefH = s.height * reliefLod;
    float reliefDx = dFdx(reliefH);
    float reliefDy = dFdy(reliefH);
    if (reliefH != 0.0 && reliefLod > 0.0)
        N = bumpNormal(N, dPosX, dPosY, reliefDx, reliefDy);
    vec3 albedo = s.albedo;
    float rough = clamp(s.rough, 0.03, 1.0);
    float metal = clamp(s.metal, 0.0, 1.0);
    vec3 f0 = s.f0;

    float NoV = clamp(dot(N, V), 1e-4, 1.0);
    float NoL = max(dot(N, L), 0.0);

    float shadow = shadowFactor(P, N, NoL, dist);

    // Direct sun follows the live sun: a warm yellow-white afternoon sun, a
    // deep orange low sun through the horizon haze, and none once it has set.
    vec3 daySunT = vec3(1.00, 0.92, 0.72);
    vec3 setSunT = vec3(1.00, 0.46, 0.19);
    vec3 sunT = mix(setSunT, daySunT, dayW);
    float sunVis = smoothstep(-0.020, 0.050, sunElev);
    vec3 sunIrr = sunT * mix(3.30, 5.20, dayW) * sunVis;

    // ---- GGX specular ----
    vec3 H = normalize(L + V);
    float NoH = max(dot(N, H), 0.0);
    float VoH = max(dot(V, H), 0.0);
    float alpha = rough * rough;
    float a2 = alpha * alpha;
    float dd = NoH * NoH * (a2 - 1.0) + 1.0;
    float D = a2 / (PI * dd * dd);
    float k = alpha * 0.5;                   // Smith-Schlick, correct k
    float G = 0.25 / ((NoV * (1.0 - k) + k) * (NoL * (1.0 - k) + k));
    vec3 F = f0 + (1.0 - f0) * pow(1.0 - VoH, 5.0);
    vec3 specSun = D * G * F / (4.0 * NoV) * NoL * sunIrr * shadow;

    // ---- diffuse ----
    vec3 kd = (1.0 - F) * (1.0 - metal);
    vec3 diffuse = kd * albedo / PI * NoL * sunIrr * shadow;

    // ---- ambient from the scene's own sky cubemap ----
    // High mip = cosine-convolved irradiance. The lower hemisphere gets a
    // ground bounce tint so undersides do not go flat black.
    vec3 skyAmb = skyAt(N, max(uEnvMaxLod - 2.0, 0.0));
    vec3 groundAmb = skyAt(normalize(vec3(N.x, -0.35, N.z)),
                                max(uEnvMaxLod - 2.0, 0.0)) * vec3(0.20, 0.22, 0.24);
    // A low dusk sun leaves a lot of sky light; without a stronger ambient
    // fill every wall that faces away from the sun collapsed to black as soon
    // as the camera turned down the side street.
    // The afternoon sky is brighter than dusk, so the ambient gain comes down
    // while the sun is up; after sunset a larger share of the light is sky
    // fill, which keeps the orange afterglow from going to black.
    float lowBoost = 1.0 - smoothstep(0.0, 0.16, sunElev);
    float ambGain = mix(1.95, 0.62, dayW) * (1.0 + 1.05 * lowBoost);
    vec3 ambient = mix(groundAmb, skyAmb, 0.5 + 0.5 * N.y) * ambGain;
    ambient = mix(ambient, ambient * vec3(0.90, 1.00, 1.16), mix(0.45, 0.03, dayW));
    ambient *= mix(1.0, 0.62 + 0.38 * shadow, 0.35); // shadowed areas see less sky
    // Pull some of the saturated blue out of the sky fill in daylight: the
    // sky light is blue, but concrete, timber and paint still read neutral.
    ambient = mix(ambient, vec3(dot(ambient, vec3(0.2126, 0.7152, 0.0722))),
                  0.28 * dayW);

    // The sunlit ground throws warm bounce back onto walls, poles and eaves,
    // and the bright horizon fills the sun-facing sides with the sky's hue.
    float skyView = 0.5 + 0.5 * N.y;
    vec3 groundBounce = sunT * 0.22 * (1.0 - skyView) * sunVis
                        * exp(-max(P.y, 0.0) * 0.20);
    float sunSide = max(dot(normalize(vec3(N.x, 0.22, N.z)), L), 0.0);
    vec3 horizonGlow = sunT * 0.16 * sunSide * (0.35 + 0.35 * (1.0 - skyView)) * sunVis;
    ambient += groundBounce + horizonGlow;

    // ---- sky reflection (roughness-matched) ----
    vec3 Nr = N;
    float wet = 0.0;
    if (m == kMatRoad)
        wet = clamp((0.92 - rough) / 0.87, 0.0, 1.0);
    else if (m == kMatKerb)
        wet = clamp((0.86 - rough) / 0.76, 0.0, 1.0);
    else
        wet = 0.0;

    if (wet > 0.01) {
        // Small ripples in standing water; their amplitude is only enough to
        // break up the reflection, not to invent a normal map.
        float r1 = sin(P.x * 5.1 + P.z * 1.7 + uTime * 0.45);
        float r2 = sin(P.x * 2.3 - P.z * 6.2 + uTime * 0.31);
        Nr = normalize(N + vec3(r1, 0.0, r2) * 0.045 * wet);
    }
    vec3 R = reflect(-V, Nr);
    R.y = abs(R.y);
    vec3 reflCol = skyAt(R, clamp(rough * uEnvMaxLod, 0.0, uEnvMaxLod));
    // The blurred cube averages the sun's aureole into the horizon band, which
    // turned every grazing reflection into a white sheet. Clamping keeps the
    // hue of the horizon without letting that averaged disc blow it out.
    reflCol = min(reflCol, vec3(2.1));
    // Roughness-aware Fresnel for the environment lobe. The plain Schlick term
    // goes to 1 at grazing angles on every surface, so a rough asphalt or a
    // plaster wall picked up a full mirror of the bright horizon and washed out
    // to white in the distance. A rough surface scatters that grazing energy
    // instead of reflecting it, which is what the (1 - rough) cap models.
    // (1 - rough)^3, not (1 - rough): only a genuinely smooth surface keeps
    // its grazing reflection. With the linear cap a rough plaster wall still
    // mirrored a quarter of the bright horizon and read as a lit panel.
    vec3 envF = f0 + max(vec3(pow(1.0 - rough, 3.0)) - f0, vec3(0.0))
                        * pow(1.0 - NoV, 5.0);
    if (wet > 0.01)
        envF = mix(envF, vec3(0.020 + 0.98 * pow(1.0 - NoV, 5.0)), wet);
    vec3 specEnv = reflCol * envF * mix(1.0, 0.62, wet);
    if (m == kMatRoad) {
        // Dry asphalt stays matte; standing water picks up the sky properly.
        specEnv *= mix(0.45, 1.0, wet);
        specSun *= 0.25;
    }

    vec3 col = diffuse + specSun + specEnv + s.emission;
    if (m == kMatLeaf) {
        // Thin blades glow when the low sun is behind them, shifting toward a
        // yellower green as light passes through the leaf.
        float back = pow(clamp(dot(V, -L), 0.0, 1.0), 2.4);
        col += albedo * sunT * vec3(1.10, 1.06, 0.62) * sunIrr * back
             * (0.30 + 0.26 * shadow) * sunVis;
    }
    col += ambient * albedo * (1.0 - metal) * (0.55 + 0.45 * NoV);

    // Metal reflections also carry the sky, tinted by albedo.
    if (metal > 0.01) {
        col += reflCol * albedo * (0.35 + 0.65 * envF) * metal * 0.65;
    }

    // ---- ambient occlusion from contact with the ground ----
    float groundAO = mix(0.55, 1.0, smoothstep(0.0, 1.4, P.y));
    if (m == kMatGround || m == kMatRoad || m == kMatKerb) groundAO = 1.0;
    col *= groundAO;

    // ---- aerial perspective ----
    // Distant geometry dissolves into the sky colour in its own azimuth, with
    // the same warm transmittance the atmosphere uses. Height falloff keeps
    // the near road crisp while the far poles fade into the sunset.
    float hFall = exp(-max(P.y, 0.0) * 0.075);
    float fog = 1.0 - exp(-dist * 0.0016 * hFall);
    fog += 0.05 * (1.0 - exp(-dist * 0.012));
    vec3 hazeDir = normalize(vec3(-V.x, 0.020, -V.z));
    vec3 hazeCol = skyAt(hazeDir, max(uEnvMaxLod - 3.0, 0.0));
    col = mix(col, hazeCol, clamp(fog * mix(0.72, 0.50, dayW), 0.0, 0.78));

    // Slight silhouette fill from the sky behind the corridor.
    float silh = clamp(1.0 - dot(albedo, vec3(0.333)) * 2.6, 0.0, 1.0);
    col = mix(col, mix(vec3(0.10, 0.13, 0.18), vec3(0.20, 0.25, 0.32), dayW),
              silh * mix(0.10, 0.06, dayW));

    col = min(finite3(col), vec3(4.0));
    if (uHdrOut > 0.5) {
        fragColor = vec4(max(col, vec3(0.0)), 1.0 * vAlpha);
        return;
    }

    col = clamp(col, 0.0, 4.0);
    col = col / (col * 0.35 + vec3(0.72));
    col = pow(max(col, vec3(0.0)), vec3(1.0 / 2.2));
    fragColor = vec4(col, vAlpha);
}
