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

// Blackbody emission ramp: deep red soot glow, orange flame body, yellow
// mid-tones and a white-hot core, like a real incandescent fire.
vec3 FireRamp(float t) {
    t = clamp(t, 0.0, 1.0);
    vec3 c = vec3(0.0);
    c += vec3(0.24, 0.014, 0.002) * smoothstep(0.00, 0.34, t);
    c += vec3(0.30, 0.072, 0.009) * smoothstep(0.22, 0.62, t);
    c += vec3(0.34, 0.204, 0.061) * smoothstep(0.50, 0.86, t);
    c += vec3(0.34, 0.312, 0.250) * smoothstep(0.76, 1.00, t);
    return c;
}

void main() {
    float r = length(vLocal);
    if (vKind < 1.5 && r > 1.0) discard;
    if (vKind > 2.5 && r > 1.0) discard;
    vec3 col = vec3(0.0);

    if (vKind < 0.5) {
        // Turbulent fireball: domain-warped noise tears the silhouette into
        // rolling flame tongues, with a hot yellow core and dark red edges.
        vec2 uv = vLocal * 0.5 + 0.5;
        vec2 p = uv * 3.8 + vec2(vSeed * 19.3, vSeed * 7.1);
        p += vec2(uTime * 0.80, -uTime * 1.05) * (0.6 + vSeed);
        vec2 w = vec2(fbm(p * 0.8 + 2.1), fbm(p * 0.8 + 9.7)) - 0.5;
        float n = fbm(p + w * 1.5);
        float n2 = fbm(p * 2.6 + w * 2.0 + 4.7);
        float turb = n * 0.65 + n2 * 0.35;
        // Ridged noise gives rounded, cauliflower-like lobes with dark creases.
        float billow = abs(2.0 * fbm(p * 1.7 + w * 2.5) - 1.0);
        float shape = 1.0 - smoothstep(0.10, 0.78, r + (turb - 0.5) * 0.86 +
                                       (w.x - 0.5) * 0.18 * smoothstep(0.2, 0.8, r));
        float tongues = smoothstep(0.30, 0.85, n2 * 0.60 +
                                   (1.0 - smoothstep(0.15, 0.90, r)) * 0.65);
        // Fake volume: the billboard is shaded as a lumpy ball, so the hot
        // gas is thickest in the middle and thins out toward the silhouette.
        float vol = sqrt(max(1.0 - min(r * r, 1.0), 0.0));
        float core = exp(-r * r * 5.5) * (0.40 + 0.95 * n);
        float temp = clamp((core * 1.30 + tongues * 0.30) * (0.45 + 1.6 * billow)
                           * (0.62 + 0.55 * vol), 0.0, 1.0);
        // Erosion: a second octave eats holes into the cooler outer flame.
        float erode = smoothstep(0.24, 0.62, n2 + vol * 0.42 - r * 0.30);
        vec3 hot = FireRamp(temp);
        float soot = smoothstep(0.50, 0.80, turb) * (0.45 + 0.55 * r);
        hot *= 1.0 - soot * 0.88;
        hot *= 0.32 + 0.68 * smoothstep(0.02, 0.30, billow);
        // White-hot flecks of burning ember carried inside the fireball.
        float flecks = smoothstep(0.93, 1.0, n2) * smoothstep(0.20, 0.65, temp);
        hot += vec3(1.0, 0.90, 0.70) * flecks * 0.22;
        col = hot * (0.06 + 0.36 * temp + 0.72 * temp * temp * temp)
              * shape * shape * vAlpha * (0.52 + 0.48 * erode) * (0.66 + 0.44 * vol);
        col *= vTint;
    } else if (vKind < 1.5) {
        // Expanding shock ring: thin lens-like compression at the blast front.
        float ra = (r - 0.86) / 0.045;
        float rb = (r - 0.72) / 0.12;
        float ring = exp(-ra * ra);
        float inner = exp(-rb * rb) * 0.18;
        col = vTint * (ring * 1.35 + inner * 0.6) * vAlpha;
        col *= smoothstep(1.0, 0.86, r);
    } else if (vKind < 2.5) {
        // Elongated embers and sparks with a white-hot head.
        float sx = exp(-vLocal.x * vLocal.x * 60.0);
        float sy = smoothstep(1.0, 0.0, abs(vLocal.y) / 3.2) * exp(-vLocal.y * vLocal.y * 1.1);
        float core = exp(-vLocal.x * vLocal.x * 25.0 - vLocal.y * vLocal.y * 4.0);
        vec3 hot = mix(vTint, vec3(1.0, 0.84, 0.58), 0.55 * core);
        col = hot * (sx * sy * 1.5 + core * 0.65) * vAlpha * 7.0;
    } else {
        // Soft lamp, flare and headlight glow.
        float glow = exp(-r * r * 6.0) * (1.0 - smoothstep(0.82, 1.0, r));
        float halo = exp(-r * r * 1.8) * 0.20;
        col = vTint * (glow + halo) * vAlpha;
    }
    fragColor = vec4(col, 1.0);
}
