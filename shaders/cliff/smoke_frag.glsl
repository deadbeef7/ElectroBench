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
// Image-based lighting: the storm sky's irradiance coefficients and the
// sky-only capture, so plumes are lit by the same sky and snow bounce as
// everything else instead of a flat ambient colour.
uniform vec3 uShIrr[9];
uniform samplerCube uSkyEnv;
// Sun shadow map: a plume standing in the shadow of a hangar, ridge or tower
// must lose its direct sun like everything else around it.
uniform sampler2D uShadowMap;
uniform mat4 uLightVP;
uniform float uShadowTexel;

const float PI = 3.14159265359;

float SunVis(vec3 P) {
    vec4 sc = uLightVP * vec4(P, 1.0);
    if (sc.w <= 0.0) return 1.0;
    vec3 q = sc.xyz / sc.w * 0.5 + 0.5;
    if (q.x < 0.0 || q.x > 1.0 || q.y < 0.0 || q.y > 1.0 || q.z > 1.0) return 1.0;
    float d = texture(uShadowMap, q.xy).r;
    float s = smoothstep(0.0, 0.004, q.z - 0.0030 - d);
    // A small four-tap average softens the shadow edge on big billows.
    d = texture(uShadowMap, q.xy + vec2(uShadowTexel, 0.0)).r;
    s += smoothstep(0.0, 0.004, q.z - 0.0030 - d);
    d = texture(uShadowMap, q.xy + vec2(0.0, uShadowTexel)).r;
    s += smoothstep(0.0, 0.004, q.z - 0.0030 - d);
    d = texture(uShadowMap, q.xy + vec2(uShadowTexel, uShadowTexel)).r;
    s += smoothstep(0.0, 0.004, q.z - 0.0030 - d);
    return 1.0 - s * 0.25;
}

vec3 ShIrradiance(vec3 n) {
    const float kA = 0.282095, kB = 0.488603, kC = 1.092548, kD = 0.315392, kE = 0.546274;
    vec3 E = uShIrr[0] * kA;
    E += uShIrr[1] * (kB * n.y) + uShIrr[2] * (kB * n.z) + uShIrr[3] * (kB * n.x);
    E += uShIrr[4] * (kC * n.x * n.y) + uShIrr[5] * (kC * n.y * n.z)
       + uShIrr[6] * (kD * (3.0 * n.z * n.z - 1.0)) + uShIrr[7] * (kC * n.x * n.z)
       + uShIrr[8] * (kE * (n.x * n.x - n.y * n.y));
    return max(E, vec3(0.0));
}

// Soft particles: the opaque scene depth lets the billboard fade out where it
// intersects snow, buildings or trees instead of cutting a hard card edge.
uniform sampler2D uDepth;
uniform mat4 uInvViewProj;
uniform vec2 uViewport;
uniform float uSoftParticles;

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
    for (int i = 0; i < 5; i++) {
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
    // Billowing density: two advected noise fields erode the circular edge
    // so no billboard silhouette reads as a flat card.
    vec2 np = uv * 3.4 + vec2(seed, seed * 0.37);
    np += vec2(-uTime * 0.055, -uTime * 0.085) * (0.6 + 0.5 * seed);
    vec2 wv = vec2(fbm(np * 0.7 + 1.9), fbm(np * 0.7 + 8.3)) - 0.5;
    float n = fbm(np + wv * 1.2);
    float n2 = fbm(np * 2.15 + wv * 1.7 + 5.3);
    float edge = 1.0 - sqrt(r2);
    float dens = smoothstep(0.0, 0.52, edge * 0.90 + (n - 0.46) * 0.74 + (n2 - 0.5) * 0.24);
    dens *= smoothstep(1.0, 0.66, sqrt(r2));
    if (dens < 0.008) discard;

    float z = sqrt(max(1.0 - r2, 0.0));
    vec3 Ng = vRight * vLocal.x + vUp * vLocal.y + vViewDir * z;
    vec3 Np = vRight * (n - 0.5) * 1.15 + vUp * (n2 - 0.5) * 0.95;
    vec3 N = normalize(Ng + Np * 0.55);
    if (dot(N, vViewDir) < 0.15) N = normalize(N + vViewDir * 0.35);

    vec3 albedo = vTint;
    float rough = 0.92;
    if (vKind > 0.5 && vKind < 1.5) {
        // Explosion smoke: dark soot that lightens toward the billow's
        // edges, where it thins out and mixes with the snow it kicked up.
        albedo *= 0.62 + 0.46 * n + 0.18 * n2;
        albedo *= mix(0.70, 1.25, edge);
        albedo = mix(albedo, vec3(0.030, 0.027, 0.025), (1.0 - edge) * 0.45);
        albedo = mix(albedo, vec3(0.42, 0.44, 0.47), pow(edge, 2.0) * 0.22);
        rough = 0.98;
    } else if (vKind > 1.5 && vKind < 2.5) {
        // Snow kicked up by the blast front.
        albedo = mix(albedo, vec3(0.88, 0.93, 1.0), 0.55);
    } else if (vKind > 2.5) {
        // Concrete and cladding dust torn off a building: dry, warm grey.
        albedo *= 0.76 + 0.36 * n;
        albedo *= mix(0.86, 1.12, edge);
    } else {
        // Smoke grenade: pale billows with darker hollows.
        albedo *= 0.76 + 0.22 * n;
        albedo *= mix(0.88, 1.15, edge);
    }

    // Sun and sky light, plus strong forward scattering when the sun is behind
    // the plume.
    float ndl = clamp(dot(N, uSunDir), 0.0, 1.0);
    float wrap = max(dot(N, uSunDir) * 0.5 + 0.5, 0.0);
    float cosT = clamp(dot(-vViewDir, uSunDir), -1.0, 1.0);
    float back = pow(clamp(cosT, 0.0, 1.0), 4.0) * (1.0 - dens * 0.50);
    // Dual-lobe Henyey-Greenstein phase for the soot and snow crystals: the
    // forward lobe makes backlit smoke edges glow instead of staying flat grey.
    float gF = 0.58;
    float hg = (1.0 - gF * gF) /
               (12.566 * pow(max(1.0 + gF * gF - 2.0 * gF * cosT, 0.001), 1.5));
    float rim = pow(1.0 - z, 2.4) * (0.30 + 0.70 * n);
    float cavity = smoothstep(0.18, 0.80, n * 0.65 + n2 * 0.35);
    // Sky from above and snow bounce from below, in the right proportion for
    // the lobe's normal; the hollows see less of it than the rims.
    vec3 amb = ShIrradiance(N) / PI;
    vec3 P = vCenter + (vRight * vLocal.x + vUp * vLocal.y) * vSize * 0.42;
    float vis = SunVis(P);
    vec3 sunLit = uSunColor * (ndl * 0.20 + wrap * 0.10 + back * (0.14 + rim * 0.22)
                               + hg * 0.85 * (1.0 - dens * 0.40));
    sunLit *= mix(0.32, 1.0, vis);
    vec3 col = albedo * (amb * (0.60 + 0.40 * cavity) + sunLit * (0.68 + 0.18 * n));
    col += albedo * uSunColor * back * rim * 0.22 * vis;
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
        // Soot swallows the flash: only the hollows glow, and deep orange.
        bool soot = vKind > 0.5 && vKind < 1.5;
        float hollow = 1.0 - smoothstep(0.30, 0.70, n2);
        vec3 glow = soot ? vec3(1.0, 0.55, 0.25) * (0.12 + 0.75 * hollow * hollow) : vec3(1.15);
        col += albedo * uLightColor[i] * att * lndl * glow;
    }

    float dist = length(uEyePos - vCenter);
    float fogAmt = 1.0 - exp(-dist * uFogDensity * 0.55);
    vec3 hazeDir = normalize(vec3(vViewDir.x, 0.0, vViewDir.z) + vec3(1e-4, 0.0, 1e-4));
    vec3 fogCol = textureLod(uSkyEnv, normalize(vec3(hazeDir.x, 0.045, hazeDir.z)), 2.5).rgb;
    col = mix(col, fogCol, fogAmt * 0.55);

    float alpha = clamp(vAlpha * dens, 0.0, 1.0);
    if (uSoftParticles > 0.5) {
        float sceneD = texture(uDepth, gl_FragCoord.xy / uViewport).r;
        vec2 ndc = gl_FragCoord.xy / uViewport * 2.0 - 1.0;
        vec4 sp = uInvViewProj * vec4(ndc, sceneD * 2.0 - 1.0, 1.0);
        float sceneDist = length(sp.xyz / sp.w - uEyePos);
        float fragDist = length(P - uEyePos);
        alpha *= clamp((sceneDist - fragDist) / (0.55 + fragDist * 0.030), 0.0, 1.0);
        if (alpha < 0.003) discard;
    }
    if (uHdrOut < 0.5) {
        col = col / (col + 1.0);
        col = pow(col, vec3(1.0 / 2.2));
    }
    fragColor = vec4(col, alpha);
}
