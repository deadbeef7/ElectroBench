// ===========================================================================
// ElectroBench -- shared HDR camera pipeline for the GL 3.3 scenes.
//
// The three GL 3.3 scenes (1 range, 2 dusk ocean, 3 power lines) used to
// write their own tone-mapped, gamma-encoded LDR colour straight into the
// default framebuffer. That has three photographic consequences a scene
// shader cannot fix on its own:
//
//   * every pass picked its own response curve (scene 2 used color/(color+1),
//     scene 3 a Reinhard-ish col/(col*0.35+0.72), the sky an ACES blend), so
//     the same radiance had three different brightnesses depending on which
//     pass drew it;
//   * there is no bloom, so the sun, the glitter path, wet-road speculars and
//     the range's light bars have hard edges instead of the glare a real lens
//     and a real eye produce around a bright source;
//   * the scene wrote 8-bit LDR, so anything above 1.0 was clipped before it
//     could be graded.
//
// This module renders the scene into a half-float, 4x MSAA target, resolves
// it, extracts a physically-shaped bloom pyramid from the real HDR values
// (soft-knee threshold, 13-tap downsample, tent upsample), and composites once
// with the ACES filmic curve -- the same response for every pass -- plus the
// rest of a camera: exposure, lateral chromatic aberration, lens ghosts,
// cos^4 vignette, film grain and dither.
//
// Usage, per frame:
//     bool hdr = postproc::Begin(gPost, w, h);
//     ... draw the scene (shaders output linear radiance when uHdrOut = 1) ...
//     postproc::End(gPost, settings);      // -> default framebuffer, LDR
//     ... draw the HUD (stays LDR, on top of the finished frame) ...
//
// Begin() binds the HDR target when it is available and the default
// framebuffer otherwise, so a driver that refuses the render target degrades
// to the old direct-to-window path instead of showing a black screen.
// ===========================================================================
#pragma once

#include <GL/glew.h>

#include <cmath>
#include <cstdio>
#include <cstring>

namespace postproc {

// ------------------------------------------------------------------ shaders
static const char *kFullscreenVert = R"GLSL(
#version 330 core
out vec2 vUv;
void main() {
    // One oversized triangle: covers the viewport with no vertex buffer and no
    // attribute state, which core profile is happy to draw with an empty VAO.
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    vUv = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL";

// 13-tap downsample (Jimenez, "Next Generation Post Processing in Call of
// Duty: Advanced Warfare"). The 13 taps, not a naive 2x2 box, are what keeps
// the bloom from crawling and flickering while the camera moves: a 2x2 box
// aliases the source, this kernel is a proper low-pass.
static const char *kDownFrag = R"GLSL(
#version 330 core
in vec2 vUv;
out vec4 fragColor;
uniform sampler2D uSrc;
uniform vec2 uTexel;
uniform int   uPrefilter;
uniform float uThreshold;
uniform float uKnee;

vec3 tap(vec2 uv) { return texture(uSrc, uv).rgb; }

void main() {
    vec2 t = uTexel;
    vec3 a = tap(vUv + t * vec2(-1.0, -1.0));
    vec3 b = tap(vUv + t * vec2( 0.0, -1.0));
    vec3 c = tap(vUv + t * vec2( 1.0, -1.0));
    vec3 d = tap(vUv + t * vec2(-1.0,  0.0));
    vec3 e = tap(vUv);
    vec3 f = tap(vUv + t * vec2( 1.0,  0.0));
    vec3 g = tap(vUv + t * vec2(-1.0,  1.0));
    vec3 h = tap(vUv + t * vec2( 0.0,  1.0));
    vec3 i = tap(vUv + t * vec2( 1.0,  1.0));
    vec3 j = tap(vUv + t * vec2(-0.5, -0.5));
    vec3 k = tap(vUv + t * vec2( 0.5, -0.5));
    vec3 l = tap(vUv + t * vec2(-0.5,  0.5));
    vec3 m = tap(vUv + t * vec2( 0.5,  0.5));

    vec3 col = e * 0.125;
    col += (a + c + g + i) * 0.03125;
    col += (b + d + f + h) * 0.0625;
    col += (j + k + l + m) * 0.125;

    if (uPrefilter == 1) {
        // Soft-knee bright pass: below the threshold nothing survives, around
        // it the response is quadratic so a slightly dimmer highlight does not
        // pop into the bloom as a hard disc, above it the excess is kept 1:1
        // so the sun still blooms with the right energy.
        float br = max(col.r, max(col.g, col.b));
        float knee = max(uKnee, 1e-4);
        float soft = clamp(br - uThreshold + knee, 0.0, 2.0 * knee);
        soft = soft * soft / (4.0 * knee);
        float contrib = max(soft, br - uThreshold) / max(br, 1e-4);
        col *= contrib;
    }
    fragColor = vec4(col, 1.0);
}
)GLSL";

// 9-tap tent upsample, accumulated with additive blending into the next
// (larger) pyramid level: the wide soft falloff of real glare.
static const char *kUpFrag = R"GLSL(
#version 330 core
in vec2 vUv;
out vec4 fragColor;
uniform sampler2D uSrc;
uniform vec2 uTexel;

void main() {
    vec2 t = uTexel;
    vec3 col = texture(uSrc, vUv).rgb * 4.0;
    col += (texture(uSrc, vUv + t * vec2(-1.0, 0.0)).rgb
          + texture(uSrc, vUv + t * vec2( 1.0, 0.0)).rgb
          + texture(uSrc, vUv + t * vec2( 0.0,-1.0)).rgb
          + texture(uSrc, vUv + t * vec2( 0.0, 1.0)).rgb) * 2.0;
    col += (texture(uSrc, vUv + t * vec2(-1.0,-1.0)).rgb
          + texture(uSrc, vUv + t * vec2( 1.0,-1.0)).rgb
          + texture(uSrc, vUv + t * vec2(-1.0, 1.0)).rgb
          + texture(uSrc, vUv + t * vec2( 1.0, 1.0)).rgb);
    fragColor = vec4(col / 16.0, 1.0);
}
)GLSL";

static const char *kFinalFrag = R"GLSL(
#version 330 core
in vec2 vUv;
out vec4 fragColor;

uniform sampler2D uHdr;
uniform sampler2D uBloom;
uniform float uExposure;
uniform float uBloomStrength;
uniform float uTime;
uniform float uAberration;
uniform float uVignette;
uniform float uGrain;
uniform float uFlare;
uniform float uAspect;
uniform int   uShockCount;
uniform vec4  uShock[8];     // centre uv, radius (uv y units), strength
uniform int   uHeatCount;
uniform vec4  uHeat[8];      // fire centre uv, radius, heat-shimmer strength
uniform vec2  uMotionBlur;  // screen-space blur offset at frame edge
uniform float uLensDirt;
uniform float uSaturation;
uniform float uContrast;
uniform vec3  uLift;
uniform float uSharpen;

// ACES filmic RRT+ODT fit (Stephen Hill): linear sRGB in, display-referred
// linear out. Every pass shares this curve, which is the point -- the old
// per-shader curves each put 0.18 at a different screen value.
const mat3 kAcesIn = mat3(
    0.59719, 0.07600, 0.02840,
    0.35458, 0.90834, 0.13383,
    0.04823, 0.01566, 0.83777);
const mat3 kAcesOut = mat3(
     1.60475, -0.10208, -0.00327,
    -0.53108,  1.10813, -0.07276,
    -0.07367, -0.00605,  1.07602);

vec3 RrtOdt(vec3 v) {
    vec3 a = v * (v + 0.0245786) - 0.000090537;
    vec3 b = v * (0.983729 * v + 0.4329510) + 0.238081;
    return a / b;
}

vec3 AcesFitted(vec3 c) {
    c = kAcesIn * max(c, 0.0);
    c = RrtOdt(c);
    c = kAcesOut * c;
    return clamp(c, 0.0, 1.0);
}

vec3 EncodeSrgb(vec3 c) {
    // Piecewise sRGB transfer, not a 2.2 power: the toe matters for the dark
    // end of a dusk scene and it keeps the highlights from skewing blue.
    vec3 lo = c * 12.92;
    vec3 hi = 1.055 * pow(max(c, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055;
    return mix(hi, lo, step(c, vec3(0.0031308)));
}

float Hash(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}

// Smudges, dust and dried droplets on the front element: soft oily blotches
// plus a scatter of small specks, denser toward the edges of the glass where a
// lens gets handled. Only visible where bright light (bloom) falls on it.
float LensDirt(vec2 uv) {
    vec2 asp = vec2(uAspect, 1.0);
    vec2 d = (uv - 0.5) * asp;
    float edge = smoothstep(0.15, 0.85, length(d));
    vec2 cell = floor(uv * asp * vec2(9.0, 9.0));
    vec2 f = fract(uv * asp * vec2(9.0, 9.0)) - 0.5;
    float blotch = 0.0;
    for (int j = -1; j <= 1; j++) {
        for (int i = -1; i <= 1; i++) {
            vec2 c = vec2(float(i), float(j));
            float h = Hash(cell + c + 7.3);
            if (h < 0.62) continue;
            vec2 o = vec2(Hash(cell + c + 1.7), Hash(cell + c + 3.9)) - 0.5;
            float r = 0.10 + 0.30 * Hash(cell + c + 5.1);
            float dd = length(f - c * 0.5 - o * 0.6);
            blotch += smoothstep(r, r * 0.25, dd) * (h - 0.62) * 1.6;
        }
    }
    // Fine specks and a faint overall haze.
    float specks = smoothstep(0.86, 1.0, Hash(floor(uv * asp * vec2(140.0, 140.0))));
    float haze = 0.06;
    return (haze + blotch * 0.55 + specks * 0.35) * (0.35 + 0.65 * edge);
}

vec3 SampleHdr(vec2 uv, float aberration) {
    // Lateral chromatic aberration: a real lens focuses red and blue at
    // slightly different distances, so the error grows with the square of the
    // radius and is zero at the centre. Sampling the HDR buffer per channel
    // (before the tone curve) keeps it a refraction, not a colour shift.
    vec2 dir = uv - 0.5;
    float r2 = dot(dir, dir);
    vec2 off = dir * r2 * aberration;
    vec3 c;
    c.r = texture(uHdr, uv + off).r;
    c.g = texture(uHdr, uv).g;
    c.b = texture(uHdr, uv - off).b;
    return c;
}

void main() {
    vec2 uv = vUv;
    vec2 sampleUv = uv;
    vec2 dir = uv - 0.5;

    // Optional blast shock fronts: each active explosion pushes a band of
    // screen pixels outward (the pressure wave bending light) and condenses a
    // soft white cloud behind it.
    float cond = 0.0;
    if (uShockCount > 0) {
        for (int i = 0; i < uShockCount; i++) {
            vec2 c = uShock[i].xy;
            float rad = uShock[i].z;
            float str = uShock[i].w;
            vec2 dv = uv - c;
            dv.x *= uAspect;
            float d = length(dv) + 1e-5;
            float w = 0.05 + rad * 0.11;
            float rq = (d - rad) / w;
            float ring = exp(-rq * rq);
            sampleUv += (dv / d) * ring * str * 0.45 * vec2(1.0 / uAspect, 1.0);
            // Behind the front the pressure drop chills the humid air and a
            // soft white cloud condenses for a fraction of a second, thickest
            // at the front itself. This is what a blast wave looks like in
            // cold air; a bare refraction ring reads as a drawn circle.
            float inside = smoothstep(rad * 1.02, rad * 0.70, d);
            cond += (inside * 0.12 + ring * 0.55) * clamp(str / 0.012, 0.0, 1.0);
        }
    }

    // Heat haze: rising hot air over a fireball bends the image in a shimmering
    // way. Two counter-moving sine waves perturb the sample along the radial
    // and screen directions, falling off away from each fire.
    if (uHeatCount > 0) {
        for (int i = 0; i < uHeatCount; i++) {
            vec2 c = uHeat[i].xy;
            float rad = max(uHeat[i].z, 0.01);
            float str = uHeat[i].w;
            vec2 dv = uv - c;
            dv.x *= uAspect;
            float d = length(dv) + 1e-5;
            float m = exp(-(d / rad) * (d / rad)) * str;
            vec2 n = vec2(sin(uv.y * 44.0 + uTime * 13.0 + c.x * 17.0),
                          sin(uv.x * 47.0 - uTime * 12.0 + c.y * 13.0));
            vec2 wob = normalize(vec2(sin(d * 48.0 - uTime * 11.0 + c.x * 9.0),
                                      cos(d * 41.0 - uTime * 9.0 + c.y * 7.0)));
            sampleUv += ((dv / d).x * vec2(1.0 / uAspect, 1.0) * 0.55 + n * 0.45) * wob * m;
        }
    }

    // Optional scene motion blur: a smooth shutter streak along the camera's
    // velocity. Nine HDR taps with a Gaussian weight give a continuous blur
    // instead of the discrete ghost copies five equal taps leave on a fast
    // pan. The weights are constant so capture runs stay deterministic.
    vec3 hdr;
    if (dot(uMotionBlur, uMotionBlur) > 1e-10) {
        hdr = vec3(0.0);
        float wsum = 0.0;
        for (int i = 0; i < 9; i++) {
            float k = float(i) / 8.0 - 0.5;
            float w = exp(-k * k * 14.0);
            vec2 su = clamp(sampleUv + uMotionBlur * k,
                            vec2(0.001), vec2(0.999));
            hdr += SampleHdr(su, uAberration) * w;
            wsum += w;
        }
        hdr /= wsum;
    } else {
        hdr = SampleHdr(sampleUv, uAberration);
    }

    // Unsharp mask on the linear radiance: a supersampled, box-filtered frame
    // is clean but slightly soft, and a little micro-contrast at the pixel scale
    // is what makes a photograph look optically sharp rather than upscaled.
    if (uSharpen > 0.0) {
        vec2 tx = 1.0 / vec2(textureSize(uHdr, 0));
        vec3 blur = (SampleHdr(sampleUv + vec2(tx.x, 0.0), uAberration)
                   + SampleHdr(sampleUv - vec2(tx.x, 0.0), uAberration)
                   + SampleHdr(sampleUv + vec2(0.0, tx.y), uAberration)
                   + SampleHdr(sampleUv - vec2(0.0, tx.y), uAberration)) * 0.25;
        // Only boost real detail: a soft knee keeps noise and hard edges from ringing.
        vec3 diff = hdr - blur;
        float mag = length(diff) / (length(hdr) + 0.05);
        hdr += diff * uSharpen * (1.0 - smoothstep(0.25, 0.9, mag));
    }
    // Condensation cloud of the shock front, lit like the overcast sky.
    if (cond > 0.001) {
        vec3 cloud = vec3(0.93, 0.96, 1.0) * 1.15;
        hdr = mix(hdr, cloud, clamp(cond, 0.0, 0.55));
    }

    // Bloom (the scene's own HDR values, thresholded and blurred) and a thin
    // lens-ghost train mirrored through the frame centre, the way a bright
    // sun reflecting between glass surfaces paints faint inverted images.
    vec3 bloom = texture(uBloom, uv).rgb;
    vec3 ghosts = vec3(0.0);
    if (uFlare > 0.0) {
        vec2 mirror = vec2(0.5) - uv;
        ghosts += texture(uBloom, uv + mirror * 0.62).rgb * vec3(0.55, 0.75, 1.0);
        ghosts += texture(uBloom, uv + mirror * 1.08).rgb * vec3(1.00, 0.62, 0.35);
        // Pale and warm, not green. A saturated green ghost tint painted a
        // soft green disc onto house walls and a green smear across the sky,
        // which read as a colour fault rather than as lens.
        ghosts += texture(uBloom, uv + mirror * 1.52).rgb * vec3(0.86, 0.92, 0.82);
        ghosts *= uFlare * 0.045;
    }
    if (uLensDirt > 0.0) bloom *= 1.0 + uLensDirt * LensDirt(uv);

    vec3 col = hdr + (bloom * uBloomStrength + ghosts);

    // Exposure is a camera property: one multiplier for the whole frame, so
    // the relative brightness of sun, sky sea and shadow stays physical.
    col *= uExposure;

    col = AcesFitted(col);

    // Split tone: the dusk grade (cool shadows, warm highlights) belongs in
    // the one stage every pass goes through. Left in the individual shaders it
    // was applied to radiance with three different curves underneath it; here
    // it is a colour decision on the finished, film-mapped image, which is
    // what a grade is.
    float tone = dot(col, vec3(0.2126, 0.7152, 0.0722));
    vec3 cool = col * vec3(0.945, 0.985, 1.055);
    vec3 warm = col * vec3(1.045, 1.008, 0.955);
    col = mix(cool, col, smoothstep(0.04, 0.30, tone));
    col = mix(col, warm, smoothstep(0.55, 1.00, tone) * 0.55);

    // Scene grade: lift (tinted shadow floor), contrast about display mid grey
    // and saturation. All three default to neutral so the other scenes are
    // untouched; a scene that wants a flatter, colder look sets them.
    col += uLift * (1.0 - smoothstep(0.0, 0.55, tone));
    col = clamp((col - 0.18) * uContrast + 0.18, 0.0, 1.0);
    if (uSaturation != 1.0) {
        float l = dot(col, vec3(0.2126, 0.7152, 0.0722));
        col = mix(vec3(l), col, uSaturation);
    }

    // cos^4-style vignette: natural light falloff towards the corners.
    float vig = 1.0 - uVignette * pow(clamp(length(dir) * 1.35, 0.0, 1.0), 2.6);
    col *= vig;

    // Grain lives after the tone curve, like film: it is densest in the
    // midtones and vanishes in the deep shadows and the specular highlights.
    float lum = dot(col, vec3(0.2126, 0.7152, 0.0722));
    float grainMask = 4.0 * lum * (1.0 - lum);
    float n = Hash(gl_FragCoord.xy + fract(uTime) * 37.0)
            + Hash(gl_FragCoord.xy * 1.7 + 11.0) - 1.0;
    col += n * uGrain * grainMask;

    col = EncodeSrgb(clamp(col, 0.0, 1.0));

    // One LSB of ordered dither: an 8-bit framebuffer showing a smooth dusk
    // gradient bands without it.
    col += (Hash(gl_FragCoord.xy * 0.71) - 0.5) / 255.0;

    fragColor = vec4(col, 1.0);
}
)GLSL";

// Ray-marched screen-space pass: horizon AO from the resolved depth buffer and
// screen-space reflections raymarched in world space against that depth. It
// runs on the resolved HDR colour, before bloom and the ACES composite, so AO
// and reflections are graded and bloomed like the rest of the frame. Alpha of
// the HDR buffer is not used: reflections are masked to upward-facing
// surfaces (snow, ice, wet tarmac and roofs) by the reconstructed normal.
static const char *kPostFrag = R"GLSL(
#version 330 core
in vec2 vUv;
out vec4 fragColor;

uniform sampler2D uHdr;
uniform sampler2D uDepth;
uniform mat4 uViewProj;
uniform mat4 uInvViewProj;
uniform vec3 uEyePos;
uniform vec2 uRes;
uniform float uTime;
uniform float uSsao;
uniform float uSsr;
uniform float uSsaoRadius;
uniform float uSsrStrength;
uniform float uNear;
uniform float uFar;
uniform float uDofFocus;
uniform float uDofStrength;
uniform float uDofFar;

float Hash(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}

vec3 WorldAt(vec2 uv, float d) {
    vec4 w = uInvViewProj * vec4(uv * 2.0 - 1.0, d * 2.0 - 1.0, 1.0);
    return w.xyz / w.w;
}

float LinearDepth(float d) {
    float z = d * 2.0 - 1.0;
    return 2.0 * uNear * uFar / (uFar + uNear - z * (uFar - uNear));
}

// Circle of confusion in display pixels. Objects nearer than the focus plane
// blur up to three times the base amount (the foreground bokeh a fast lens
// shows); objects beyond it only reach the smaller far limit.
float Coc(float dist) {
    float rel = uDofFocus / max(dist, 1e-3);
    float c = dist < uDofFocus ? clamp(rel - 1.0, 0.0, 3.0)
                               : uDofFar * clamp(1.0 - rel, 0.0, 1.0);
    return uDofStrength * c;
}

void main() {
    vec3 col = texture(uHdr, vUv).rgb;
    float depth = texture(uDepth, vUv).r;
    if (depth >= 0.9999) {
        fragColor = vec4(col, 1.0);
        return;
    }

    // ---- depth of field: gather every sample whose blur disc covers this pixel ----
    // A scatter-as-gather bokeh: each pixel spreads over a disc as wide as its
    // own circle of confusion, so a sharp background next to a defocused
    // foreground picks the foreground up (it bleeds outward) while a defocused
    // foreground never pulls the sharp background in. The kernel is always the
    // largest disc so the bleed is not clipped, and the centre sample always
    // counts once so an in-focus pixel keeps exactly its own colour.
    if (uDofStrength > 0.0) {
        float maxR = uDofStrength * 3.0 + 1.0;
        float rot = Hash(gl_FragCoord.xy + 0.37) * 6.2831853;
        vec3 sum = vec3(0.0);
        float wsum = 0.0;
        const int DOF_N = 128;
        for (int i = 0; i < DOF_N; i++) {
            float fi = float(i) + 0.5;
            float r = sqrt(fi / float(DOF_N)) * maxR;
            float a = fi * 2.39996323 + rot;
            vec2 suv = vUv + vec2(cos(a), sin(a)) * (r / uRes);
            float sd = texture(uDepth, suv).r;
            float ds = sd >= 0.9999 ? 1e6 : LinearDepth(sd);
            float w = 1.0 - smoothstep(Coc(ds) - 1.0, Coc(ds) + 1.0, r);
            if (w > 0.001) {
                sum += texture(uHdr, suv).rgb * w;
                wsum += w;
            }
        }
        col = (sum + col) / (wsum + 1.0);
    }

    vec3 P = WorldAt(vUv, depth);
    vec2 tx = 1.0 / uRes;
    float dx = texture(uDepth, vUv + vec2(tx.x, 0.0)).r;
    float dy = texture(uDepth, vUv + vec2(0.0, tx.y)).r;
    vec3 Px = WorldAt(vUv + vec2(tx.x, 0.0), dx);
    vec3 Py = WorldAt(vUv + vec2(0.0, tx.y), dy);
    vec3 N = normalize(cross(Px - P, Py - P));
    if (dot(N, uEyePos - P) < 0.0) N = -N;
    vec3 toEye = uEyePos - P;
    float dist = length(toEye);
    vec3 V = toEye / max(dist, 1e-4);

    // ---- ray-marched ambient occlusion ----
    if (uSsao > 0.5 && dist < 95.0) {
        float radius = uSsaoRadius;
        float rot = Hash(gl_FragCoord.xy + fract(uTime) * 37.0) * 6.2831853;
        vec3 up = abs(N.y) < 0.92 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
        vec3 T = normalize(cross(up, N));
        vec3 B = cross(N, T);
        float occ = 0.0;
        const int SAMPLES = 12;
        for (int i = 0; i < SAMPLES; i++) {
            float fi = float(i);
            float ang = fi * 2.39996323 + rot;
            float r = sqrt((fi + 0.5) / float(SAMPLES));
            float z = sqrt(max(1.0 - r * r * 0.80, 0.05));
            vec3 dir = T * (cos(ang) * r) + B * (sin(ang) * r) + N * z;
            vec3 sp = P + dir * (radius * (0.20 + 0.80 * r));
            vec4 cx = uViewProj * vec4(sp, 1.0);
            if (cx.w <= 0.001) continue;
            vec2 suv = cx.xy / cx.w * 0.5 + 0.5;
            if (suv.x < 0.002 || suv.x > 0.998 || suv.y < 0.002 || suv.y > 0.998) continue;
            float sd = texture(uDepth, suv).r;
            if (sd >= 0.9999) continue;
            vec3 sP = WorldAt(suv, sd);
            float dScene = length(sP - uEyePos);
            float dSample = length(sp - uEyePos);
            float sep = length(sP - P);
            if (dScene < dSample - 0.03 && sep < radius * 1.7) {
                occ += smoothstep(radius * 1.25, 0.0, sep) *
                       smoothstep(0.0, radius * 0.35, dSample - dScene);
            }
        }
        float ao = clamp(1.0 - uSsao * (occ / float(SAMPLES)) * 1.75, 0.28, 1.0);
        float fade = 1.0 - smoothstep(35.0, 92.0, dist);
        col *= mix(1.0, ao, fade);
    }

    // ---- ray-marched screen-space reflections ----
    if (uSsr > 0.5) {
        float NoV = clamp(dot(N, V), 0.0, 1.0);
        float mask = smoothstep(0.42, 0.82, N.y);
        if (mask > 0.01 && dist < 110.0) {
            float fres = 0.04 + 0.96 * pow(1.0 - NoV, 5.0);
            vec3 R = reflect(-V, N);
            R = normalize(R + vec3(0.0, 0.04, 0.0));
            float jitter = Hash(gl_FragCoord.xy * 1.37 + fract(uTime) * 19.0);
            float t = 0.30 + jitter * 0.25;
            float stepLen = 0.26;
            vec3 hitCol = vec3(0.0);
            float hit = 0.0;
            for (int i = 0; i < 32; i++) {
                vec3 sp = P + R * t;
                vec4 cx = uViewProj * vec4(sp, 1.0);
                if (cx.w <= 0.001) break;
                vec2 suv = cx.xy / cx.w * 0.5 + 0.5;
                if (suv.x < 0.004 || suv.x > 0.996 || suv.y < 0.004 || suv.y > 0.996) break;
                float sd = texture(uDepth, suv).r;
                if (sd < 0.9999) {
                    vec3 sP = WorldAt(suv, sd);
                    float dScene = length(sP - uEyePos);
                    float dRay = length(sp - uEyePos);
                    if (dScene < dRay && dRay - dScene < 2.2) {
                        vec2 huv = suv;
                        vec3 sp2 = sp;
                        for (int k = 0; k < 3; k++) {
                            sp2 = mix(sP, sp2, 0.55);
                            vec4 c2 = uViewProj * vec4(sp2, 1.0);
                            vec2 u2 = c2.xy / c2.w * 0.5 + 0.5;
                            vec3 p2 = WorldAt(u2, texture(uDepth, u2).r);
                            if (length(p2 - uEyePos) < length(sp2 - uEyePos)) huv = u2;
                        }
                        hitCol = texture(uHdr, huv).rgb;
                        hit = smoothstep(2.2, 0.35, dRay - dScene);
                        break;
                    }
                }
                t += stepLen;
                stepLen *= 1.09;
                if (t > 70.0) break;
            }
            if (hit > 0.0) {
                float edge = smoothstep(0.0, 0.06, min(min(vUv.x, 1.0 - vUv.x),
                                                       min(vUv.y, 1.0 - vUv.y)));
                float distFade = 1.0 - smoothstep(28.0, 95.0, dist);
                float k = clamp(mask * fres * uSsrStrength * 4.5, 0.0, 0.82) * hit * edge * distFade;
                col = mix(col, hitCol, k);
                col += hitCol * k * 0.30;
            }
        }
    }

    fragColor = vec4(col, 1.0);
}
)GLSL";

// Box downsample from the supersampled colour texture to the display-sized
// resolve texture. GL_LINEAR blits only average four texels, which is exact for
// the 2x path but skips three of every four samples at higher scales, so scenes
// that supersample more than 2x go through this s x s tent filter instead.
static const char *kDownsampleFrag = R"GLSL(
#version 330 core
in vec2 vUv;
out vec4 fragColor;
uniform sampler2D uSrc;
uniform vec2 uTexel;   // one supersampled texel
uniform float uScale;  // supersampling scale (3, 4, ...)

void main() {
    // Sample the s x s block of texels centred on this output pixel, weighted
    // by a separable tent so the result is a proper low-pass, not a point pick.
    float s = uScale;
    vec2 base = vUv - uTexel * (s - 1.0) * 0.5;
    vec3 col = vec3(0.0);
    float wsum = 0.0;
    for (int j = 0; j < 8; j++) {
        if (float(j) >= s) break;
        float fy = float(j) / max(s - 1.0, 1.0) * 2.0 - 1.0;
        float wy = 1.0 - 0.5 * fy * fy;
        for (int i = 0; i < 8; i++) {
            if (float(i) >= s) break;
            float fx = float(i) / max(s - 1.0, 1.0) * 2.0 - 1.0;
            float wx = 1.0 - 0.5 * fx * fx;
            col += texture(uSrc, base + uTexel * vec2(float(i), float(j))).rgb * (wx * wy);
            wsum += wx * wy;
        }
    }
    fragColor = vec4(col / max(wsum, 1e-4), 1.0);
}
)GLSL";

// ----------------------------------------------------------------- pipeline
struct Settings {
  float exposure = 1.0f;
  float bloom = 0.085f;
  float aberration = 0.009f;   // frame-width fraction at the corner; see final pass
  float vignette = 0.22f;
  float grain = 0.020f;
  float flare = 1.0f;
  float threshold = 1.0f;
  float knee = 0.55f;
  int shockCount = 0;          // 0..8 active blast shock fronts
  float shock[8][4] = {};      // centre uv, radius, strength
  int heatCount = 0;           // 0..8 active heat-haze sources
  float heat[8][4] = {};       // centre uv, radius, shimmer strength
  float blurX = 0.0f;          // optional screen-space motion blur vector
  float blurY = 0.0f;

  // Ray-marched screen-space pass (off unless a scene enables it).
  int ssao = 0;
  int ssr = 0;
  float ssaoStrength = 0.70f;
  float ssaoRadius = 1.35f;
  float ssrStrength = 0.55f;
  float viewProj[16] = {};
  float invViewProj[16] = {};
  float eye[3] = {};

  // Depth of field (off when dofStrength <= 0). A thin-lens style circle of
  // confusion: dofStrength is the blur radius in display pixels for objects at
  // half the focus distance and beyond the far limit; nearer objects blur up to
  // three times as much. The far blur is scaled down (dofFar) so a wide shot
  // keeps its distant ridges legible, the way a real wide lens does.
  float dofFocus = 12.0f;      // metres
  float dofStrength = 0.0f;    // display pixels
  float dofFar = 0.35f;        // share of dofStrength reached at infinity
  float nearPlane = 0.1f;      // projection near plane, for depth linearisation
  float farPlane = 100.0f;     // projection far plane

  // Lens: bloom caught by smudges on the front element (0 = off).
  float lensDirt = 0.0f;
  // Grade, applied after the filmic curve: saturation, contrast about mid grey
  // and a lift (added in display-linear, typically a cool tint for shadows).
  float saturation = 1.0f;
  float contrast = 1.0f;
  float lift[3] = {0.0f, 0.0f, 0.0f};
  // Unsharp mask on the linear HDR frame before tone mapping (0 = off).
  float sharpen = 0.0f;
};

struct Pipeline {
  bool ready = false;
  bool msaaPath = false;
  bool ssaaPath = false;   // custom supersampling when there is no MSAA
  int ssaaScale = 2;       // linear supersampling factor for the SSAA path
  int width = 0;
  int height = 0;
  int renderW = 0;         // size the scene pass must draw into
  int renderH = 0;
  int samples = 0;
  int requestedSamples = 4;

  GLuint msFbo = 0;
  GLuint msColorRb = 0;
  GLuint msDepthRb = 0;
  GLuint ssColorTex = 0;   // supersampled HDR colour for the SSAA path
  GLuint resolveFbo = 0;
  GLuint resolveTex = 0;

  static const int kLevels = 6;
  GLuint bloomTex[kLevels] = {0};
  GLuint bloomFbo[kLevels] = {0};
  int bloomW[kLevels] = {0};
  int bloomH[kLevels] = {0};

  // Resolved depth texture + destination for the screen-space AO/SSR pass.
  bool postReady = false;
  GLuint depthTex = 0;
  GLuint depthFbo = 0;
  GLuint postTex = 0;
  GLuint postFbo = 0;

  GLuint progDown = 0;
  GLuint progUp = 0;
  GLuint progFinal = 0;
  GLuint progPost = 0;
  GLuint progDownsample = 0;
  GLuint emptyVao = 0;
  GLuint fullscreenEbo = 0;

  // Uniform locations are fixed once the programs are linked; querying them
  // every frame costs a driver lookup per uniform per pass.
  GLint locDownSrc = -1, locDownThreshold = -1, locDownKnee = -1;
  GLint locDownTexel = -1, locDownPrefilter = -1;
  GLint locUpSrc = -1, locUpTexel = -1;
  GLint locFinalHdr = -1, locFinalBloom = -1, locFinalExposure = -1;
  GLint locFinalBloomStrength = -1, locFinalTime = -1;
  GLint locFinalAberration = -1, locFinalVignette = -1;
  GLint locFinalGrain = -1, locFinalFlare = -1;
  GLint locFinalAspect = -1, locFinalShockCount = -1, locFinalShock = -1;
  GLint locFinalMotionBlur = -1;
  GLint locFinalHeatCount = -1, locFinalHeat = -1;
  GLint locFinalLensDirt = -1, locFinalSaturation = -1, locFinalContrast = -1;
  GLint locFinalLift = -1, locFinalSharpen = -1;
  GLint locPostHdr = -1, locPostDepth = -1, locPostViewProj = -1;
  GLint locPostInvViewProj = -1, locPostEye = -1, locPostRes = -1;
  GLint locPostTime = -1, locPostSsao = -1, locPostSsr = -1;
  GLint locPostSsaoRadius = -1, locPostSsrStrength = -1;
  GLint locPostNear = -1, locPostFar = -1, locPostDofFocus = -1;
  GLint locPostDofStrength = -1, locPostDofFar = -1;
  GLint locDsSrc = -1, locDsTexel = -1, locDsScale = -1;
};

inline GLuint CompileStage(GLenum type, const char *src, const char *label) {
  GLuint sh = glCreateShader(type);
  glShaderSource(sh, 1, &src, nullptr);
  glCompileShader(sh);
  GLint ok = 0;
  glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[2048];
    GLsizei n = 0;
    glGetShaderInfoLog(sh, (GLsizei)sizeof(log) - 1, &n, log);
    log[n < (GLsizei)sizeof(log) ? n : (GLsizei)sizeof(log) - 1] = 0;
    std::fprintf(stderr, "post: %s shader failed:\n%s\n", label, log);
    glDeleteShader(sh);
    return 0;
  }
  return sh;
}

inline GLuint BuildProgram(const char *frag, const char *label) {
  GLuint vs = CompileStage(GL_VERTEX_SHADER, kFullscreenVert, "fullscreen vert");
  GLuint fs = CompileStage(GL_FRAGMENT_SHADER, frag, label);
  if (!vs || !fs) return 0;
  GLuint prog = glCreateProgram();
  glAttachShader(prog, vs);
  glAttachShader(prog, fs);
  glBindAttribLocation(prog, 0, "aUnused"); // keeps core-profile validation quiet
  glLinkProgram(prog);
  glDeleteShader(vs);
  glDeleteShader(fs);
  GLint ok = 0;
  glGetProgramiv(prog, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[2048];
    GLsizei n = 0;
    glGetProgramInfoLog(prog, (GLsizei)sizeof(log) - 1, &n, log);
    log[n < (GLsizei)sizeof(log) ? n : (GLsizei)sizeof(log) - 1] = 0;
    std::fprintf(stderr, "post: %s program failed:\n%s\n", label, log);
    glDeleteProgram(prog);
    return 0;
  }
  return prog;
}

inline void Destroy(Pipeline &p);

inline void DestroyTargets(Pipeline &p) {
  if (p.msColorRb) glDeleteRenderbuffers(1, &p.msColorRb);
  if (p.msDepthRb) glDeleteRenderbuffers(1, &p.msDepthRb);
  if (p.msFbo) glDeleteFramebuffers(1, &p.msFbo);
  if (p.ssColorTex) glDeleteTextures(1, &p.ssColorTex);
  if (p.resolveFbo) glDeleteFramebuffers(1, &p.resolveFbo);
  if (p.resolveTex) glDeleteTextures(1, &p.resolveTex);
  p.msColorRb = p.msDepthRb = 0;
  p.ssColorTex = 0;
  p.msFbo = p.resolveFbo = p.resolveTex = 0;
  if (p.depthTex) glDeleteTextures(1, &p.depthTex);
  if (p.depthFbo) glDeleteFramebuffers(1, &p.depthFbo);
  if (p.postTex) glDeleteTextures(1, &p.postTex);
  if (p.postFbo) glDeleteFramebuffers(1, &p.postFbo);
  p.depthTex = p.depthFbo = p.postTex = p.postFbo = 0;
  p.postReady = false;
  p.msaaPath = false;
  p.ssaaPath = false;
  p.renderW = p.renderH = 0;
  for (int i = 0; i < Pipeline::kLevels; i++) {
    if (p.bloomTex[i]) glDeleteTextures(1, &p.bloomTex[i]);
    if (p.bloomFbo[i]) glDeleteFramebuffers(1, &p.bloomFbo[i]);
    p.bloomTex[i] = p.bloomFbo[i] = 0;
    p.bloomW[i] = p.bloomH[i] = 0;
  }
}

// Builds the HDR target and the bloom pyramid for the given size. Returns
// false (and leaves the pipeline disabled) when the driver cannot provide a
// complete half-float target; the caller then renders straight to the window.
inline bool AllocateTargets(Pipeline &p, int w, int h, int requestedSamples) {
  DestroyTargets(p);
  p.width = w > 0 ? w : 1;
  p.height = h > 0 ? h : 1;
  p.samples = 0;

  glGenTextures(1, &p.resolveTex);
  glBindTexture(GL_TEXTURE_2D, p.resolveTex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, p.width, p.height, 0, GL_RGBA,
               GL_FLOAT, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

  // The resolve target only carries colour; the scene's depth buffer belongs
  // to whichever target the scene actually draws into.
  glGenFramebuffers(1, &p.resolveFbo);
  glBindFramebuffer(GL_FRAMEBUFFER, p.resolveFbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         p.resolveTex, 0);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
    return false;

  glGenFramebuffers(1, &p.msFbo);
  glBindFramebuffer(GL_FRAMEBUFFER, p.msFbo);

  p.msaaPath = false;
  p.ssaaPath = false;
  p.renderW = p.width;
  p.renderH = p.height;
  p.samples = 1;
  p.requestedSamples = requestedSamples;
  if (requestedSamples > 1) {
    GLint maxSamples = 0;
    glGetIntegerv(GL_MAX_SAMPLES, &maxSamples);
    int samples = requestedSamples < maxSamples ? requestedSamples : maxSamples;
    for (; samples > 1 && !p.msaaPath; samples >>= 1) {
      glGenRenderbuffers(1, &p.msColorRb);
      glBindRenderbuffer(GL_RENDERBUFFER, p.msColorRb);
      glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_RGBA16F,
                                       p.width, p.height);
      glGenRenderbuffers(1, &p.msDepthRb);
      glBindRenderbuffer(GL_RENDERBUFFER, p.msDepthRb);
      glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples,
                                       GL_DEPTH_COMPONENT24, p.width, p.height);
      glBindFramebuffer(GL_FRAMEBUFFER, p.msFbo);
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                GL_RENDERBUFFER, p.msColorRb);
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                                GL_RENDERBUFFER, p.msDepthRb);
      if (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
        p.msaaPath = true;
        p.samples = samples;
      } else {
        glDeleteRenderbuffers(1, &p.msColorRb);
        glDeleteRenderbuffers(1, &p.msDepthRb);
        p.msColorRb = p.msDepthRb = 0;
      }
    }
  }
  if (!p.msaaPath) {
    // No hardware MSAA (driver refused it, or it was turned off): custom
    // supersampling. The scene is drawn into a half-float target at
    // ssaaScale times the linear resolution (scale^2 samples per display
    // pixel) and filtered down in End(), so edges stay smooth even with one
    // framebuffer sample. Scenes that want more than the default 2x raise
    // p.ssaaScale before calling Init().
    const int scale = p.ssaaScale >= 1 ? p.ssaaScale : 2;
    const int sw = p.width * scale, sh = p.height * scale;
    glGenTextures(1, &p.ssColorTex);
    glBindTexture(GL_TEXTURE_2D, p.ssColorTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, sw, sh, 0, GL_RGBA, GL_FLOAT,
                 nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenRenderbuffers(1, &p.msDepthRb);
    glBindRenderbuffer(GL_RENDERBUFFER, p.msDepthRb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, sw, sh);
    glBindFramebuffer(GL_FRAMEBUFFER, p.msFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           p.ssColorTex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                              GL_RENDERBUFFER, p.msDepthRb);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
      p.ssaaPath = true;
      p.renderW = sw;
      p.renderH = sh;
    } else {
      glDeleteTextures(1, &p.ssColorTex);
      glDeleteRenderbuffers(1, &p.msDepthRb);
      p.ssColorTex = 0;
      p.msDepthRb = 0;
    }
  }
  if (!p.msaaPath && !p.ssaaPath) {
    // Single-sample depth for the direct fallback (the buffer above, when
    // multisampled or supersampled, was already deleted with the failed try).
    glGenRenderbuffers(1, &p.msDepthRb);
    glBindRenderbuffer(GL_RENDERBUFFER, p.msDepthRb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, p.width,
                          p.height);
    // No antialiasing target: render straight into the resolve texture.
    glBindFramebuffer(GL_FRAMEBUFFER, p.msFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           p.resolveTex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                              GL_RENDERBUFFER, p.msDepthRb);
    p.samples = 1;
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
      return false;
  }

  // Bloom pyramid: half resolution upwards, six levels (down to a handful of
  // pixels at 480p, plenty of width for the glare tail at 4K).
  int bw = p.width / 2 > 0 ? p.width / 2 : 1;
  int bh = p.height / 2 > 0 ? p.height / 2 : 1;
  for (int i = 0; i < Pipeline::kLevels; i++) {
    p.bloomW[i] = bw > 0 ? bw : 1;
    p.bloomH[i] = bh > 0 ? bh : 1;
    glGenTextures(1, &p.bloomTex[i]);
    glBindTexture(GL_TEXTURE_2D, p.bloomTex[i]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, p.bloomW[i], p.bloomH[i], 0,
                 GL_RGBA, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, &p.bloomFbo[i]);
    glBindFramebuffer(GL_FRAMEBUFFER, p.bloomFbo[i]);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           p.bloomTex[i], 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
      return false;
    bw >>= 1;
    bh >>= 1;
    if (bw < 2) bw = 2;
    if (bh < 2) bh = 2;
  }

  // Screen-space pass targets: a sampleable depth resolve and an HDR output.
  p.postReady = false;
  glGenTextures(1, &p.depthTex);
  glBindTexture(GL_TEXTURE_2D, p.depthTex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, p.width, p.height, 0,
               GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glGenFramebuffers(1, &p.depthFbo);
  glBindFramebuffer(GL_FRAMEBUFFER, p.depthFbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D,
                         p.depthTex, 0);
  glDrawBuffer(GL_NONE);
  glReadBuffer(GL_NONE);
  bool postOk = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;

  glGenTextures(1, &p.postTex);
  glBindTexture(GL_TEXTURE_2D, p.postTex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, p.width, p.height, 0,
               GL_RGBA, GL_FLOAT, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glGenFramebuffers(1, &p.postFbo);
  glBindFramebuffer(GL_FRAMEBUFFER, p.postFbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         p.postTex, 0);
  postOk = postOk && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  if (!postOk) {
    if (p.depthTex) glDeleteTextures(1, &p.depthTex);
    if (p.depthFbo) glDeleteFramebuffers(1, &p.depthFbo);
    if (p.postTex) glDeleteTextures(1, &p.postTex);
    if (p.postFbo) glDeleteFramebuffers(1, &p.postFbo);
    p.depthTex = p.depthFbo = p.postTex = p.postFbo = 0;
  }
  p.postReady = postOk;

  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  return true;
}

inline bool Init(Pipeline &p, int w, int h, int samples = 4) {
  Destroy(p);
  if (!GLEW_VERSION_3_0) return false;
  p.progDown = BuildProgram(kDownFrag, "bloom downsample");
  p.progUp = BuildProgram(kUpFrag, "bloom upsample");
  p.progFinal = BuildProgram(kFinalFrag, "composite");
  p.progPost = BuildProgram(kPostFrag, "screen-space AO/SSR");
  p.progDownsample = BuildProgram(kDownsampleFrag, "supersample resolve");
  if (!p.progDown || !p.progUp || !p.progFinal || !p.progPost || !p.progDownsample) {
    Destroy(p);
    return false;
  }
  p.locDsSrc = glGetUniformLocation(p.progDownsample, "uSrc");
  p.locDsTexel = glGetUniformLocation(p.progDownsample, "uTexel");
  p.locDsScale = glGetUniformLocation(p.progDownsample, "uScale");
  p.locDownSrc = glGetUniformLocation(p.progDown, "uSrc");
  p.locDownThreshold = glGetUniformLocation(p.progDown, "uThreshold");
  p.locDownKnee = glGetUniformLocation(p.progDown, "uKnee");
  p.locDownTexel = glGetUniformLocation(p.progDown, "uTexel");
  p.locDownPrefilter = glGetUniformLocation(p.progDown, "uPrefilter");
  p.locUpSrc = glGetUniformLocation(p.progUp, "uSrc");
  p.locUpTexel = glGetUniformLocation(p.progUp, "uTexel");
  p.locFinalHdr = glGetUniformLocation(p.progFinal, "uHdr");
  p.locFinalBloom = glGetUniformLocation(p.progFinal, "uBloom");
  p.locFinalExposure = glGetUniformLocation(p.progFinal, "uExposure");
  p.locFinalBloomStrength = glGetUniformLocation(p.progFinal, "uBloomStrength");
  p.locFinalTime = glGetUniformLocation(p.progFinal, "uTime");
  p.locFinalAberration = glGetUniformLocation(p.progFinal, "uAberration");
  p.locFinalVignette = glGetUniformLocation(p.progFinal, "uVignette");
  p.locFinalGrain = glGetUniformLocation(p.progFinal, "uGrain");
  p.locFinalFlare = glGetUniformLocation(p.progFinal, "uFlare");
  p.locFinalAspect = glGetUniformLocation(p.progFinal, "uAspect");
  p.locFinalShockCount = glGetUniformLocation(p.progFinal, "uShockCount");
  p.locFinalShock = glGetUniformLocation(p.progFinal, "uShock[0]");
  p.locFinalMotionBlur = glGetUniformLocation(p.progFinal, "uMotionBlur");
  p.locFinalHeatCount = glGetUniformLocation(p.progFinal, "uHeatCount");
  p.locFinalHeat = glGetUniformLocation(p.progFinal, "uHeat[0]");
  p.locFinalLensDirt = glGetUniformLocation(p.progFinal, "uLensDirt");
  p.locFinalSaturation = glGetUniformLocation(p.progFinal, "uSaturation");
  p.locFinalContrast = glGetUniformLocation(p.progFinal, "uContrast");
  p.locFinalLift = glGetUniformLocation(p.progFinal, "uLift");
  p.locFinalSharpen = glGetUniformLocation(p.progFinal, "uSharpen");
  p.locPostHdr = glGetUniformLocation(p.progPost, "uHdr");
  p.locPostDepth = glGetUniformLocation(p.progPost, "uDepth");
  p.locPostViewProj = glGetUniformLocation(p.progPost, "uViewProj");
  p.locPostInvViewProj = glGetUniformLocation(p.progPost, "uInvViewProj");
  p.locPostEye = glGetUniformLocation(p.progPost, "uEyePos");
  p.locPostRes = glGetUniformLocation(p.progPost, "uRes");
  p.locPostTime = glGetUniformLocation(p.progPost, "uTime");
  p.locPostSsao = glGetUniformLocation(p.progPost, "uSsao");
  p.locPostSsr = glGetUniformLocation(p.progPost, "uSsr");
  p.locPostSsaoRadius = glGetUniformLocation(p.progPost, "uSsaoRadius");
  p.locPostSsrStrength = glGetUniformLocation(p.progPost, "uSsrStrength");
  p.locPostNear = glGetUniformLocation(p.progPost, "uNear");
  p.locPostFar = glGetUniformLocation(p.progPost, "uFar");
  p.locPostDofFocus = glGetUniformLocation(p.progPost, "uDofFocus");
  p.locPostDofStrength = glGetUniformLocation(p.progPost, "uDofStrength");
  p.locPostDofFar = glGetUniformLocation(p.progPost, "uDofFar");
  if (!p.emptyVao) glGenVertexArrays(1, &p.emptyVao);
  if (!p.fullscreenEbo) {
    // Indexed fullscreen triangle so every pass draws through the instanced
    // indexed path; the vertex shader still builds the triangle from gl_VertexID.
    glGenBuffers(1, &p.fullscreenEbo);
    static const unsigned int tri[3] = {0u, 1u, 2u};
    glBindVertexArray(p.emptyVao);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, p.fullscreenEbo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(tri), tri, GL_STATIC_DRAW);
    glBindVertexArray(0);
  }
  if (!AllocateTargets(p, w, h, samples)) {
    DestroyTargets(p);
    Destroy(p);
    return false;
  }
  p.ready = true;
  return true;
}

inline void Destroy(Pipeline &p) {
  DestroyTargets(p);
  if (p.progDown) glDeleteProgram(p.progDown);
  if (p.progUp) glDeleteProgram(p.progUp);
  if (p.progFinal) glDeleteProgram(p.progFinal);
  if (p.progPost) glDeleteProgram(p.progPost);
  if (p.progDownsample) glDeleteProgram(p.progDownsample);
  if (p.emptyVao) glDeleteVertexArrays(1, &p.emptyVao);
  if (p.fullscreenEbo) glDeleteBuffers(1, &p.fullscreenEbo);
  p.progDown = p.progUp = p.progFinal = p.progPost = p.progDownsample = 0;
  p.emptyVao = 0;
  p.fullscreenEbo = 0;
  p.ready = false;
  p.width = p.height = 0;
}

// Size the scene pass must draw into: larger than the window while the custom
// 2x supersampling path is active (no hardware MSAA).
inline int RenderWidth(const Pipeline &p) {
  return p.ssaaPath ? p.renderW : p.width;
}
inline int RenderHeight(const Pipeline &p) {
  return p.ssaaPath ? p.renderH : p.height;
}

// Binds the target the frame should be drawn into. Always binds something, so
// the caller can render normally and only has to ask End() to finish.
inline bool Begin(Pipeline &p, int w, int h) {
  if (!p.ready) return false;
  if (w != p.width || h != p.height) {
    if (!AllocateTargets(p, w, h, p.requestedSamples)) {
      p.ready = false;
      glBindFramebuffer(GL_FRAMEBUFFER, 0);
      return false;
    }
  }
  glBindFramebuffer(GL_FRAMEBUFFER, p.msFbo);
  glDisable(GL_SCISSOR_TEST);
  glViewport(0, 0, RenderWidth(p), RenderHeight(p));
  return true;
}

// Resolves, blooms and composites into the default framebuffer, then restores
// the state the HUD and the next frame expect.
inline void End(Pipeline &p, const Settings &s, float timeSeconds) {
  if (!p.ready) return;

  // ---- resolve into the sampleable HDR texture ----
  if (p.msaaPath) {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, p.msFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, p.resolveFbo);
    glBlitFramebuffer(0, 0, p.width, p.height, 0, 0, p.width, p.height,
                      GL_COLOR_BUFFER_BIT, GL_NEAREST);
  } else if (p.ssaaPath) {
    // Filter the supersampled frame down into the HDR resolve texture. A
    // LINEAR blit averages exactly the 2x2 block at scale 2; higher scales go
    // through the tent-filter pass so every sample is used.
    if (p.ssaaScale <= 2) {
      glBindFramebuffer(GL_READ_FRAMEBUFFER, p.msFbo);
      glBindFramebuffer(GL_DRAW_FRAMEBUFFER, p.resolveFbo);
      glBlitFramebuffer(0, 0, p.renderW, p.renderH, 0, 0, p.width, p.height,
                        GL_COLOR_BUFFER_BIT, GL_LINEAR);
    } else {
      glBindFramebuffer(GL_FRAMEBUFFER, p.resolveFbo);
      glViewport(0, 0, p.width, p.height);
      glUseProgram(p.progDownsample);
      glActiveTexture(GL_TEXTURE0);
      glBindTexture(GL_TEXTURE_2D, p.ssColorTex);
      glUniform1i(p.locDsSrc, 0);
      glUniform2f(p.locDsTexel, 1.0f / (float)p.renderW, 1.0f / (float)p.renderH);
      glUniform1f(p.locDsScale, (float)p.ssaaScale);
      glBindVertexArray(p.emptyVao);
      glDrawElementsInstanced(GL_TRIANGLES, 3, GL_UNSIGNED_INT, nullptr, 1);
    }
  }
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_BLEND);
  glDisable(GL_CULL_FACE);
  glDisable(GL_SCISSOR_TEST);
  glDepthMask(GL_FALSE);

  // ---- ray-marched SSAO and SSR on the resolved frame ----
  GLuint sceneSrc = p.resolveTex;
  if ((s.ssao || s.ssr) && p.postReady) {
    // Resolve the depth buffer into a sampleable texture. The scene depth is
    // still in msFbo (multisampled or 2x supersampled); a NEAREST depth blit
    // brings it to the display resolution.
    glBindFramebuffer(GL_READ_FRAMEBUFFER, p.msFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, p.depthFbo);
    glBlitFramebuffer(0, 0, p.renderW, p.renderH, 0, 0, p.width, p.height,
                      GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, p.postFbo);
    glViewport(0, 0, p.width, p.height);
    glDisable(GL_SCISSOR_TEST);
    glUseProgram(p.progPost);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, p.resolveTex);
    glUniform1i(p.locPostHdr, 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, p.depthTex);
    glUniform1i(p.locPostDepth, 1);
    glActiveTexture(GL_TEXTURE0);
    glUniformMatrix4fv(p.locPostViewProj, 1, GL_FALSE, s.viewProj);
    glUniformMatrix4fv(p.locPostInvViewProj, 1, GL_FALSE, s.invViewProj);
    glUniform3f(p.locPostEye, s.eye[0], s.eye[1], s.eye[2]);
    glUniform2f(p.locPostRes, (float)p.width, (float)p.height);
    glUniform1f(p.locPostTime, timeSeconds);
    glUniform1f(p.locPostSsao, s.ssao ? 1.0f : 0.0f);
    glUniform1f(p.locPostSsr, s.ssr ? 1.0f : 0.0f);
    glUniform1f(p.locPostSsaoRadius, s.ssaoRadius);
    glUniform1f(p.locPostSsrStrength, s.ssrStrength);
    glUniform1f(p.locPostNear, s.nearPlane);
    glUniform1f(p.locPostFar, s.farPlane);
    glUniform1f(p.locPostDofFocus, s.dofFocus);
    glUniform1f(p.locPostDofStrength, s.dofStrength);
    glUniform1f(p.locPostDofFar, s.dofFar);
    glBindVertexArray(p.emptyVao);
    glDrawElementsInstanced(GL_TRIANGLES, 3, GL_UNSIGNED_INT, nullptr, 1);
    sceneSrc = p.postTex;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
  }

  // ---- bloom: thresholded downsample chain ----
  glUseProgram(p.progDown);
  glActiveTexture(GL_TEXTURE0);
  glUniform1i(p.locDownSrc, 0);
  glUniform1f(p.locDownThreshold, s.threshold);
  glUniform1f(p.locDownKnee, s.knee);
  glBindVertexArray(p.emptyVao);
  for (int i = 0; i < Pipeline::kLevels; i++) {
    glBindFramebuffer(GL_FRAMEBUFFER, p.bloomFbo[i]);
    glViewport(0, 0, p.bloomW[i], p.bloomH[i]);
    glBindTexture(GL_TEXTURE_2D, i == 0 ? sceneSrc : p.bloomTex[i - 1]);
    const int srcW = i == 0 ? p.width : p.bloomW[i - 1];
    const int srcH = i == 0 ? p.height : p.bloomH[i - 1];
    glUniform2f(p.locDownTexel, 1.0f / (float)srcW, 1.0f / (float)srcH);
    glUniform1i(p.locDownPrefilter, i == 0 ? 1 : 0);
    glDrawElementsInstanced(GL_TRIANGLES, 3, GL_UNSIGNED_INT, nullptr, 1);
  }

  // ---- bloom: tent upsample, accumulated additively ----
  glUseProgram(p.progUp);
  glUniform1i(p.locUpSrc, 0);
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE);
  for (int i = Pipeline::kLevels - 1; i > 0; i--) {
    glBindFramebuffer(GL_FRAMEBUFFER, p.bloomFbo[i - 1]);
    glViewport(0, 0, p.bloomW[i - 1], p.bloomH[i - 1]);
    glBindTexture(GL_TEXTURE_2D, p.bloomTex[i]);
    glUniform2f(p.locUpTexel, 1.0f / (float)p.bloomW[i],
                1.0f / (float)p.bloomH[i]);
    glDrawElementsInstanced(GL_TRIANGLES, 3, GL_UNSIGNED_INT, nullptr, 1);
  }
  glDisable(GL_BLEND);

  // ---- composite ----
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glViewport(0, 0, p.width, p.height);
  glUseProgram(p.progFinal);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, sceneSrc);
  glUniform1i(p.locFinalHdr, 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, p.bloomTex[0]);
  glUniform1i(p.locFinalBloom, 1);
  glActiveTexture(GL_TEXTURE0);
  glUniform1f(p.locFinalExposure, s.exposure);
  glUniform1f(p.locFinalBloomStrength, s.bloom);
  glUniform1f(p.locFinalTime, timeSeconds);
  glUniform1f(p.locFinalAberration, s.aberration);
  glUniform1f(p.locFinalVignette, s.vignette);
  glUniform1f(p.locFinalGrain, s.grain);
  glUniform1f(p.locFinalFlare, s.flare);
  glUniform1f(p.locFinalAspect, (float)p.width / (float)(p.height > 0 ? p.height : 1));
  const int shockCount = s.shockCount < 0 ? 0 : (s.shockCount > 8 ? 8 : s.shockCount);
  glUniform1i(p.locFinalShockCount, shockCount);
  if (shockCount > 0)
    glUniform4fv(p.locFinalShock, shockCount, &s.shock[0][0]);
  const int heatCount = s.heatCount < 0 ? 0 : (s.heatCount > 8 ? 8 : s.heatCount);
  glUniform1i(p.locFinalHeatCount, heatCount);
  if (heatCount > 0)
    glUniform4fv(p.locFinalHeat, heatCount, &s.heat[0][0]);
  glUniform2f(p.locFinalMotionBlur, s.blurX, s.blurY);
  glUniform1f(p.locFinalLensDirt, s.lensDirt);
  glUniform1f(p.locFinalSaturation, s.saturation);
  glUniform1f(p.locFinalContrast, s.contrast);
  glUniform3f(p.locFinalLift, s.lift[0], s.lift[1], s.lift[2]);
  glUniform1f(p.locFinalSharpen, s.sharpen);
  glDrawElementsInstanced(GL_TRIANGLES, 3, GL_UNSIGNED_INT, nullptr, 1);
  glBindVertexArray(0);

  glDepthMask(GL_TRUE);
  glEnable(GL_DEPTH_TEST);
  glEnable(GL_CULL_FACE);
  glEnable(GL_SCISSOR_TEST);
}

} // namespace postproc
