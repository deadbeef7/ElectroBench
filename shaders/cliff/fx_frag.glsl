#version 330 core

in vec2 vUV;
in vec2 vLocal;
in float vAlpha;
in float vSeed;
in float vKind;
in vec3 vTint;

out vec4 fragColor;

uniform float uTime;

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
        p = mat2(0.80, -0.60, 0.60, 0.80) * p * 2.08 + 11.7;
        a *= 0.5;
    }
    return n;
}

void main() {
    float r = length(vLocal);
    if (r > 1.0) discard;
    vec3 col = vec3(0.0);

    if (vKind < 0.5) {
        // Volumetric-looking fireball: noisy yellow-white core to red edges.
        vec2 uv = vLocal * 0.5 + 0.5;
        vec2 p = uv * 3.2 + vec2(vSeed * 19.3, vSeed * 7.1);
        p += vec2(uTime * 0.55, -uTime * 0.85) * (0.7 + vSeed);
        float n = fbm(p);
        float n2 = fbm(p * 2.3 + 3.7);
        float shape = 1.0 - smoothstep(0.05, 0.72, r + (n - 0.48) * 0.62 + (n2 - 0.5) * 0.20);
        float core = exp(-r * r * 4.2) * (0.55 + 0.9 * n2);
        vec3 hot = mix(vec3(1.0, 0.18, 0.02), vec3(1.0, 0.78, 0.42), clamp(core * 1.4, 0.0, 1.0));
        col = hot * (0.45 + 2.3 * core) * shape * vAlpha;
        col *= vTint;
    } else if (vKind < 1.5) {
        // Expanding shock ring: thin lens-like compression at the blast front.
        float ra = (r - 0.86) / 0.045;
        float rb = (r - 0.72) / 0.12;
        float ring = exp(-ra * ra);
        float inner = exp(-rb * rb) * 0.18;
        col = vTint * (ring * 1.35 + inner * 0.6) * vAlpha;
        col *= smoothstep(1.0, 0.86, r);
    } else {
        // Embers and sparks.
        float spark = exp(-r * r * 16.0) + exp(-r * r * 3.0) * 0.22;
        col = vTint * spark * vAlpha * 8.0;
    }
    fragColor = vec4(col, 1.0);
}
