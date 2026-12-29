#version 330 core

in vec3 vWorld;
in vec3 vNormal;
in vec2 vUV;
in vec4 vColor;
in float vMat;
in float vSeed;
in float vEmissive;
in float vTrail;
in float vHeight;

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

uniform sampler2D uShadowMap;
uniform mat4 uLightVP;
uniform float uShadowTexel;
uniform float uShadowBias;

uniform int uLightCount;
uniform vec4 uLightPos[12];   // xyz world position, w radius
uniform vec3 uLightColor[12]; // colour * intensity

const float PI = 3.14159265359;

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

float fbm2(vec2 p) {
    float n = 0.0, a = 0.5;
    for (int i = 0; i < 3; i++) {
        n += a * vnoise(p);
        p = mat2(0.80, -0.60, 0.60, 0.80) * p * 2.07 + 13.1;
        a *= 0.5;
    }
    return n;
}

float ShadowFactor(vec3 P, vec3 N) {
    vec4 sc = uLightVP * vec4(P + N * (uShadowBias + 0.03), 1.0);
    if (sc.w <= 0.0) return 1.0;
    vec3 p = sc.xyz / sc.w * 0.5 + 0.5;
    if (p.x < 0.0 || p.x > 1.0 || p.y < 0.0 || p.y > 1.0 || p.z > 1.0) return 1.0;
    float sum = 0.0;
    for (int y = -1; y <= 1; y++) {
        for (int x = -1; x <= 1; x++) {
            float d = texture(uShadowMap, p.xy + vec2(float(x), float(y)) * uShadowTexel * 1.8).r;
            sum += (p.z - 0.0012 <= d) ? 1.0 : 0.0;
        }
    }
    return sum / 9.0;
}

vec3 LightSurface(vec3 albedo, float rough, float metal, vec3 N, vec3 V,
                  vec3 L, vec3 radiance, out vec3 specOut) {
    float NdotL = clamp(dot(N, L), 0.0, 1.0);
    if (NdotL <= 0.0) { specOut = vec3(0.0); return vec3(0.0); }
    vec3 Hv = V + L;
    float hl = length(Hv);
    vec3 H = hl > 1e-5 ? Hv / hl : N;
    float NdotV = clamp(dot(N, V), 0.001, 1.0);
    float NdotH = clamp(dot(N, H), 0.0, 1.0);
    float VdotH = clamp(dot(V, H), 0.0, 1.0);

    vec3 F0 = mix(vec3(0.04), albedo, metal);
    vec3 F = F0 + (1.0 - F0) * pow(1.0 - VdotH, 5.0);
    float a = rough * rough;
    float a2 = a * a;
    float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
    float D = a2 / (PI * d * d + 1e-5);
    float k = (rough + 1.0) * (rough + 1.0) / 8.0;
    float G = (NdotL / (NdotL * (1.0 - k) + k)) *
              (NdotV / (NdotV * (1.0 - k) + k));
    vec3 spec = F * (D * G / (4.0 * NdotL * NdotV + 1e-4));
    specOut = spec * radiance * NdotL;
    return albedo * (1.0 - metal) / PI * radiance * NdotL;
}

void main() {
    vec3 N = normalize(vNormal);
    vec3 V = normalize(uEyePos - vWorld);
    float dist = length(uEyePos - vWorld);
    float foot = dist * 0.0022;
    float n1 = vnoise(vWorld.xz * 0.13 + vWorld.y * 0.21 + vSeed * 3.1);
    float n2 = vnoise(vWorld.xz * 1.35 + vWorld.y * 0.9 + vSeed * 5.7);
    float n3 = vnoise(vWorld.xz * 6.5 + vWorld.y * 4.1);

    float mat = floor(vMat + 0.5);
    vec3 snowCol = vec3(0.72, 0.79, 0.89);
    vec3 albedo = vColor.rgb;
    float rough = 0.78;
    float metal = 0.0;
    vec3 emission = vec3(0.0);
    float snowAccum = 0.0;

    if (mat < 0.5) {
        // Snow-covered mountain terrain. Steep faces shed snow onto dark rock.
        vec3 rock = vec3(0.052, 0.059, 0.072) * (0.72 + 0.55 * n2);
        float rockMask = smoothstep(0.82, 0.46, N.y + (n1 - 0.5) * 0.22);
        rockMask = max(rockMask, smoothstep(0.48, 0.22, N.y));
        albedo = mix(snowCol * (0.86 + 0.18 * n2), rock, rockMask);
        // Wind scoured blue-grey patches in the snow.
        albedo = mix(albedo, vec3(0.56, 0.66, 0.80), (1.0 - rockMask) * smoothstep(0.55, 0.88, n1) * 0.25);
        albedo *= 1.0 - vTrail * 0.52;
        rough = mix(0.62, 0.94, rockMask);
        rough += vTrail * 0.15;
        // Fine drifting grain and sparkle.
        float grain = vnoise(vWorld.xz * 24.0 + vWorld.y * 19.0);
        albedo *= 0.93 + 0.14 * grain * clamp(1.0 - foot * 5.0, 0.0, 1.0);
    } else if (mat < 1.5) {
        albedo = vColor.rgb * (0.80 + 0.30 * n2);
        rough = 0.52 + 0.16 * n1;
        metal = 0.35;
        snowAccum = 1.0;
    } else if (mat < 2.5) {
        albedo = vColor.rgb * (0.72 + 0.35 * n2);
        rough = 0.34 + 0.14 * n1;
        metal = 0.85;
        snowAccum = 0.7;
    } else if (mat < 3.5) {
        albedo = vColor.rgb * (0.76 + 0.34 * n2);
        rough = 0.90;
        snowAccum = 0.75;
    } else if (mat < 4.5) {
        albedo = vec3(0.018, 0.024, 0.032);
        rough = 0.08;
        metal = 0.15;
        float lit = smoothstep(0.25, 0.55, n2 + vSeed * 0.2);
        emission = vec3(1.0, 0.56, 0.24) * (0.35 + 1.9 * lit) * (0.5 + vEmissive);
        snowAccum = 0.0;
    } else if (mat < 5.5) {
        albedo = vColor.rgb * (0.78 + 0.36 * n2);
        rough = 0.86;
        snowAccum = 1.0;
    } else if (mat < 6.5) {
        albedo = vColor.rgb * (0.72 + 0.55 * n2);
        rough = 0.92;
        snowAccum = 1.0;
    } else if (mat < 7.5) {
        albedo = snowCol * (0.90 + 0.18 * n2);
        rough = 0.60;
        snowAccum = 1.0;
    } else if (mat < 8.5) {
        albedo = vColor.rgb * (0.80 + 0.28 * n2);
        rough = 0.30;
        metal = 0.45;
        snowAccum = 0.15;
    } else if (mat < 9.5) {
        albedo = vColor.rgb * (0.65 + 0.35 * n2);
        rough = 0.96;
        snowAccum = 0.35;
    } else if (mat < 10.5) {
        albedo = vColor.rgb * (0.70 + 0.42 * n2);
        rough = 0.94;
        snowAccum = 0.5;
    } else if (mat < 11.5) {
        albedo = vColor.rgb * (0.60 + 0.70 * n2);
        rough = 0.86;
        snowAccum = 1.0;
    } else if (mat < 12.5) {
        albedo = vColor.rgb * (0.86 + 0.20 * n2);
        rough = 0.32 + 0.15 * n1;
        metal = 0.72;
        snowAccum = 1.0;
    } else if (mat < 13.5) {
        // Ploughed runway and apron: wet dark tarmac with only thin snow veil.
        albedo = vColor.rgb * (0.72 + 0.42 * n2);
        rough = 0.58 + 0.25 * n1;
        float patch = smoothstep(0.62, 0.84, n1 * 0.65 + n2 * 0.35);
        albedo = mix(albedo, snowCol * 0.85, patch * 0.25);
        snowAccum = 0.0;
    } else if (mat < 14.5) {
        albedo = vColor.rgb * (0.78 + 0.25 * n2);
        rough = 0.66;
        snowAccum = 0.0;
    } else if (mat < 15.5) {
        albedo = vColor.rgb;
        rough = 0.35;
        emission = vec3(1.0, 0.72, 0.40) * (3.2 + 2.0 * vEmissive);
        snowAccum = 0.0;
    } else {
        albedo = vColor.rgb * (0.75 + 0.4 * n2);
        rough = 0.75;
        snowAccum = 0.8;
    }

    // Snow settles on every upward face: roofs, tanks, crates, pine tiers.
    if (snowAccum > 0.0) {
        float cover = smoothstep(0.52, 0.86, N.y + (n1 - 0.5) * 0.24 + (n2 - 0.5) * 0.12);
        cover *= snowAccum;
        if (mat > 6.5 && mat < 7.5) cover = max(cover, 0.55);
        albedo = mix(albedo, snowCol * (0.88 + 0.2 * n2), cover);
        rough = mix(rough, 0.56, cover);
        metal = mix(metal, 0.0, cover);
    }

    // Procedural relief normal: fine snow sastrugi and rough rock/metal.
    if (foot < 0.8) {
        float eps = max(0.08, foot * 1.6);
        float hC = fbm2(vWorld.xz * 1.7 + vWorld.y * 1.1);
        float hX = fbm2((vWorld.xz + vec2(eps, 0.0)) * 1.7 + vWorld.y * 1.1);
        float hZ = fbm2((vWorld.xz + vec2(0.0, eps)) * 1.7 + vWorld.y * 1.1);
        float strength = (mat < 0.5) ? 0.55 : (mat < 6.5 ? 0.30 : 0.12);
        vec3 bump = vec3(hC - hX, 0.0, hC - hZ) * (strength / eps);
        vec3 Np = N + bump * clamp(1.0 - foot * 0.8, 0.0, 1.0);
        float nl = length(Np);
        if (nl > 1e-4) N = Np / nl;
    }

    float shadow = ShadowFactor(vWorld, N);
    vec3 total = vec3(0.0);
    vec3 specSum;
    total += LightSurface(albedo, rough, metal, N, V, uSunDir, uSunColor * shadow, specSum);
    total += specSum;

    // Sky and snow-bounce ambient.
    vec3 ambient = mix(uGroundColor, uSkyColor, 0.5 + 0.5 * N.y);
    total += albedo * (1.0 - metal) * ambient;

    // Dynamic explosion flashes, fires and the snowmobile headlight.
    for (int i = 0; i < uLightCount; i++) {
        vec3 Lvec = uLightPos[i].xyz - vWorld;
        float d2 = dot(Lvec, Lvec);
        float radius = max(uLightPos[i].w, 0.1);
        if (d2 > radius * radius) continue;
        float d = sqrt(d2);
        vec3 L = Lvec / max(d, 0.001);
        float win = clamp(1.0 - d / radius, 0.0, 1.0);
        float att = win * win / (1.0 + 0.035 * d2);
        vec3 lcol;
        total += LightSurface(albedo, rough, metal, N, V, L,
                              uLightColor[i] * att, lcol);
        total += lcol;
    }

    total += emission;

    // Blizzard height fog.
    float fogAmt = 1.0 - exp(-dist * uFogDensity * exp(-max(vWorld.y + 12.0, 0.0) * 0.018));
    fogAmt = clamp(fogAmt, 0.0, 0.90);
    float forward = pow(max(dot(-V, uSunDir), 0.0), 5.0);
    vec3 fogCol = mix(uFogColor, uSunColor * 0.42, forward * 0.55);
    total = mix(total, fogCol, fogAmt);

    if (uHdrOut < 0.5) {
        total = total / (total + 1.0);
        total = pow(total, vec3(1.0 / 2.2));
    }
    fragColor = vec4(total, 1.0);
}
