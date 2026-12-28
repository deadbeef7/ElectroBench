#version 300 es
// Android GLES 3.00 port of master shaders/lain/sky_frag.glsl.
precision highp float;
precision highp int;

// Sky for the power-line corridor at amber dusk.
//
// The previous version was an analytic gradient plus a cirrus field built from
// dir.xz/dir.y, which produced the hard horizontal bands across the whole sky.
// This is a physically integrated Rayleigh + Mie atmosphere (single scattering
// with a multiple-scattering fill), the real 0.266-degree sun with limb
// darkening, and a perspective-correct cumulus layer lit by the same
// transmittance the sky uses. The material shader duplicates the coefficient
// block so objects, haze and reflections stay consistent with this sky.

in vec3 vDir;

out vec4 fragColor;

uniform vec3  uEyePos;
uniform vec3  uSunDir;
uniform float uTime;
uniform float uHdrOut;

const float PI = 3.14159265359;

// ---------------------------------------------------------------- atmosphere
const float kRg = 6360000.0;
const float kRa = 6420000.0;
const float kHr = 8000.0;
const float kHm = 1200.0;
const vec3  kBetaR = vec3(5.802e-6, 13.558e-6, 33.1e-6);
const vec3  kBetaM = vec3(3.996e-6);
const float kBetaMExt = 4.44e-6;
const float kSunI = 2.90;
const float kSunAngularRadius = 0.02000; // ~1.15 deg, a clearly visible sun disc

float atmosphereExit(vec3 pos, vec3 dir) {
    float b = dot(pos, dir);
    float c = dot(pos, pos) - kRa * kRa;
    float disc = b * b - c;
    if (disc < 0.0) return -1.0;
    return -b + sqrt(disc);
}

float groundHit(vec3 pos, vec3 dir) {
    float b = dot(pos, dir);
    float c = dot(pos, pos) - kRg * kRg;
    float disc = b * b - c;
    if (disc < 0.0) return -1.0;
    float t = -b - sqrt(disc);
    return t > 0.0 ? t : -1.0;
}

vec2 opticalDepth(vec3 pos, vec3 dir, int steps) {
    float tMax = atmosphereExit(pos, dir);
    if (tMax <= 0.0) return vec2(0.0);
    float tGround = groundHit(pos, dir);
    if (tGround > 0.0) tMax = min(tMax, tGround);

    float stepLen = tMax / float(steps);
    vec2 depth = vec2(0.0);
    for (int i = 0; i < 8; i++) {
        if (i >= steps) break;
        vec3 p = pos + dir * ((float(i) + 0.5) * stepLen);
        float h = max(length(p) - kRg, 0.0);
        depth.x += exp(-h / kHr) * stepLen;
        depth.y += exp(-h / kHm) * stepLen;
    }
    return depth;
}

float rayleighPhase(float mu) {
    return (3.0 / (16.0 * PI)) * (1.0 + mu * mu);
}

float miePhase(float mu, float g) {
    float gg = g * g;
    float denom = max(pow(1.0 + gg - 2.0 * g * mu, 1.5), 1e-4);
    return (3.0 / (8.0 * PI)) * ((1.0 - gg) * (1.0 + mu * mu))
         / ((2.0 + gg) * denom);
}

vec3 skyRadiance(vec3 pos, vec3 dir, vec3 sun, out vec3 viewT) {
    vec2 viewDepth = opticalDepth(pos, dir, 8);
    viewT = exp(-(kBetaR * viewDepth.x + vec3(kBetaMExt) * viewDepth.y));
    float mu = dot(dir, sun);
    float phR = rayleighPhase(mu);
    float phM = miePhase(mu, 0.76);

    float tMax = atmosphereExit(pos, dir);
    if (tMax <= 0.0) return vec3(0.0);
    float tGround = groundHit(pos, dir);
    if (tGround > 0.0) tMax = min(tMax, tGround);

    const int kSteps = 8;
    float stepLen = tMax / float(kSteps);
    vec3 sumR = vec3(0.0);
    vec3 sumM = vec3(0.0);
    for (int i = 0; i < kSteps; i++) {
        float f = (float(i) + 0.5) / float(kSteps);
        vec3 p = pos + dir * (f * tMax);
        float h = max(length(p) - kRg, 0.0);
        vec2 sd = opticalDepth(p, sun, 4);
        vec3 st = exp(-(kBetaR * sd.x + vec3(kBetaMExt) * sd.y));
        vec3 vt = exp(-(kBetaR * (viewDepth.x * f)
                      + vec3(kBetaMExt) * (viewDepth.y * f)));
        sumR += exp(-h / kHr) * st * vt * stepLen;
        sumM += exp(-h / kHm) * st * vt * stepLen;
    }

    vec3 single = (kBetaR * phR * sumR + kBetaM * phM * sumM * 0.85) * kSunI;
    vec3 multi = kBetaR * rayleighPhase(0.0) * viewT
               * (0.16 + 0.58 * clamp(sun.y, 0.0, 1.0)) * kSunI * 0.10;
    return single + multi;
}

// ------------------------------------------------------------------- clouds
float vhash(vec2 p) {
    vec3 q = fract(vec3(p.x, p.y, p.x) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}
float vnoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    float a = vhash(i);
    float b = vhash(i + vec2(1.0, 0.0));
    float c = vhash(i + vec2(0.0, 1.0));
    float d = vhash(i + vec2(1.0, 1.0));
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}
float fbm2(vec2 p) {
    return vnoise(p) * 0.66 + vnoise(p * 2.17 + 19.3) * 0.34;
}
float fbm3(vec2 p) {
    return vnoise(p) * 0.54 + vnoise(p * 2.13 + 11.7) * 0.29
         + vnoise(p * 4.31 + 41.2) * 0.17;
}

// Worley F1: round billows give fair-weather cumulus their lobed edges.
float cellNoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    float d = 1.0;
    for (int y = -1; y <= 1; y++) {
        for (int x = -1; x <= 1; x++) {
            vec2 g = vec2(float(x), float(y));
            vec2 o = vec2(vhash(i + g), vhash(i + g + 17.3));
            d = min(d, length(g + o - f));
        }
    }
    return d;
}

// Four rotated fbm octaves: the soft, eroded body of a cloud.
float erosionNoise(vec2 p) {
    float n = 0.52 * vnoise(p);
    p = mat2(0.80, -0.60, 0.60, 0.80) * p * 2.03 + 17.1;
    n += 0.27 * vnoise(p);
    p = mat2(0.80, -0.60, 0.60, 0.80) * p * 2.01 + 11.7;
    n += 0.13 * vnoise(p);
    p = mat2(0.80, -0.60, 0.60, 0.80) * p * 2.02 + 5.3;
    n += 0.08 * vnoise(p);
    return n;
}

// Intersection of a ray with the flat cumulus deck at kCloudHeight. Using the
// real intersection (instead of compressing dir.xz by dir.y) keeps the cloud
// streets converging correctly toward the horizon, with no banding.
const float kCloudHeight = 1350.0;
bool cloudPlane(vec3 pos, vec3 dir, out vec2 uv) {
    if (dir.y < 0.012) return false;
    float t = (kCloudHeight - pos.y) / dir.y;
    if (t < 0.0 || t > 220000.0) return false;
    uv = (pos.xz + dir.xz * t) * 0.00055;
    return true;
}

float cumulusDensity(vec2 p, out float heightFrac) {
    // Visible wind: the deck slides across the sky through the run.
    vec2 wind = vec2(uTime * 0.0110, uTime * 0.0038);
    vec2 q = p * 0.92 + wind;
    // Domain warp breaks up straight rows.
    q += 0.32 * (vec2(vnoise(q * 2.1 + 7.0), vnoise(q * 2.3 + 31.0)) - 0.5);
    float base = erosionNoise(q);
    float det = erosionNoise(q * 3.4 + 17.0);
    float cells = cellNoise(q * 1.55 + 11.0);
    float fine = vnoise(q * 14.0 + 53.0);
    // Fair-weather cumulus: billowy cells carve the edges, the base field
    // shapes the banks, with clear blue sky between them.
    float shape = base * 0.92 + 0.15 * (det - 0.5) + 0.06 * (fine - 0.5)
                + 0.24 * (0.47 - cells);
    float cover = smoothstep(0.548, 0.738, shape);
    cover *= 0.70 + 0.30 * smoothstep(0.34, 0.70, det);
    heightFrac = clamp((shape - 0.48) * 3.4, 0.0, 1.0);
    return cover;
}

float cirrus(vec3 dir) {
    if (dir.y < 0.03) return 0.0;
    vec2 p = dir.xz / max(dir.y, 0.04);
    p = mat2(0.92, 0.39, -0.39, 0.92) * p * 0.36;
    p += vec2(uTime * 0.0060, -uTime * 0.0022);
    float n = fbm3(p * 1.8 + 7.0);
    float veil = smoothstep(0.54, 0.84, n);
    veil *= smoothstep(0.05, 0.26, dir.y) * (1.0 - smoothstep(0.62, 0.98, dir.y));
    return veil;
}

vec3 encodeSky(vec3 hdr) {
    const float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
    vec3 x = clamp(hdr, 0.0, 8.0);
    x = clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
    return pow(x, vec3(1.0 / 2.2));
}

void main() {
    vec3 dir = normalize(vDir - uEyePos);
    float h = dir.y;
    vec3 sunW = normalize(uSunDir);
    float sunElev = sunW.y;

    // The atmosphere is sampled with the sun just above the horizon; the real
    // elevation drives the day / sunset / orange afterglow blend. The sun stays
    // above the horizon for the whole run, so the afterglow starts as it gets
    // very low.
    vec3 sun = normalize(vec3(sunW.x, max(sunW.y, 0.022), sunW.z));
    float day = smoothstep(0.06, 0.30, sunElev);            // 1 = afternoon
    float after = 1.0 - smoothstep(0.030, 0.085, sunElev);  // 1 = sun is low

    // Camera altitude, not the dome centre: the sky is evaluated at the eye.
    vec3 eyePos = vec3(0.0, kRg + max(uEyePos.y, 1.0), 0.0);
    if (h < -0.015) dir = normalize(vec3(dir.x, -0.015, dir.z));

    vec3 viewT;
    vec3 sky = skyRadiance(eyePos, dir, sun, viewT);
    float mu = dot(dir, sun);
    float skyLum = dot(sky, vec3(0.2126, 0.7152, 0.0722));

    // ---- afternoon: clear blue sky, pale haze at the horizon ----
    vec3 daySky = sky * vec3(4.0, 6.8, 24.0);
    // Soft ceiling so the clear sky stays a deep blue instead of blowing out
    // and feeding the bloom pyramid.
    daySky = min(daySky, vec3(1.05));
    float hazeBand = exp(-max(h, 0.0) * 13.0);
    daySky = mix(daySky, vec3(0.55, 0.72, 0.95), hazeBand * 0.26);

    // ---- sunset: orange horizon under a cooling blue zenith ----
    float up = smoothstep(-0.03, 0.78, h);
    vec3 sunsetZenith = sky * vec3(0.66, 0.86, 1.22);
    vec3 sunsetHorizon = vec3(2.15, 1.00, 0.44) * (skyLum * 1.30 + 0.040);
    vec3 sunsetSky = mix(sunsetHorizon, sunsetZenith, up);
    float sunSide = pow(max(dot(dir, sun), 0.0), 2.4) * (1.0 - up * 0.75);
    sunsetSky = mix(sunsetSky, vec3(2.30, 1.10, 0.46) * (skyLum + 0.03),
                    sunSide * 0.62);

    // ---- low sun: the whole sky turns orange, clouds and all ----
    float upA = smoothstep(-0.03, 0.66, h);
    vec3 afterZenith = sky * vec3(0.52, 0.52, 0.82);
    vec3 afterHorizon = vec3(3.00, 1.02, 0.20) * (skyLum * 1.75 + 0.155);
    vec3 afterSky = mix(afterHorizon, afterZenith, upA * 0.85);
    float sunSideA = pow(max(dot(dir, sun), 0.0), 1.8) * (1.0 - upA * 0.65);
    afterSky = mix(afterSky, vec3(3.20, 1.26, 0.32) * (skyLum * 1.1 + 0.16),
                   sunSideA * 0.60);

    sunsetSky *= 1.25;
    afterSky *= 1.20;
    vec3 lowSky = mix(sunsetSky, afterSky, after);
    sky = mix(lowSky, daySky, day);

    // Below the horizon the ground geometry covers the frame; give the dome a
    // quiet ground colour for the cubemap/reflection fallback.
    if (h < -0.015) {
        sky = sky * 0.35 + mix(vec3(0.013, 0.015, 0.021), vec3(0.05, 0.055, 0.06), day);
    }

    // ---- cumulus deck ----
    float cloudCov = 0.0;
    vec2 cp;
    if (cloudPlane(uEyePos, dir, cp)) {
        float hf;
        cloudCov = cumulusDensity(cp, hf);
        float heightFade = smoothstep(0.018, 0.15, h) * (1.0 - smoothstep(0.86, 0.995, h));
        cloudCov *= heightFade;

        if (cloudCov > 0.002) {
            // Self-shadowing: one shifted density sample toward the sun gives
            // the lit top / shaded base separation without a full march.
            vec2 sunStep = normalize(sun.xz + vec2(1e-4)) * 0.050;
            float hfDummy;
            float base2 = cumulusDensity(cp + sunStep, hfDummy);
            float tau = max(cloudCov - base2 * 0.50, 0.0) * 3.0 + cloudCov * 1.4;
            float transmit = exp(-tau);
            float phM = min(miePhase(mu, 0.70) * 4.0 * PI, 5.5);

            // Lit top / shaded base. Afternoon: white-gold sun, blue-grey
            // ambient; sunset and afterglow: the deck catches orange light.
            vec3 cloudSun = mix(vec3(2.45, 1.02, 0.44), vec3(1.90, 1.82, 1.66), day);
            cloudSun = mix(cloudSun, vec3(2.85, 1.22, 0.42), after * 0.80);
            vec3 cloudAmb = mix(vec3(0.235, 0.205, 0.240), vec3(0.200, 0.290, 0.440), day);
            cloudAmb = mix(cloudAmb, vec3(0.260, 0.180, 0.175), after * 0.75);

            vec3 cloud = cloudAmb * (0.55 + 0.45 * hf);
            cloud += cloudSun * (0.10 + 0.90 * transmit)
                   * (0.30 + 0.55 * phM) * (0.45 + 0.55 * hf) * 0.56;

            float powder = 1.0 - exp(-tau * 2.2);
            cloud *= 1.0 - 0.22 * powder;

            float silver = pow(max(mu, 0.0), 10.0) * (1.0 - cloudCov)
                         * transmit * 1.6;
            cloud += cloudSun * silver * 0.55;

            float alpha = 1.0 - exp(-cloudCov * 1.7);
            cloud = mix(cloud, sky, (1.0 - exp(-h * 5.5)) * 0.30);
            sky = mix(sky, cloud, clamp(alpha, 0.0, 0.95));
        }
    }

    // ---- high cirrus ----
    float veil = cirrus(dir);
    if (veil > 0.002) {
        float fwd = pow(max(mu, 0.0), 5.0);
        vec3 cirDay = mix(vec3(0.82, 0.87, 0.94), vec3(1.05, 1.03, 0.98), fwd);
        vec3 cirLow = mix(vec3(0.32, 0.33, 0.42), vec3(1.30, 0.74, 0.40),
                          0.18 + 0.82 * fwd) * (0.55 + 0.45 * viewT.g);
        cirLow = mix(cirLow, vec3(1.45, 0.72, 0.38) * 0.85, after * 0.7);
        vec3 cirCol = mix(cirLow, cirDay * 1.35, day);
        sky = mix(sky, cirCol, veil * 0.15);
    }

    // ---- sun disc: afternoon yellow sun, reddening as it sets ----
    float d2 = 2.0 * (1.0 - mu);
    float R2 = kSunAngularRadius * kSunAngularRadius;
    float disc = 1.0 - smoothstep(R2 * 0.74, R2 * 1.18, d2);
    float limb = 0.42 + 0.58 * sqrt(clamp(1.0 - d2 / (R2 * 1.10), 0.0, 1.0));
    float sunShow = smoothstep(-0.015, 0.020, sunW.y);
    vec3 discTint = mix(vec3(1.00, 0.50, 0.22), vec3(1.00, 0.80, 0.06), day);
    discTint = mix(discTint, vec3(1.00, 0.56, 0.24), after * 0.7);
    float discGain = mix(5.5, 1.35, day);
    // The disc reddens with the same transmittance the atmosphere integrates.
    vec3 sunDisc = discTint * viewT * kSunI * discGain * disc * limb * sunShow;
    // Occlusion by the cumulus deck (reuses the coverage already sampled).
    sunDisc *= 1.0 - 0.94 * clamp(cloudCov, 0.0, 1.0);

    float aureole = pow(max(mu, 0.0), 260.0) * 0.50
                  + pow(max(mu, 0.0), 1100.0) * 1.0
                  + pow(max(mu, 0.0), 24.0) * mix(0.20, 0.015, day);
    vec3 aureoleCol = mix(vec3(1.0, 0.62, 0.32), vec3(1.0, 0.86, 0.46), day);
    sunDisc += aureoleCol * viewT * kSunI * aureole * (1.0 - cloudCov) * sunShow;
    sky += sunDisc;

    if (uHdrOut > 0.5) {
        fragColor = vec4(max(sky, vec3(0.0)), 1.0);
        return;
    }

    float dith = vhash(dir.xy * 1913.7 + fract(uTime) * 17.0);
    sky += (dith - 0.5) * (1.5 / 255.0);
    fragColor = vec4(encodeSky(sky), 1.0);
}
