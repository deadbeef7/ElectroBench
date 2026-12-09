#version 330 core

// Polished metal spheres for the dusk-ocean scene.
//
// The surface is treated as a near-perfect mirror. The reflected ray is traced
// against the scene at the pixel level:
//   * the analytic wave field of the sea (the same 16 components the sea pass
//     uses), solved by fixed-point iteration, so the spheres show real waves;
//   * the other spheres, by analytic ray-sphere intersection;
//   * the sky cubemap, which the scene renders from the same sky shader.
// A polished metal keeps almost all of its colour in the reflection, tinted by
// the metal's own F0, so the spheres read as chrome rather than painted balls.

in vec3 vWorld;
in vec3 vNormal;

uniform vec3  uEyePos;
uniform vec3  uSunDir;
uniform float uTime;
uniform float uHdrOut;
uniform vec3  uTint;
uniform samplerCube uSkyEnvTex;
uniform int   uSphereCount;
uniform int   uSelf;
uniform vec4  uSpheres[8]; // xyz = centre, w = radius (0 = hidden)

#define WAVE_COUNT 16
uniform vec2  uWaveDir[WAVE_COUNT];
uniform float uWaveK[WAVE_COUNT];
uniform float uWaveAmp[WAVE_COUNT];
uniform float uWaveOmega[WAVE_COUNT];
uniform float uWavePhase[WAVE_COUNT];

out vec4 fragColor;

// Same spectral field as sea_vert.glsl / sea_frag.glsl: height, no distance
// band limit because a reflection ray can strike the water anywhere.
float waveHeight(vec2 p, float t) {
    float h = 0.0;
    for (int i = 0; i < WAVE_COUNT; i++) {
        float phase = dot(p, uWaveDir[i]) * uWaveK[i] + t * uWaveOmega[i] + uWavePhase[i];
        float s = sin(phase);
        h += uWaveAmp[i] * (s + 0.10 * s * abs(s));
    }
    return h;
}

// Solve the reflected ray against the displaced water surface. The fixed-point
// form converges in a handful of steps because the waves are shallow compared
// with the ray's horizontal travel.
bool traceSea(vec3 ro, vec3 rd, float t, out vec3 hit, out vec3 n) {
    hit = vec3(0.0);
    n = vec3(0.0, 1.0, 0.0);
    if (rd.y > -1e-4) return false;
    float tp = -ro.y / rd.y;
    if (tp < 0.0) return false;
    for (int i = 0; i < 6; i++) {
        vec3 p = ro + rd * tp;
        float h = waveHeight(p.xz, t);
        tp = (h - ro.y) / rd.y;
        if (tp < 0.0) return false;
    }
    if (tp > 4000.0) return false;
    hit = ro + rd * tp;

    const float e = 0.45;
    float hx = waveHeight(hit.xz + vec2(e, 0.0), t) - waveHeight(hit.xz - vec2(e, 0.0), t);
    float hz = waveHeight(hit.xz + vec2(0.0, e), t) - waveHeight(hit.xz - vec2(0.0, e), t);
    n = normalize(vec3(-hx / (2.0 * e), 1.0, -hz / (2.0 * e)));
    return true;
}

// Water as the mirror sees it: body colour, a Fresnel-weighted sky reflection
// at the wave normal, and the sun's glint.
vec3 shadeWater(vec3 p, vec3 n, vec3 rd) {
    vec3 V = -rd;
    vec3 L = normalize(uSunDir);
    float NoV = max(dot(n, V), 0.02);
    vec3 R = reflect(rd, n);
    R.y = max(R.y, 0.002);
    vec3 sky = textureLod(uSkyEnvTex, R, 2.0).rgb;
    float fres = 0.02 + 0.98 * pow(1.0 - NoV, 5.0);
    vec3 deep = vec3(0.030, 0.020, 0.052);
    vec3 col = mix(deep, sky, clamp(fres, 0.0, 0.85));
    vec3 H = normalize(L + V);
    float spec = pow(max(dot(n, H), 0.0), 420.0) * 5.0;
    col += vec3(1.0, 0.56, 0.22) * spec * clamp(L.y * 4.0, 0.0, 1.0);
    return col;
}

vec3 traceScene(vec3 ro, vec3 rd, float t) {
    float bestT = 1e9;
    vec3 bestN = vec3(0.0, 1.0, 0.0);
    int hitKind = 0; // 0 sky, 1 sphere, 2 sea

    for (int i = 0; i < 8; i++) {
        if (i >= uSphereCount || i == uSelf) continue;
        vec4 s = uSpheres[i];
        if (s.w <= 0.0) continue;
        vec3 oc = ro - s.xyz;
        float b = dot(oc, rd);
        float c = dot(oc, oc) - s.w * s.w;
        float disc = b * b - c;
        if (disc < 0.0) continue;
        float th = sqrt(disc);
        float tt = -b - th;
        if (tt < 1e-3) tt = -b + th;
        if (tt < 1e-3 || tt >= bestT) continue;
        bestT = tt;
        hitKind = 1;
        bestN = normalize(ro + rd * tt - s.xyz);
    }

    vec3 sp, sn;
    if (traceSea(ro, rd, t, sp, sn)) {
        float tSea = length(sp - ro);
        if (tSea < bestT) {
            bestT = tSea;
            hitKind = 2;
        }
    }

    if (hitKind == 1) {
        vec3 R2 = reflect(rd, bestN);
        if (R2.y < 0.0) R2.y = 0.002;
        vec3 sky = textureLod(uSkyEnvTex, R2, 0.0).rgb;
        return sky * vec3(0.88, 0.91, 0.96);
    }
    if (hitKind == 2) return shadeWater(sp, sn, rd);
    return textureLod(uSkyEnvTex, rd, 0.0).rgb;
}

void main() {
    vec3 N = normalize(vNormal);
    vec3 V = normalize(uEyePos - vWorld);
    vec3 L = normalize(uSunDir);

    vec3 R = reflect(-V, N);
    vec3 refl = traceScene(vWorld + N * 0.04, R, uTime);

    float NoV = clamp(dot(N, V), 0.0, 1.0);
    // Polished metal reflects nearly everything, including at grazing angles.
    float fres = 0.72 + 0.28 * pow(1.0 - NoV, 5.0);
    vec3 col = refl * uTint * fres;
    col += uTint * 0.010; // faint ambient floor so the silhouette never goes black

    // Sharp sun highlight on the polished surface.
    vec3 H = normalize(L + V);
    float NoH = max(dot(N, H), 0.0);
    float sun = pow(NoH, 1400.0) * 42.0 + pow(NoH, 220.0) * 0.9;
    col += vec3(1.0, 0.58, 0.26) * sun;

    col = min(col, vec3(30.0));

    if (uHdrOut > 0.5) {
        fragColor = vec4(max(col, vec3(0.0)), 1.0);
        return;
    }
    col = col / (col + vec3(1.0));
    fragColor = vec4(pow(max(col, vec3(0.0)), vec3(1.0 / 2.2)), 1.0);
}
