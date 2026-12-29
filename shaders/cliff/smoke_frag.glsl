#version 330 core

in vec2 vUV;
in vec2 vLocal;
in vec3 vCenter;
in vec3 vRight;
in vec3 vUp;
in vec3 vViewDir;
in float vAlpha;
in float vSeed;
in float vKind;
in vec3 vTint;
in float vSize;

out vec4 fragColor;

uniform vec3 uEyePos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uSkyColor;
uniform vec3 uGroundColor;
uniform vec3 uFogColor;
uniform float uFogDensity;
uniform float uTime;
uniform float uHdrOut;
uniform int uLightCount;
uniform vec4 uLightPos[12];
uniform vec3 uLightColor[12];

float hash21(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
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

float fbm(vec2 p) {
    float n = 0.0, a = 0.5;
    for (int i = 0; i < 4; i++) {
        n += a * vnoise(p);
        p = mat2(0.80, -0.60, 0.60, 0.80) * p * 2.04 + 7.9;
        a *= 0.5;
    }
    return n;
}

void main() {
    float r2 = dot(vLocal, vLocal);
    if (r2 > 1.0) discard;

    vec2 uv = vLocal * 0.5 + 0.5;
    float seed = vSeed * 31.7;
    // Billowing density: advected noise erodes the circular edge so no
    // billboard silhouette reads as a flat card.
    vec2 np = uv * 3.4 + vec2(seed, seed * 0.37);
    np += vec2(-uTime * 0.055, -uTime * 0.085) * (0.6 + 0.5 * seed);
    float n = fbm(np);
    float n2 = fbm(np * 2.1 + 5.3);
    float edge = 1.0 - sqrt(r2);
    float dens = smoothstep(0.02, 0.44, edge * 0.85 + (n - 0.48) * 0.62 + (n2 - 0.5) * 0.18);
    dens *= smoothstep(1.0, 0.72, sqrt(r2));
    if (dens < 0.01) discard;

    float z = sqrt(max(1.0 - r2, 0.0));
    vec3 Nv = vRight * vLocal.x + vUp * vLocal.y + vViewDir * z;
    float nvl = length(Nv);
    vec3 N = nvl > 1e-4 ? Nv / nvl : vViewDir;

    vec3 albedo = vTint;
    float rough = 0.92;
    if (vKind > 0.5 && vKind < 1.5) {
        albedo *= 0.55 + 0.25 * n;
        rough = 0.98;
    } else if (vKind >= 1.5) {
        albedo = mix(albedo, vec3(0.84, 0.90, 0.97), 0.5);
    }

    // Sun and sky light, plus strong forward scattering when the sun is behind
    // the plume.
    float ndl = clamp(dot(N, uSunDir), 0.0, 1.0);
    float wrap = max(dot(N, uSunDir) * 0.5 + 0.5, 0.0);
    float back = pow(clamp(dot(-vViewDir, uSunDir), 0.0, 1.0), 5.0) * (1.0 - dens * 0.55);
    vec3 amb = mix(uGroundColor, uSkyColor, 0.65);
    vec3 col = albedo * (amb * 0.85 + uSunColor * (ndl * 0.55 + wrap * 0.30 + back * 0.55));

    vec3 P = vCenter + (vRight * vLocal.x + vUp * vLocal.y) * vSize * 0.42;
    for (int i = 0; i < uLightCount; i++) {
        vec3 Lv = uLightPos[i].xyz - P;
        float d2 = dot(Lv, Lv);
        float rad = max(uLightPos[i].w, 0.1);
        if (d2 > rad * rad) continue;
        float d = sqrt(d2);
        vec3 L = Lv / max(d, 0.001);
        float win = clamp(1.0 - d / rad, 0.0, 1.0);
        float att = win * win / (1.0 + 0.05 * d2);
        float lndl = max(dot(N, L), 0.0) * 0.75 + 0.25;
        col += albedo * uLightColor[i] * att * lndl;
    }

    float dist = length(uEyePos - vCenter);
    float fogAmt = 1.0 - exp(-dist * uFogDensity * 0.55);
    col = mix(col, uFogColor, fogAmt * 0.55);

    float alpha = clamp(vAlpha * dens, 0.0, 1.0);
    if (uHdrOut < 0.5) {
        col = col / (col + 1.0);
        col = pow(col, vec3(1.0 / 2.2));
    }
    fragColor = vec4(col, alpha);
}
