// Ported from ElectroBench v0.6 shaders/ps14/sea_frag.glsl for vitaGL.
// The Vita build keeps the blue water, sky reflection and sun path, with a
// reduced wave set, one sparkle sample and no cloud shadow to stay inside the
// console's shader register limit.
#version 100
precision highp float;

varying highp vec3 vWorld;
varying highp vec2 vUV;
varying highp float vDist;

uniform sampler2D uRippleTex;
uniform sampler2D uFoamTex;
uniform highp float uTime;
uniform highp vec3  uEyePos;
uniform highp vec3  uSunDir;
uniform vec3  uWaterColor;
uniform float uHdrOut;
uniform vec3  uSkyZenith;
uniform vec3  uSkyMid;
uniform vec3  uSkyHorizon;

const float PI = 3.14159265359;
const float kWaterF0 = 0.020;

vec3 skyColor(vec3 d) {
    float h = clamp(d.y, 0.0, 1.0);
    vec3 c = mix(uSkyHorizon, uSkyMid, smoothstep(0.0, 0.22, h));
    c = mix(c, uSkyZenith, smoothstep(0.18, 0.85, h));
    float mu = max(dot(normalize(d), normalize(uSunDir)), 0.0);
    c += vec3(0.16, 0.060, 0.020) * pow(mu, 8.0);
    return max(c, vec3(0.0));
}

void wave(vec2 p, float t, vec2 d, float k, float a, float s, float fade,
          inout float h, inout vec2 g) {
    if (fade <= 0.0) return;
    float phase = dot(p, d) * k + t * s;
    float c = sin(phase);
    h += a * fade * c;
    g += d * (k * a * fade * cos(phase));
}

float bandFade(float k, float dist) {
    float lambda = 6.2831853 / k;
    return smoothstep(1.5, 4.0, lambda / max(dist * 0.0018, 1e-3));
}

void main() {
    vec3 L = normalize(uSunDir);
    vec3 V = normalize(uEyePos - vWorld);
    float dist = vDist;

    float hC = 0.0;
    vec2 grad = vec2(0.0);
    wave(vWorld.xz, uTime, vec2(0.52, 0.30),  0.045, 2.10, 0.42, 1.0, hC, grad);
    wave(vWorld.xz, uTime, vec2(0.10, -0.49), 0.075, 1.30, 0.55, 1.0, hC, grad);
    wave(vWorld.xz, uTime, vec2(0.98, 0.20),  0.170, 1.45, 1.30,
         bandFade(0.170, dist), hC, grad);
    wave(vWorld.xz, uTime, vec2(-0.64, 0.77), 0.240, 0.85, 1.60,
         bandFade(0.240, dist), hC, grad);
    wave(vWorld.xz, uTime, vec2(0.71, -0.70), 0.620, 0.28, 2.95,
         bandFade(0.620, dist), hC, grad);

    float detailFade = exp(-dist * 0.0035);
    grad += vec2(0.86, 0.51) * (2.60 * 0.050 * cos(dot(vWorld.xz, vec2(0.86, 0.51)) * 2.60
            + uTime * 5.10)) * detailFade;

    float rippleFade = exp(-dist * 0.0011);
    vec2 ripA = texture2D(uRippleTex, vUV * 420.0 + vec2(uTime * 0.0040, uTime * 0.0031)).rg
              * 2.0 - 1.0;
    vec2 ripB = texture2D(uRippleTex, vUV * 1100.0 - vec2(uTime * 0.0026, uTime * 0.0042)).rg
              * 2.0 - 1.0;
    vec2 pert = (ripA + ripB) * 0.5 * rippleFade;
    grad += pert * 0.140;

    vec3 N = normalize(vec3(-grad.x, 1.0, -grad.y));
    float NoL = max(dot(N, L), 0.0);
    float NoV = clamp(dot(N, V), 1e-3, 1.0);

    vec3 body = uWaterColor * 1.20 * (0.30 + 0.70 * NoL) + vec3(0.005, 0.012, 0.024);
    float crest = smoothstep(1.80, 3.60, hC);
    float through = clamp(dot(-V, L), 0.0, 1.0);
    body += vec3(0.035, 0.070, 0.050) * crest * (0.30 + 0.70 * through * through) * 0.55;

    vec3 R = reflect(-V, N);
    R.y = max(R.y, 0.002);
    vec3 refl = skyColor(R) * (0.55 / (1.0 + 2.6 * dot(N.xz, N.xz)));
    refl = min(refl, vec3(0.22));

    float fresnel = clamp(kWaterF0 + (1.0 - kWaterF0) * pow(1.0 - NoV, 5.0), 0.0, 0.80);
    float NoH = max(dot(N, normalize(L + V)), 0.0);
    float alpha = clamp(0.075 + dist * 0.00024, 0.075, 0.36);
    float a2 = alpha * alpha;
    float denom = NoH * NoH * (a2 - 1.0) + 1.0;
    float spec = a2 / (PI * denom * denom + 1e-7) * fresnel * NoL
               / (4.0 * NoV + 1e-4) * 0.30;

    float sp = texture2D(uRippleTex, vUV * 1200.0 + vec2(uTime * 0.017, -uTime * 0.013)).r;
    float sparkle = 0.30 + 0.95 * smoothstep(0.28, 0.80, sp);
    float pathGlow = pow(max(dot(R, L), 0.0), 26.0) * 0.12;
    vec3 glint = vec3(1.0, 0.52, 0.21) * 2.0 * (spec * sparkle + pathGlow);
    glint = min(glint, vec3(1.6));

    float steep = smoothstep(0.85, 1.45, length(grad));
    float chaos = texture2D(uRippleTex, vUV * 640.0 + vec2(uTime * 0.011, -uTime * 0.007)).g;
    float foamTex = texture2D(uFoamTex, vUV * 31.0 + vec2(uTime * 0.010, 0.0)).r;
    float foam = crest * steep * smoothstep(0.20, 0.85, NoL)
               * (0.15 + 0.85 * chaos) * foamTex * exp(-dist * 0.0013);
    vec3 foamColor = vec3(0.55, 0.52, 0.52) * (0.25 + 0.75 * NoL);
    body = mix(body, foamColor, clamp(foam * 0.42, 0.0, 0.30));

    vec3 color = mix(body, refl, fresnel) + glint;
    vec3 horizonDir = normalize(vec3(vWorld.x - uEyePos.x, 0.020, vWorld.z - uEyePos.z));
    float haze = 1.0 - exp(-dist * 0.00115);
    color = mix(color, skyColor(horizonDir), haze * (0.22 + 0.78 * haze));
    color = min(color, vec3(4.0));

    if (uHdrOut > 0.5) {
        gl_FragColor = vec4(max(color, vec3(0.0)), 1.0);
        return;
    }
    color = color / (color + vec3(1.0));
    gl_FragColor = vec4(pow(color, vec3(1.0 / 2.2)), 1.0);
}
