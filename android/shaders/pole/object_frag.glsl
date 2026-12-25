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
in highp float vMat;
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
const float kMatBark      = 18.0;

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
};

Surface makeSurface(float m, vec3 P, float foot) {
    Surface s;
    s.albedo = vColor;
    s.rough = 0.82;
    s.metal = 0.0;
    s.f0 = vec3(0.04);
    s.emission = vec3(0.0);

    if (m == kMatGround) {
        float n1 = vnoise(P.xz * 0.42);
        float n2 = vnoise(P.xz * 2.10);
        float gMid = octaveRes(foot, 4.0);
        float nMid = gMid > 0.02 ? vnoise(P.xz * 4.0 + 3.0) : 0.5;
        float n0 = vnoise(P.xz * 0.135 + 3.7);
        float g3 = octaveRes(foot, 7.5);
        float n3 = g3 > 0.02 ? vnoise(P.xz * 7.5) : 0.5;

        s.albedo *= 0.46 + 0.32 * n0 + 0.44 * n1 + 0.38 * n2
                  + 0.22 * nMid * gMid + 0.22 * n3 * g3;
        s.albedo = mix(s.albedo, vec3(0.150, 0.155, 0.082),
                       smoothstep(0.48, 0.95, n1) * 0.55);
        s.albedo *= vec3(0.66, 0.60, 0.53);

        float nr = (abs(P.x - uRoadX) - 3.6) / 1.5;
        float nearRoad = exp(-nr * nr);
        s.albedo = mix(s.albedo, s.albedo * 1.22 + vec3(0.020, 0.016, 0.010),
                       nearRoad * 0.55);
        s.rough = 0.96;
    } else if (m == kMatRoad) {
        float rx = P.x - uRoadX;
        float n = vnoise(P.xz * 1.30);
        s.albedo *= 0.66 + 0.62 * n;

        float gLong = octaveRes(foot, 2.6);
        float nLong = gLong > 0.02
                          ? vnoise(vec2(P.x * 2.6, P.z * 0.16 + 5.0)) : 0.5;
        s.albedo *= mix(1.0, 0.70 + 0.60 * nLong, gLong);

        float jf = fract(P.z * 0.238) / 0.06;
        float joint = 1.0 - 0.16 * exp(-jf * jf);
        s.albedo *= joint;

        float wr = (abs(rx) - 1.05) / 0.44;
        float wh = (abs(rx) - 1.05) / 0.95;
        float wp = exp(-wr * wr);
        float wpHalo = exp(-wh * wh);
        s.albedo = mix(s.albedo, s.albedo * 1.42 + vec3(0.010), wp * 0.62);
        s.albedo = mix(s.albedo, s.albedo * 1.12, wpHalo * 0.20);

        float gRoad = octaveRes(foot, 11.0);
        if (gRoad > 0.02)
            s.albedo += (vnoise(P.xz * 11.0) - 0.5) * 0.20 * gRoad;

        float rxc = rx / 0.55;
        s.albedo *= 1.0 - 0.18 * exp(-rxc * rxc);

        // Damp patches and standing water. Water darkens the substrate and
        // drops the roughness; it is not a separate additive sheen.
        float damp = smoothstep(0.52, 0.86, vnoise(P.xz * 0.30 + 11.0));
        damp = clamp(damp * 0.62 + wpHalo * 0.44, 0.0, 1.0);
        float dr = (abs(rx) - 2.45) / 0.38;
        damp = clamp(damp + 0.55 * exp(-dr * dr), 0.0, 1.0);
        s.albedo *= mix(1.0, 0.46, damp);
        s.rough = mix(0.92, 0.055, damp);
        s.f0 = mix(vec3(0.04), vec3(0.020), damp);   // wet = water interface
    } else if (m == kMatLine) {
        float wear = octaveRes(foot, 6.0);
        float wearN = wear > 0.02 ? vnoise(P.xz * 6.0) : 0.5;
        s.albedo *= 0.78 + 0.34 * wearN * wear;
        s.rough = 0.72;
    } else if (m == kMatWood) {
        float along = P.y * 1.15 + (P.x + P.z) * 0.06;
        float g1 = vnoise(vec2((P.x + P.z) * 6.5, along));
        float gGrain = octaveRes(foot, 19.0);
        float g2 = gGrain > 0.02 ? vnoise(vec2((P.x + P.z) * 19.0, along * 2.6)) : 0.5;
        s.albedo *= 0.80 + 0.28 * g1 + 0.16 * g2 * gGrain;
        s.albedo *= mix(0.70, 1.0, smoothstep(0.0, 1.20, P.y));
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
        s.rough = 0.92 - 0.10 * moss;
    } else if (m == kMatWall) {
        float seam = abs(fract(P.y * 1.25) - 0.5) * 2.0;
        s.albedo *= mix(0.70, 1.10, smoothstep(0.06, 0.34, seam));
        s.albedo *= 0.88 + 0.24 * vnoise(vec2((P.x + P.z) * 2.2, P.y * 0.9));
        s.albedo *= 0.62;
        s.albedo *= mix(0.55, 1.0, smoothstep(0.0, 0.55, P.y));
        s.rough = 0.90;
    } else if (m == kMatRoof) {
        float course = abs(fract(P.z * 0.85) - 0.5) * 2.0;
        s.albedo *= mix(0.70, 1.12, smoothstep(0.12, 0.55, course));
        s.albedo *= 0.84 + 0.32 * vnoise(P.xz * 1.7);
        s.rough = 0.80;
    } else if (m == kMatGlass) {
        s.albedo *= 0.35;
        s.rough = 0.045;
        s.f0 = vec3(0.05);
    } else if (m == kMatKerb) {
        float agg = vnoise(vec2(P.x * 41.0, P.z * 9.0));
        float cement = vnoise(vec2(P.x * 3.1, P.z * 0.85));
        s.albedo *= 0.80 + 0.30 * cement;
        float gKerb = octaveRes(foot, 41.0);
        if (gKerb > 0.02) {
            float stones = smoothstep(0.62, 0.86, agg);
            s.albedo = mix(s.albedo, s.albedo * 1.85 + vec3(0.020),
                           stones * gKerb * 0.75);
        }
        float gz = 1.0 - clamp(P.y / 0.16, 0.0, 1.0);
        s.albedo = mix(s.albedo, vec3(0.115, 0.098, 0.078),
                       smoothstep(0.35, 1.0, gz) * 0.60);
        float wet = 0.40 * smoothstep(0.55, 0.95, gz);
        s.albedo *= mix(1.0, 0.55, wet);
        s.rough = mix(0.86, 0.10, wet);
        s.f0 = mix(vec3(0.04), vec3(0.020), wet);
    } else if (m == kMatLeaf) {
        float n = vnoise(P.xz * 0.85 + P.y * 0.35);
        s.albedo *= 0.72 + 0.46 * n;
        s.rough = 0.92;
    } else if (m == kMatCable) {
        // Rubber/PVC sheath: dark dielectric, fairly rough.
        s.rough = 0.68;
        s.f0 = vec3(0.035);
    } else if (m == kMatCeramic) {
        s.rough = 0.13;
        s.f0 = vec3(0.045);
    } else if (m == kMatMetal) {
        s.rough = 0.52;
        s.metal = 0.9;
        s.f0 = s.albedo;
    } else if (m == kMatSteel) {
        float streak = vnoise(vec2((P.x + P.z * 0.35) * 1.60, P.y * 0.22));
        float gSpangle = octaveRes(foot, 26.0);
        float spangle = gSpangle > 0.02
                            ? vnoise(vec2((P.x + P.z) * 26.0, P.y * 3.0)) : 0.5;
        s.albedo *= 0.80 + 0.30 * streak + 0.20 * spangle * gSpangle;
        s.albedo = mix(s.albedo, s.albedo * 1.24 + vec3(0.028, 0.029, 0.029),
                       smoothstep(0.55, 1.0, streak) * 0.55);

        // Creosote/rust is a dielectric coating: keep it out of the metal F0
        // and raise its roughness so it does not mirror like bare zinc.
        float rustN = vnoise(vec2((P.x + P.z) * 2.60, P.y * 0.90));
        float rust = (1.0 - smoothstep(0.25, 1.80, P.y)) * smoothstep(0.42, 0.86, rustN);
        s.albedo = mix(s.albedo, vec3(0.135, 0.060, 0.030), rust * 0.70);
        s.metal = mix(1.0, 0.0, rust * 0.75);
        s.f0 = mix(s.albedo, vec3(0.05), rust * 0.75);
        s.rough = mix(0.55, 0.88, rust) + 0.10 * (1.0 - smoothstep(0.25, 0.85, streak));
    } else if (m == kMatConcrete) {
        float streak = vnoise(vec2((P.x + P.z * 0.45) * 2.10, P.y * 0.10));
        float band = vnoise(vec2((P.x + P.z * 0.45) * 0.35, P.y * 0.045));
        s.albedo *= 0.62 + 0.52 * streak;
        s.albedo *= 0.80 + 0.34 * band;

        float board = abs(fract(P.y * 1.62) - 0.5) * 2.0;
        s.albedo *= mix(0.94, 1.05, smoothstep(0.04, 0.26, board));

        float gSpall = octaveRes(foot, 7.5);
        if (gSpall > 0.02) {
            float spall = smoothstep(0.70, 0.93,
                                     vnoise(vec2((P.x + P.z) * 7.5, P.y * 1.7)));
            s.albedo = mix(s.albedo, vec3(0.180, 0.172, 0.162), spall * 0.55 * gSpall);
        }

        s.albedo = mix(s.albedo, vec3(0.168, 0.158, 0.140),
                       (1.0 - smoothstep(0.10, 2.4, P.y)) * 0.42);
        s.albedo = mix(s.albedo, s.albedo * 0.82,
                       smoothstep(0.55, 0.95, streak) * 0.30);

        float board2 = abs(fract(P.y * 1.62 + band * 0.35) - 0.5) * 2.0;
        s.albedo *= mix(0.95, 1.04, smoothstep(0.04, 0.26, board2));
        s.rough = 0.88 - 0.10 * streak;
    } else if (m == kMatGlow) {
        s.albedo *= 0.9;
        s.emission = vColor * 5.0;
        s.rough = 0.35;
    }
    return s;
}

// ------------------------------------------------------------------ lighting
void main() {
    float m = vMat;

    if (m == kMatShadow) {
        fragColor = vec4(0.0, 0.0, 0.0, clamp(vAlpha, 0.0, 1.0));
        return;
    }

    float nLen = length(vNormal);
    vec3 N = nLen > 1e-5 ? vNormal / nLen : vec3(0.0, 1.0, 0.0);
    vec3 toEye = uEyePos - vWorld;
    float dist = length(toEye);
    vec3 V = toEye / max(dist, 1e-4);
    // Double-sided thin geometry (wires, leaves, roof planes): face the eye.
    if (dot(N, V) < 0.0) N = -N;

    vec3 L = normalize(uSunDir);
    vec3 P = vWorld;
    // Pixel footprint proxy for the screen-space derivative: ~0.0022 world units per metre of
    // distance at the port's output resolution, clamped to the octave cutoffs.
    float foot = clamp(dist * 0.0022, 0.0015, 1.5);

    Surface s = makeSurface(m, P, foot);
    vec3 albedo = s.albedo;
    float rough = clamp(s.rough, 0.03, 1.0);
    float metal = clamp(s.metal, 0.0, 1.0);
    vec3 f0 = s.f0;

    float NoV = clamp(dot(N, V), 1e-4, 1.0);
    float NoL = max(dot(N, L), 0.0);

    float shadow = shadowFactor(P, N, NoL, dist);

    // Sun irradiance: the same extinction the sky shader uses, evaluated for
    // the local surface normal's altitude. Warm at this sun elevation.
    vec3 sunT = vec3(1.0, 0.58, 0.30);       // dusk transmittance, matches sky
    vec3 sunIrr = sunT * 7.2;                // brighter direct pools

    // ---- GGX specular ----
    vec3 Hv = L + V;
    float hLen = length(Hv);
    vec3 H = hLen > 1e-5 ? Hv / hLen : L;
    float NoH = max(dot(N, H), 0.0);
    float VoH = max(dot(V, H), 0.0);
    float alpha = rough * rough;
    float a2 = alpha * alpha;
    float dd = NoH * NoH * (a2 - 1.0) + 1.0;
    float D = a2 / (PI * dd * dd);
    float k = alpha * 0.5;                   // Smith-Schlick, correct k
    float G = 0.25 / ((NoV * (1.0 - k) + k) * (NoL * (1.0 - k) + k));
    float omVoH = clamp(1.0 - VoH, 0.0, 1.0);
    vec3 F = f0 + (1.0 - f0) * pow(omVoH, 5.0);
    vec3 specSun = D * G * F / (4.0 * NoV) * NoL * sunIrr * shadow;

    // ---- diffuse ----
    vec3 kd = (1.0 - F) * (1.0 - metal);
    vec3 diffuse = kd * albedo / PI * NoL * sunIrr * shadow;

    // ---- ambient from the scene's own sky ----
    vec3 skyAmb = skyAt(N, max(uEnvMaxLod - 2.0, 6.0));
    vec3 groundAmb = skyAt(normalize(vec3(N.x, -0.35, N.z)),
                           max(uEnvMaxLod - 2.0, 6.0)) * vec3(0.30, 0.24, 0.18);
    vec3 ambient = mix(groundAmb, skyAmb, 0.5 + 0.5 * N.y) * 1.35;
    ambient = mix(ambient, ambient * vec3(1.22, 1.02, 0.78), 0.45);
    ambient *= mix(1.0, 0.62 + 0.38 * shadow, 0.35);
    float skyView = 0.5 + 0.5 * N.y;
    vec3 groundBounce = sunT * 0.22 * (1.0 - skyView)
                        * exp(-max(P.y, 0.0) * 0.20);
    float sunSide = max(dot(normalize(vec3(N.x, 0.22, N.z)), L), 0.0);
    vec3 horizonGlow = sunT * 0.16 * sunSide * (0.35 + 0.35 * (1.0 - skyView));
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
    float maxLod = max(uEnvMaxLod, 1.0);
    vec3 reflCol = skyAt(R, clamp(rough * maxLod, 0.0, 12.0));
    reflCol = min(reflCol, vec3(2.1));
    float omNoV = clamp(1.0 - NoV, 0.0, 1.0);
    vec3 envF = f0 + max(vec3(pow(clamp(1.0 - rough, 0.0, 1.0), 3.0)) - f0, vec3(0.0))
                        * pow(omNoV, 5.0);
    if (wet > 0.01)
        envF = mix(envF, vec3(0.020 + 0.98 * pow(omNoV, 5.0)), wet);
    vec3 specEnv = reflCol * envF * mix(1.0, 0.62, wet);
    if (m == kMatRoad) {
        specEnv *= 0.18;
        specSun *= 0.30;
    }

    vec3 col = diffuse + specSun + specEnv + s.emission;
    if (m == kMatLeaf) {
        float back = pow(clamp(dot(V, -L), 0.0, 1.0), 3.0);
        col += albedo * sunT * sunIrr * back * (0.22 + 0.18 * shadow);
    }
    col += ambient * albedo * (1.0 - metal) * (0.55 + 0.45 * NoV);

    // Metal reflections also carry the sky, tinted by albedo.
    if (metal > 0.01) {
        col += reflCol * albedo * (0.35 + 0.65 * envF) * metal * 0.65;
    }

    // ---- ambient occlusion from contact with the ground ----
    float groundAO = mix(0.72, 1.0, smoothstep(0.0, 1.4, P.y));
    if (m == kMatGround || m == kMatRoad || m == kMatKerb) groundAO = 1.0;
    col *= groundAO;

    // ---- aerial perspective ----
    // Distant geometry dissolves into the sky colour in its own azimuth, with
    // the same warm transmittance the atmosphere uses.
    float hFall = exp(-max(P.y, 0.0) * 0.075);
    float fog = 1.0 - exp(-dist * 0.0016 * hFall);
    fog += 0.05 * (1.0 - exp(-dist * 0.012));
    vec3 hazeDir = normalize(vec3(-V.x, 0.020, -V.z));
    vec3 hazeCol = skyAt(hazeDir, max(uEnvMaxLod - 3.0, 3.0));
    col = mix(col, hazeCol, clamp(fog * 0.72, 0.0, 0.78));

    // Slight silhouette warmth from the low sun behind the corridor.
    float silh = clamp(1.0 - dot(albedo, vec3(0.333)) * 2.6, 0.0, 1.0);
    col = mix(col, vec3(0.30, 0.16, 0.075), silh * 0.10);

    col = clamp(finite3(col), 0.0, 4.0);
    float outAlpha = clamp(vAlpha, 0.0, 1.0);
    if (uHdrOut > 0.5) {
        fragColor = vec4(col, outAlpha);
        return;
    }

    col = col / (col * 0.35 + vec3(0.72));
    col = pow(max(col, vec3(0.0)), vec3(1.0 / 2.2));
    fragColor = vec4(col, outAlpha);
}
