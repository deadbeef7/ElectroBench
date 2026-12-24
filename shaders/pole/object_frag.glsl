#version 330 core

// Materials for the power-line corridor.
//
// Rebuilt around a physically based shading model:
//   * direct sun is a GGX microfacet lobe with the correct Smith visibility
//     (k = alpha/2, where alpha = roughness^2) and a Schlick Fresnel whose F0
//     is the material's; the old code squared alpha twice and used alpha^2 for
//     the visibility term, which made every rough surface's highlight too
//     broad and too dim;
//   * ambient light comes from the scene's own sky cubemap (the same pass the
//     screen sky is drawn from), so a galvanised pole reflects the actual
//     orange horizon instead of a hand-picked constant;
//   * the sun casts a real shadow map: poles, crossarms, transformers and the
//     cable web occlude the road, with a normal-offset bias and PCF;
//   * wet asphalt uses a water Fresnel (F0 = 0.02) and a roughness-driven sky
//     reflection, and aerial perspective converges distant geometry into the
//     sky colour at that azimuth.

in vec3 vWorld;
in vec3 vNormal;
in vec3 vColor;
flat in float vMat;
in float vAlpha;

out vec4 fragColor;

uniform vec3  uEyePos;
uniform vec3  uSunDir;
uniform float uTime;
uniform float uRoadX;
uniform float uHdrOut;

uniform samplerCube uSkyEnvTex;
uniform float uEnvMaxLod;

uniform sampler2D uShadowMap;
uniform mat4  uLightVP;
uniform vec2  uShadowTexel;
uniform float uShadowBias;
uniform float uShadowNoffset;
uniform float uShadowEnabled;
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

const float PI = 3.14159265359;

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

// ------------------------------------------------------------------ shadowing
// Sun map for everything but the poles: one depth map over the whole corridor,
// built from a fixed world box so it cannot slide with the camera. About 5 cm
// per texel, hence a normal offset, a slope-scaled depth bias and a filtered
// lookup rather than a single tap.
//
// Bilinear 2x2 PCF from the plain depth texture: four depth compares around a
// tap, blended by the sub-texel position. This keeps the penumbra smooth even
// when the frame runs without MSAA, where one sample per pixel cannot hide a
// nearest-texel lookup.
float shadowPcf(vec2 uv, float ref) {
    vec2 tx = uv / uShadowTexel - 0.5;
    vec2 f = fract(tx);
    vec2 b = (floor(tx) + 0.5) * uShadowTexel;
    float s00 = step(ref, textureLod(uShadowMap, b, 0.0).r);
    float s10 = step(ref, textureLod(uShadowMap, b + vec2(uShadowTexel.x, 0.0), 0.0).r);
    float s01 = step(ref, textureLod(uShadowMap, b + vec2(0.0, uShadowTexel.y), 0.0).r);
    float s11 = step(ref, textureLod(uShadowMap, b + uShadowTexel, 0.0).r);
    return mix(mix(s00, s10, f.x), mix(s01, s11, f.x), f.y);
}

float shadowFactor(vec3 P, vec3 N, float NoL) {
    if (uShadowEnabled < 0.5) return 1.0;
    vec4 lp = uLightVP * vec4(P + N * uShadowNoffset, 1.0);
    vec3 sc = lp.xyz / max(lp.w, 1e-5);
    sc = sc * 0.5 + 0.5;
    if (sc.x < 0.002 || sc.x > 0.998 || sc.y < 0.002 || sc.y > 0.998 || sc.z > 1.0)
        return 1.0;
    float cosT = clamp(NoL, 0.0, 1.0);
    float tanT = sqrt(max(1.0 - cosT * cosT, 0.0)) / max(cosT, 0.08);
    float bias = uShadowBias * (1.0 + clamp(tanT * 1.35, 0.0, 14.0));

    // Interleaved gradient noise rotates each pixel's disk so the texel grid
    // dissolves into fine grain instead of stair-stepped shadow edges.
    float angle = fract(52.9829189 * fract(dot(gl_FragCoord.xy,
                                               vec2(0.06711056, 0.00583715))))
                  * 6.2831853;
    mat2 rot = mat2(cos(angle), sin(angle), -sin(angle), cos(angle));

    // Contact-hardening penumbra (PCSS): a sparse wide ring finds the average
    // blocker depth, then the filter radius follows the sun's angular size and
    // the blocker distance. Contact stays crisp, long shadows go soft.
    const int kBlockTaps = 12;
    float blockSum = 0.0;
    float blockCount = 0.0;
    for (int i = 0; i < kBlockTaps; i++) {
        float fi = float(i) + 0.5;
        float radius = sqrt(fi / float(kBlockTaps)) * 13.0;
        float theta = fi * 2.39996323;
        vec2 o = rot * vec2(cos(theta), sin(theta)) * radius;
        float d = textureLod(uShadowMap, sc.xy + o * uShadowTexel, 0.0).r;
        if (d < sc.z - bias) {
            blockSum += d;
            blockCount += 1.0;
        }
    }
    if (blockCount <= 0.0) return 1.0;
    float blockerDist = max((sc.z - bias) - blockSum / blockCount, 0.0) * uShadowRange;
    // A penumbra is never narrower than about 3 texels and every tap is a
    // bilinear 2x2 compare, so the filter footprint is wide enough to hide the
    // texel grid instead of showing it as blocks on the road.
    float penTexels = clamp(blockerDist * 0.34 + 1.0, 3.2, 10.5);

    const int kTaps = 16;
    float sum = 0.0;
    for (int i = 0; i < kTaps; i++) {
        float fi = float(i) + 0.5;
        float radius = sqrt(fi / float(kTaps)) * penTexels;
        float theta = fi * 2.39996323;
        vec2 o = rot * vec2(cos(theta), sin(theta)) * radius;
        sum += shadowPcf(sc.xy + o * uShadowTexel, sc.z - bias);
    }
    return sum / float(kTaps);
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
    } else if (m == kMatWall) {
        // Painted render / weatherboard: fine horizontal shadow lines, mottled
        // tone, rain streaks, and splash-back grime at the base only.
        float board = abs(fract(P.y * 5.5) - 0.5) * 2.0;
        float boardLine = smoothstep(0.10, 0.34, board);
        float mott = vnoise(vec2((P.x + P.z) * 1.7, P.y * 0.8));
        float rain = vnoise(vec2((P.x - P.z) * 4.2, P.y * 0.30));
        float streak = smoothstep(0.55, 0.95, rain) * smoothstep(0.2, 3.0, P.y);
        s.albedo *= 0.93 + 0.10 * mott;
        s.albedo *= mix(0.86, 1.0, boardLine);
        s.albedo = mix(s.albedo, s.albedo * 0.72, streak * 0.45);
        s.albedo = mix(s.albedo, s.albedo * 0.70 + vec3(0.020, 0.016, 0.011),
                       (1.0 - smoothstep(0.15, 0.95, P.y)) * 0.55);
        s.height = 0.0022 * (boardLine - 0.8) + 0.0007 * (mott - 0.5);
        s.rough = 0.86;
    } else if (m == kMatRoof) {
        // Interlocking clay or slate tiles: courses across the slope and a
        // per-tile tone; a little moss gathers in the lower courses.
        float course = abs(fract(P.z * 3.1) - 0.5) * 2.0;
        float courseShade = smoothstep(0.10, 0.55, course);
        float tile = vnoise(vec2(P.x * 2.7, P.z * 3.1));
        float colN = vnoise(vec2(P.x * 13.0, P.z * 3.1));
        float gTile = octaveRes(foot, 13.0);
        s.albedo *= 0.80 + 0.30 * tile + 0.14 * (colN - 0.5) * gTile;
        s.albedo *= mix(0.68, 1.10, courseShade);
        float moss = smoothstep(0.55, 0.9, vnoise(P.xz * 0.9 + 7.0))
                   * (1.0 - smoothstep(0.35, 0.75, courseShade));
        s.albedo = mix(s.albedo, vec3(0.075, 0.090, 0.055), moss * 0.35);
        s.height = 0.006 * (courseShade - 0.8) + 0.0015 * (tile - 0.5);
        s.rough = 0.78;
    } else if (m == kMatGlass) {
        // Dark glazing: the sky and the street reflect off it via the env map.
        s.albedo = vec3(0.020, 0.026, 0.034);
        s.rough = 0.06;
        s.f0 = vec3(0.06);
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
        s.height = 0.0008 * (streak - 0.5) + 0.0007 * (spangle - 0.5) * gSpangle;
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

    float shadow = shadowFactor(P, N, NoL);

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
    vec3 skyAmb = textureLod(uSkyEnvTex, N, max(uEnvMaxLod - 2.0, 0.0)).rgb;
    vec3 groundAmb = textureLod(uSkyEnvTex,
                                normalize(vec3(N.x, -0.35, N.z)),
                                max(uEnvMaxLod - 2.0, 0.0)).rgb * vec3(0.20, 0.22, 0.24);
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
    vec3 reflCol = textureLod(uSkyEnvTex, R, clamp(rough * uEnvMaxLod, 0.0, uEnvMaxLod)).rgb;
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
    vec3 hazeCol = textureLod(uSkyEnvTex, hazeDir, max(uEnvMaxLod - 3.0, 0.0)).rgb;
    col = mix(col, hazeCol, clamp(fog * mix(0.72, 0.50, dayW), 0.0, 0.78));

    // Slight silhouette fill from the sky behind the corridor.
    float silh = clamp(1.0 - dot(albedo, vec3(0.333)) * 2.6, 0.0, 1.0);
    col = mix(col, mix(vec3(0.10, 0.13, 0.18), vec3(0.20, 0.25, 0.32), dayW),
              silh * mix(0.10, 0.06, dayW));

    col = min(col, vec3(4.0));
    if (uHdrOut > 0.5) {
        fragColor = vec4(max(col, vec3(0.0)), 1.0 * vAlpha);
        return;
    }

    col = clamp(col, 0.0, 4.0);
    col = col / (col * 0.35 + vec3(0.72));
    col = pow(max(col, vec3(0.0)), vec3(1.0 / 2.2));
    fragColor = vec4(col, vAlpha);
}
