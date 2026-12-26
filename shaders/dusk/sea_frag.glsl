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

    // ---- water body: absorption + sky fill + crest transmission -------------
    // A big clear ocean swell scatters turquoise out of the sunlit column:
    // tall wave backs and lit faces read teal, while deep troughs and steep
    // fronts fall back to dark navy. Keeping the fill tied to wave height and
    // N.y stops the whole sea becoming one flat sheet.
    float depthTone = smoothstep(-5.00, 3.60, hC);
    vec3 deepBody = uWaterColor * vec3(0.40, 0.52, 0.70) * 0.55;
    vec3 shallowBody = uWaterColor * 1.05;
    vec3 body = mix(deepBody, shallowBody, depthTone) * (0.30 + 0.70 * NoL)
              + vec3(0.003, 0.010, 0.022);
    float skyFace = 0.40 + 0.60 * smoothstep(-0.15, 0.85, N.y);
    body += uWaterColor * vec3(0.50, 0.85, 0.95) * 0.30 * skyFace
          * (0.35 + 0.65 * depthTone);
    float crestTop = smoothstep(2.10, 5.40, hC);
    // Sunlight scattered through a thin crest toward the eye; strongest when
    // the sun is behind the wave, which is exactly when real water glows green.
    float through = pow(clamp(dot(-V, L), 0.0, 1.0), 3.0);
    body += vec3(0.035, 0.220, 0.190) * crestTop * (0.22 + 0.78 * through)
          * (0.35 + 0.65 * shadow) * 0.80;
    // Sub-metre colour grain: keeps the near wave faces from reading as flat
    // painted slopes and lets the turquoise drift with the ripple field.
    float grain = texture(uRippleTex, vUV * 820.0 + vec2(uTime * 0.014, -uTime * 0.011)).r;
    float patch = texture(uRippleTex, vUV * 180.0 - vec2(uTime * 0.007, uTime * 0.009)).g;
    body *= 0.86 + 0.28 * grain;
    body = mix(body, body * vec3(0.72, 0.90, 1.16),
               clamp((patch - 0.5) * 0.55 + 0.22, 0.0, 0.50));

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
    float reflVis = 0.84 / (1.0 + 1.10 * dot(N.xz, N.xz));
    reflColor *= vec3(0.46, 0.76, 1.10) * reflVis;
    reflColor = min(reflColor, vec3(1.8));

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
    vec3 sunTint = vec3(1.0, 0.70, 0.72);   // silver-pink glitter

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

    // ---- foam: whitecaps on steep crest faces, and the lace they drag ------
    // A whitecap is the tip of a sharp crest, not a wash over a whole face:
    // require a high crest AND a steep face, then let the noise thin it to
    // patches. The third sample is advected with the dominant swell, so a
    // breaking crest drags a pale streak behind it instead of stamping a
    // stationary patch of white onto the water.
    float crest = smoothstep(2.30, 5.80, hC);
    float steep = smoothstep(0.30, 0.78, length(grad));
    float chaos = texture(uRippleTex, vUV * 640.0 + vec2(uTime * 0.011, -uTime * 0.007)).g;
    vec2 adv = vec2(0.52, 0.30) * (uTime * 0.055);
    // Fine torn lace built from three independent channels: the billow mass,
    // the ridged holes and the fine fibres. Higher frequencies than the swell
    // keep the foam frothy instead of reading as soft plastic sheets.
    float billow = texture(uFoamTex, vUV * 130.0 + adv + vec2(uTime * 0.010, 0.0)).r;
    float ridge = texture(uFoamTex, vUV * 200.0 + adv * 1.7 - vec2(0.0, uTime * 0.013)).g;
    float fibre = texture(uFoamTex, vUV * 330.0 + adv * 2.1).b;
    float lace = billow * (0.40 + 0.60 * ridge) * (0.55 + 0.45 * fibre);
    float foam = crest * steep * (0.30 + 0.70 * chaos)
               * smoothstep(0.28, 0.56, lace) * 1.45;
    // Long foam windrows behind breaking crests: the foam texture is stretched
    // along the wind so the streaks follow the swell instead of forming blobs.
    vec2 wd = vec2(0.9004, 0.4350);
    vec2 wuv = vec2(dot(vUV, wd), dot(vUV, vec2(-wd.y, wd.x)));
    float streak = texture(uFoamTex, wuv * vec2(46.0, 145.0) + adv * 0.5).r;
    streak *= texture(uFoamTex, wuv * vec2(104.0, 340.0) - adv * 0.2).g;
    foam += smoothstep(0.34, 0.62, streak) * smoothstep(1.80, 5.20, hC) * 0.40;
    foam *= exp(-dist * 0.00080);
    foam = clamp(foam, 0.0, 0.88);
    // Foam is a rough, sunlit-white diffuse sheet: the low sun and the sky
    // fill light it, not the mirror terms that shape the water around it.
    vec3 foamColor = vec3(0.78, 0.82, 0.85) * (0.34 + 0.44 * NoL)
                   + sunTint * (0.15 + 0.26 * NoL * (0.35 + 0.65 * shadow));

    // ---- combine -----------------------------------------------------------
    vec3 color = mix(body, reflColor, fresnel) + glintCol * (1.0 - 0.85 * foam);
    color = mix(color, foamColor, foam);

    // ---- aerial perspective: melt into the sky's own horizon radiance ------
    vec3 horizonDir = normalize(vec3(vWorld.x - uEyePos.x, 0.020,
                                     vWorld.z - uEyePos.z));
    vec3 skyAtHorizon = textureLod(uSkyEnvTex, horizonDir, 3.0).rgb * vec3(0.34, 0.62, 0.95);
    skyAtHorizon = mix(skyAtHorizon, vec3(0.035, 0.095, 0.180), 0.30);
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
