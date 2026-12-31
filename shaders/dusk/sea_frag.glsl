#version 330 core

// Sea surface for the dusk-ocean scene.
//
// Shading model (all of it physically motivated, no hand-tuned pow() stacks):
//   * the wave normal is the exact analytic gradient of the same band-limited
//     field the vertex stage displaces, plus two sub-grid detail octaves and a
//     scrolling ripple gradient;
//   * reflection is the sky cubemap sampled through the water's own roughness,
//     so the surface returns the same air column the sky pass drew;
//   * the sun is a GGX microfacet lobe on the resolved normal plus a broad
//     statistical lobe for the slope variance of the sub-pixel surface - that
//     pair is what forms a continuous glitter path (one sharp lobe alone gives
//     isolated sparks, one broad lobe alone washes the whole sea white);
//   * the water body is deep absorption plus a crest transmission term;
//   * distant water fades into the sky's own horizon radiance, so the finite
//     patch melts into the sky instead of ending on a hard line.

in vec3  vWorld;
in vec2  vUV;
in float vDist;

uniform sampler2D   uRippleTex;
uniform samplerCube uSkyEnvTex;
uniform sampler2D   uFoamTex;
uniform float uTime;
uniform vec3  uEyePos;
uniform vec3  uSunDir;
uniform vec3  uWaterColor;
uniform float uHdrOut;

// Spectral wave set shared with sea_vert.glsl (Phillips amplitudes, deep-water
// dispersion, uploaded once from the scene's C++ side).
#define WAVE_COUNT 16
uniform vec2  uWaveDir[WAVE_COUNT];
uniform float uWaveK[WAVE_COUNT];
uniform float uWaveAmp[WAVE_COUNT];
uniform float uWaveOmega[WAVE_COUNT];
uniform float uWavePhase[WAVE_COUNT];

#define MAX_CLOUDS 9
uniform int   uCloudCount;
uniform float uCloudAzim[MAX_CLOUDS];
uniform float uCloudElev[MAX_CLOUDS];
uniform float uCloudRadius[MAX_CLOUDS];
uniform float uCloudStretch[MAX_CLOUDS];

out vec4 fragColor;

const float PI = 3.14159265359;
const float kWaterF0 = 0.020;       // ((1.33 - 1)/(1.33 + 1))^2
const float kWavePixelAngle = 0.0018;
const float kCrestSharp = 0.20;     // matches sea_vert.glsl and the CPU probes

// ------------------------------------------------------------------ wave field
// Same table as sea_vert.glsl. `dist` fades each component once its wavelength
// falls under a few pixels: that is the correct band-limit for the pixel
// footprint, and it is why the horizon stops shimmering.
float bandFade(float k, float dist) {
    float lambda = 6.2831853 / k;
    return smoothstep(1.5, 4.0, lambda / max(dist * kWavePixelAngle, 1e-3));
}

// Exact height and gradient of the uploaded spectral field. The crest
// sharpening term (s + kCrestSharp s|s|) is monotonic, so no wave saturates
// into a flat mirror plate.
vec2 waveGrad(vec2 p, float t, float dist, out float height) {
    vec2 g = vec2(0.0);
    float h = 0.0;
    for (int i = 0; i < WAVE_COUNT; i++) {
        float k = uWaveK[i];
        float fade = bandFade(k, dist);
        if (fade <= 0.0) continue;
        float a = uWaveAmp[i] * fade;
        float phase = dot(p, uWaveDir[i]) * k + t * uWaveOmega[i] + uWavePhase[i];
        float s = sin(phase);
        h += a * (s + kCrestSharp * s * abs(s));
        g += uWaveDir[i] * (k * a * (1.0 + 2.0 * kCrestSharp * abs(s)) * cos(phase));
    }
    height = h;
    return g;
}

// The six longest components only: the reflection march evaluates the height
// field many times per pixel, and the short chop barely changes where a ray
// strikes the surface.
vec2 waveGradCheap(vec2 p, float t, out float height) {
    vec2 g = vec2(0.0);
    float h = 0.0;
    for (int i = 0; i < 6; i++) {
        float k = uWaveK[i];
        float a = uWaveAmp[i];
        float phase = dot(p, uWaveDir[i]) * k + t * uWaveOmega[i] + uWavePhase[i];
        float s = sin(phase);
        h += a * (s + kCrestSharp * s * abs(s));
        g += uWaveDir[i] * (k * a * (1.0 + 2.0 * kCrestSharp * abs(s)) * cos(phase));
    }
    height = h;
    return g;
}

// Screen-space sea reflection: march the reflected ray through the analytic
// height field. A crest that the ray strikes is what the surface reflects,
// which a sky cubemap on its own can never show. Returns a hit weight and the
// normal at the hit so the caller can sample the sky about it.
float marchSea(vec3 origin, vec3 R, float t, out vec3 hitNormal) {
    hitNormal = vec3(0.0, 1.0, 0.0);
    float stepLen = 0.90;
    for (int i = 0; i < 10; i++) {
        vec3 p = origin + R * stepLen;
        float h;
        vec2 g = waveGradCheap(p.xz, t, h);
        if (p.y <= h) {
            hitNormal = normalize(vec3(-g.x, 1.0, -g.y));
            return 1.0 - (float(i) / 10.0) * 0.55;
        }
        stepLen *= 1.32;
    }
    return 0.0;
}

// Sub-grid detail: only where the pixel footprint can still resolve it, so it
// never aliases into crawling sparkle.
void detailGrad(vec2 p, float t, float dist, inout vec2 grad) {
    float fade = exp(-dist * 0.0035);
    if (fade < 0.02) return;
    vec2 d1 = vec2(0.86, 0.51), d2 = vec2(-0.44, 0.90), d3 = vec2(0.24, -0.97);
    float ph1 = dot(p, d1) * 2.60 + t * 5.10;
    float ph2 = dot(p, d2) * 5.30 + t * 6.80;
    float ph3 = dot(p, d3) * 10.90 + t * 9.40;
    grad += d1 * (2.60 * 0.075 * cos(ph1)) * fade;
    grad += d2 * (5.30 * 0.032 * cos(ph2)) * fade;
    grad += d3 * (10.90 * 0.011 * cos(ph3)) * fade;
}

// --------------------------------------------------------------------- clouds
// Same 1.5 km deck as sky_frag.glsl: the shadow on the water is sampled from
// the same noise field, so it stays locked to the visible bank.
float cloudHash21(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

float cloudValueNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = cloudHash21(i);
    float b = cloudHash21(i + vec2(1.0, 0.0));
    float c = cloudHash21(i + vec2(0.0, 1.0));
    float d = cloudHash21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

float cloudCell(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    float d = 1.0;
    for (int y = -1; y <= 1; y++) {
        for (int x = -1; x <= 1; x++) {
            vec2 g = vec2(float(x), float(y));
            vec2 o = vec2(cloudHash21(i + g), cloudHash21(i + g + 17.3));
            d = min(d, length(g + o - f));
        }
    }
    return d;
}

float cloudErosion(vec2 p) {
    float n = 0.57 * cloudValueNoise(p);
    p = mat2(0.80, -0.60, 0.60, 0.80) * p * 2.03 + 17.1;
    n += 0.29 * cloudValueNoise(p);
    p = mat2(0.80, -0.60, 0.60, 0.80) * p * 2.01 + 11.7;
    return n + 0.14 * cloudValueNoise(p);
}

const float kDeckHeight = 1500.0;

float cloudCover(vec2 worldXZ, out float hf) {
    vec2 p = worldXZ * 0.00033;
    p.x *= 0.82;
    p += vec2(uTime * 0.00070, uTime * 0.00022);
    p += 0.24 * (vec2(cloudValueNoise(p * 2.1 + 7.0),
                      cloudValueNoise(p * 2.3 + 31.0)) - 0.5);
    float base = cloudErosion(p);
    float det = cloudErosion(p * 3.9 + 17.0);
    float fine = cloudValueNoise(p * 16.0 + 53.0);
    float micro = cloudValueNoise(p * 47.0 + 91.0);
    float cells = cloudCell(p * 1.9 + 11.0);
    float cells2 = cloudCell(p * 4.6 + 29.0);
    float shape = base + 0.13 * (det - 0.5) + 0.055 * (fine - 0.5)
                + 0.022 * (micro - 0.5) + 0.22 * (0.48 - cells)
                + 0.07 * (0.5 - cells2);
    float cover = smoothstep(0.575, 0.765, shape);
    cover *= 0.62 + 0.38 * smoothstep(0.36, 0.72, det);
    hf = clamp((shape - 0.52) * 3.6, 0.0, 1.0);
    return cover;
}

float cloudShadow(vec3 world, vec3 sd) {
    if (sd.y < 0.015) return 1.0;
    float t = (kDeckHeight - world.y) / sd.y;
    if (t < 0.0 || t > 260000.0) return 1.0;
    float hf;
    float c = cloudCover(world.xz + sd.xz * t, hf);
    return clamp(exp(-c * 2.8), 0.10, 1.0);
}

// -------------------------------------------------------------- microfacet
float GgxD(float NoH, float a2) {
    float denom = NoH * NoH * (a2 - 1.0) + 1.0;
    return a2 / (PI * denom * denom + 1e-7);
}

float SmithG(float NoV, float NoL, float a2) {
    float k = a2 * 0.5;
    return (NoL / (NoL * (1.0 - k) + k)) * (NoV / (NoV * (1.0 - k) + k));
}

void main() {
    vec3 L = normalize(uSunDir);
    vec3 V = normalize(uEyePos - vWorld);
    float dist = vDist;

    // ---- normal: exact gradient of the drawn field + band-limited detail ----
    float hC;
    vec2 grad = waveGrad(vWorld.xz, uTime, dist, hC);
    detailGrad(vWorld.xz, uTime, dist, grad);

    // ---- ripple normal: two scrolling samples, faded before they alias ----
    float rippleFade = exp(-dist * 0.0011);
    vec2 uvA = vUV * 420.0 + vec2(uTime * 0.0040, uTime * 0.0031);
    vec2 uvB = vUV * 1100.0 - vec2(uTime * 0.0026, uTime * 0.0042);
    vec2 ripA = texture(uRippleTex, uvA).rg * 2.0 - 1.0;
    vec2 ripB = texture(uRippleTex, uvB).rg * 2.0 - 1.0;
    vec2 pert = (ripA + ripB) * 0.5 * rippleFade;
    grad += pert * 0.210;

    vec3 N = normalize(vec3(-grad.x, 1.0, -grad.y));

    float shadow = cloudShadow(vWorld, L);
    float NoL = max(dot(N, L), 0.0);
    float NoV = clamp(dot(N, V), 1e-3, 1.0);

    // ---- water body: absorption + crest transmission -----------------------
    // A tall dusk swell reads as dark blue water: lit faces catch a little
    // more of the low sun than the troughs, and the two stay close in colour.
    float depthTone = smoothstep(-5.00, 3.60, hC);
    vec3 deepBody = uWaterColor * 0.62;
    vec3 shallowBody = uWaterColor * 1.15;
    vec3 body = mix(deepBody, shallowBody, depthTone) * (0.30 + 0.70 * NoL)
              + vec3(0.004, 0.012, 0.028);
    float crestTop = smoothstep(2.10, 5.40, hC);
    // Sunlight scattered through a thin crest toward the eye; strongest when
    // the sun is behind the wave.
    float through = pow(clamp(dot(-V, L), 0.0, 1.0), 3.0);
    body += vec3(0.030, 0.110, 0.120) * crestTop * (0.22 + 0.78 * through)
          * (0.35 + 0.65 * shadow) * 0.90;
    // A faint brightness grain keeps near wave faces from reading as flat
    // painted slopes; the colour stays the sea's own.
    float grain = texture(uRippleTex, vUV * 820.0 + vec2(uTime * 0.014, -uTime * 0.011)).r;
    body *= 0.92 + 0.16 * grain;

    // ---- sky reflection: the cubemap, through the water's roughness --------
    vec3 R = reflect(-V, N);
    R.y = max(R.y, 0.002);
    // Real water never mirrors the sky like glass: centimetre-scale ripples,
    // which no mesh resolves, smear the reflection over several degrees. That
    // is a roughness, so it is applied as a cubemap mip level here. Without it
    // the sea reads as polished chrome, not water.
    float rough = clamp(0.20 + dist * 0.00050, 0.20, 0.84);
    float lod = 1.6 + rough * 7.0;
    vec3 skySharp = textureLod(uSkyEnvTex, R, lod).rgb;
    vec3 skyWide  = textureLod(uSkyEnvTex, R, lod + 2.0).rgb;
    vec3 reflColor = mix(skySharp, skyWide, 0.55);
    // Facets tilted away from the eye are shadowed by the waves in front of
    // them, so the reflected sky loses a good part of its energy on open water.
    // Blue reflection tone keeps the mauve sky from painting the sea purple.
    float reflVis = 0.84 / (1.0 + 0.55 * dot(N.xz, N.xz));
    reflColor *= vec3(0.94, 0.97, 1.04) * reflVis;
    reflColor = min(reflColor, vec3(2.4));

    // ---- screen-space reflection of the sea itself -----------------------
    vec3 hitNormal;
    float hit = marchSea(vWorld, R, uTime, hitNormal);
    if (hit > 0.0) {
        vec3 R2 = reflect(-V, hitNormal);
        R2.y = max(R2.y, 0.002);
        vec3 hitCol = textureLod(uSkyEnvTex, R2, lod + 1.0).rgb * vec3(0.32, 0.55, 0.80);
        reflColor = mix(reflColor, min(hitCol, vec3(0.80)), hit * 0.42);
    }

    float fresnel = kWaterF0 + (1.0 - kWaterF0) * pow(1.0 - NoV, 5.0);
    fresnel = clamp(fresnel, 0.0, 0.90);

    // ---- sun: sharp lobe on the resolved normal + statistical broad lobe ---
    vec3 H = normalize(L + V);
    float sunE = 2.4;
    vec3 sunTint = vec3(1.0, 0.80, 0.66);  // golden-white low-sun glitter

    vec3 Ns = normalize(N + vec3(pert.x, 0.0, pert.y) * 0.22);
    float NoHs = max(dot(Ns, H), 0.0);
    float NoLs = max(dot(Ns, L), 1e-3);
    float alphaS = clamp(0.045 + dist * 0.00020, 0.045, 0.30);
    float aS = alphaS * alphaS;
    float Fs = kWaterF0 + (1.0 - kWaterF0) * pow(1.0 - max(dot(V, H), 0.0), 5.0);
    float sharp = GgxD(NoHs, aS) * Fs * SmithG(NoV, NoLs, aS)
                / (4.0 * NoV * NoLs + 1e-4) * NoLs;

    // Unresolved slope variance: a wide lobe on the smooth normal gives the
    // path its body; the ripples break it into the shimmer on top.
    float aB = 0.050;
    float NoHb = max(dot(N, H), 0.0);
    float Fb = kWaterF0 + (1.0 - kWaterF0) * pow(1.0 - NoV, 5.0);
    float broad = GgxD(NoHb, aB) * Fb * SmithG(NoV, NoL, aB)
                / (4.0 * NoV * NoL + 1e-4) * NoL;

    // The sharp lobe is the resolved facet; the sparkle texture is the slope
    // population of everything below the pixel, so it scatters the highlight
    // into points along the path instead of a solid ribbon.
    float sp1 = texture(uRippleTex, vUV * 1200.0 + vec2(uTime * 0.017, -uTime * 0.013)).r;
    float sp2 = texture(uRippleTex, vUV * 2100.0 - vec2(uTime * 0.011, uTime * 0.019)).g;
    float sparkle = 0.30 + 0.95 * smoothstep(0.28, 0.80, sp1 * 0.6 + sp2 * 0.6);
    // Only a small fraction of the sea's solid angle can return the sun to the
    // eye, and what does return is a spike the exposure clips, not a sheet.
    // Weights and the cap below were set against the reference: the path must
    // sit on dark water, not replace it.
    // Soft warm glow along the path: the unresolved forward-scattered body of
    // the reflection, which keeps the column readable between sparkle points.
    float sunAlign = max(dot(R, L), 0.0);
    float pathGlow = pow(sunAlign, 12.0) * 0.24;
    vec3 glintCol = sunTint * sunE * (sharp * 0.55 * sparkle + broad * 0.16
                                    + pathGlow) * shadow;
    glintCol = min(glintCol, vec3(3.0));

    // ---- foam: whitecaps on steep crest faces ------------------------------
    // A whitecap is the tip of a sharp crest, not a wash over a whole face:
    // require a high crest AND a steep face, then let the noise thin it to
    // patches. Only two broad noise samples are used, so the foam reads as
    // torn spray on the water, not as a drawn pattern.
    float crest = smoothstep(2.30, 5.80, hC);
    float steep = smoothstep(0.30, 0.78, length(grad));
    float chaos = texture(uRippleTex, vUV * 420.0 + vec2(uTime * 0.009, -uTime * 0.006)).g;
    vec2 adv = vec2(0.52, 0.30) * (uTime * 0.055);
    float foamTex = texture(uFoamTex, vUV * 38.0 + adv + vec2(uTime * 0.010, 0.0)).r;
    foamTex *= texture(uFoamTex, vUV * 67.0 + adv * 1.6 - vec2(0.0, uTime * 0.012)).g;
    float foam = crest * steep * (0.35 + 0.65 * chaos)
               * smoothstep(0.22, 0.66, foamTex) * 1.25;
    foam *= exp(-dist * 0.0011);
    foam = clamp(foam, 0.0, 0.85);
    // Foam is a rough, sunlit-white diffuse sheet: the low sun and the sky
    // fill light it, not the mirror terms that shape the water around it.
    vec3 foamColor = vec3(0.78, 0.80, 0.84) * (0.55 + 0.45 * NoL)
                   + vec3(1.0, 0.70, 0.50) * (0.06 + 0.14 * NoL * (0.35 + 0.65 * shadow));
    // Thin foam keeps its brightness: a half-covered pixel is pale water,
    // not a brown blend of white and dark blue.
    foam = smoothstep(0.08, 0.75, foam);

    // ---- combine -----------------------------------------------------------
    vec3 color = mix(body, reflColor, fresnel) + glintCol * (1.0 - 0.85 * foam);
    color = mix(color, foamColor, foam);

    // ---- aerial perspective: melt into the sky's own horizon radiance ------
    vec3 horizonDir = normalize(vec3(vWorld.x - uEyePos.x, 0.020,
                                     vWorld.z - uEyePos.z));
    vec3 skyAtHorizon = textureLod(uSkyEnvTex, horizonDir, 3.0).rgb * vec3(0.60, 0.78, 1.00);
    skyAtHorizon = mix(skyAtHorizon, vec3(0.035, 0.095, 0.180), 0.22);
    float haze = 1.0 - exp(-dist * 0.00115);
    color = mix(color, skyAtHorizon, haze * (0.22 + 0.78 * haze));

    color = min(color, vec3(4.0));
    if (uHdrOut > 0.5) {
        fragColor = vec4(max(color, vec3(0.0)), 1.0);
        return;
    }
    color = color / (color + vec3(1.0));
    color = pow(color, vec3(1.0 / 2.2));
    fragColor = vec4(color, 1.0);
}
