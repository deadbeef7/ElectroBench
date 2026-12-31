#version 330 core

in vec2 vUv;
out vec4 fragColor;

uniform sampler2D uDepth;
uniform mat4 uInvViewProj;
uniform vec3 uEyePos;
uniform vec3 uForward;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uFogColor;
uniform float uTime;
uniform float uNear;
uniform float uFar;
uniform float uDensity;
uniform float uHdrOut;

uniform sampler2D uShadowMap;
uniform mat4 uLightVP;
uniform float uShadowTexel;
uniform int uLightCount;
uniform vec4 uLightPos[12];
uniform vec3 uLightColor[12];
// Sky-only capture: the ambient colour of the haze is the sky in the viewing
// direction, so the blizzard brightens toward the sun exactly as the sky does.
uniform samplerCube uSkyEnv;

// Sun visibility of a fog sample from the dynamic sun shadow map. This is
// what turns the blizzard into volumetric light shafts: only fog between the
// camera and the sun that is not shadowed by a hangar, ridge or pine scatters
// the sun forward into the view.
float SunVisibility(vec3 p) {
    vec4 sc = uLightVP * vec4(p, 1.0);
    if (sc.w <= 0.0) return 1.0;
    vec3 q = sc.xyz / sc.w * 0.5 + 0.5;
    if (q.x < 0.0 || q.x > 1.0 || q.y < 0.0 || q.y > 1.0 || q.z > 1.0) return 1.0;
    float d = texture(uShadowMap, q.xy).r;
    return (q.z - 0.0020 <= d) ? 1.0 : 0.0;
}

float hash31(vec3 p) {
    p = fract(p * 0.1031);
    p += dot(p, p.yzx + 33.33);
    return fract((p.x + p.y) * p.z);
}

float valueNoise3(vec3 p) {
    vec3 i = floor(p);
    vec3 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float n000 = hash31(i);
    float n100 = hash31(i + vec3(1.0, 0.0, 0.0));
    float n010 = hash31(i + vec3(0.0, 1.0, 0.0));
    float n110 = hash31(i + vec3(1.0, 1.0, 0.0));
    float n001 = hash31(i + vec3(0.0, 0.0, 1.0));
    float n101 = hash31(i + vec3(1.0, 0.0, 1.0));
    float n011 = hash31(i + vec3(0.0, 1.0, 1.0));
    float n111 = hash31(i + vec3(1.0, 1.0, 1.0));
    return mix(mix(mix(n000, n100, f.x), mix(n010, n110, f.x), f.y),
               mix(mix(n001, n101, f.x), mix(n011, n111, f.x), f.y), f.z);
}

void main() {
    vec2 ndc = vUv * 2.0 - 1.0;
    float depth = texture(uDepth, vUv).r;
    vec4 fp = uInvViewProj * vec4(ndc, 1.0, 1.0);
    vec3 dir = normalize(fp.xyz / fp.w - uEyePos);

    float ndcZ = depth * 2.0 - 1.0;
    float lin = 2.0 * uNear * uFar / (uFar + uNear - ndcZ * (uFar - uNear));
    float cosF = max(dot(dir, normalize(uForward)), 0.02);
    float sceneDist = lin / cosF;
    float maxD = min(sceneDist, 78.0);
    if (maxD < 0.05) {
        fragColor = vec4(0.0);
        return;
    }

    // Ambient colour of the air: the sky in this direction, slightly raised
    // off the horizon so the ranges in the capture do not darken it.
    vec3 hazeDir = normalize(vec3(dir.x, 0.0, dir.z) + vec3(1e-4));
    vec3 ambient = textureLod(uSkyEnv, normalize(vec3(hazeDir.x, 0.05, hazeDir.z)), 2.0).rgb;

    const int STEPS = 56;
    // Exponential stepping: dense samples near the camera where the plumes
    // have structure, sparse ones far away where only the mean matters.
    float k = 1.018;
    float geom = (pow(k, float(STEPS)) - 1.0) / (k - 1.0);
    float step0 = maxD / geom;
    float jitter = hash31(vec3(gl_FragCoord.xy, fract(uTime) * 37.0));
    float t = jitter * step0;
    float stepLen = step0;
    float trans = 1.0;
    vec3 acc = vec3(0.0);
    // Henyey-Greenstein phase: snow crystals scatter strongly forward, so the
    // shafts are brightest when looking toward the low winter sun.
    float cosT = dot(dir, uSunDir);
    float g = 0.62;
    float hg = (1.0 - g * g) / (12.566 * pow(max(1.0 + g * g - 2.0 * g * cosT, 0.001), 1.5));
    float sunPhase = 0.28 + 1.35 * hg;

    for (int i = 0; i < STEPS; i++) {
        vec3 p = uEyePos + dir * t;
        float h = clamp((p.y + 30.0) / 100.0, 0.0, 1.0);
        // Turbulent snow plumes drift downwind through the valley: a big slow
        // field for the gusts, a medium one for the plume shape and a fine one
        // for the grain, all advected by the wind.
        vec3 wind = vec3(uTime * 1.35, -uTime * 0.95, uTime * 0.42);
        vec3 np = p * 0.070 + wind;
        float n = valueNoise3(np);
        float n2 = valueNoise3(np * 2.6 + 7.1);
        float n3 = valueNoise3(p * 0.21 + vec3(-uTime * 1.8, uTime * 0.35, uTime * 0.9));
        float n4 = valueNoise3(p * 0.95 + wind * 2.5);
        float gust = 0.55 + 0.45 * sin(p.x * 0.036 + p.z * 0.022 + uTime * 0.65);
        float dens = uDensity * (0.16 + 0.95 * n + 0.42 * n2 + 0.30 * n3 + 0.16 * n4) * gust * (0.45 + 0.55 * h);
        float dd = dens * stepLen;
        if (dd > 0.0005) {
            float a = 1.0 - exp(-dd);
            float vis = SunVisibility(p);
            // Two Henyey-Greenstein lobes: a tight forward one for the silver
            // lining of the shafts, a wide one for the diffuse glow.
            float hg2 = (1.0 - 0.09) / (12.566 * pow(max(1.0 + 0.09 - 0.6 * cosT, 0.001), 1.5));
            vec3 scat = ambient * (0.86 + 0.30 * n) * (0.75 + 0.25 * h) +
                        uSunColor * (0.05 + 0.42 * sunPhase + 0.25 * hg2) * vis * (1.0 - 0.35 * h);
            // Fireballs and burning wreckage light the fog around them.
            for (int l = 0; l < uLightCount; l++) {
                vec3 Lv = uLightPos[l].xyz - p;
                float d2 = dot(Lv, Lv);
                float rad = max(uLightPos[l].w, 0.1);
                if (d2 > rad * rad) continue;
                float d = sqrt(d2);
                float win = clamp(1.0 - d / rad, 0.0, 1.0);
                float att = win * win / (1.0 + 0.045 * d2);
                scat += uLightColor[l] * att * (0.55 + 0.45 * hg) * 0.55;
            }
            acc += trans * a * scat;
            trans *= exp(-dd);
        }
        stepLen *= k;
        t += stepLen;
    }

    float alpha = 1.0 - trans;
    if (uHdrOut < 0.5) {
        if (alpha > 0.001) acc /= alpha;
        acc = acc / (acc + 1.0);
        acc = pow(acc, vec3(1.0 / 2.2));
        acc *= alpha;
    }
    fragColor = vec4(acc, alpha);
}
