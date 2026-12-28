#version 300 es
// Android GLES 3.00 port of master shaders/dusk/splash_ring_frag.glsl.
precision highp float;
precision highp int;

in vec2  vUV;
in float vR;
in vec3  vWorld;

uniform float uAlpha;
uniform int   uStyle; // 0 = crest waterline, 1 = foam wash
uniform sampler2D uFoamTex;
uniform float uTime;

out vec4 fragColor;

void main() {
    float r = vR;
    if (r > 1.0) discard;

    // Two octaves of foam cells, sampled in world space so neighbouring
    // splashes do not share a pattern.
    vec2 world = vWorld.xz;
    float n1 = texture(uFoamTex, world * 0.62 + vec2(uTime * 0.020, 0.0)).r;
    float n2 = texture(uFoamTex, world * 1.31 - vec2(0.0, uTime * 0.030)).g;
    float lace = clamp(n1 * 0.85 + n2 * 0.55, 0.0, 1.0);

    if (uStyle == 0) {
        // Bright waterline where the crown meets the surface.
        float band = exp(-pow((r - 0.88) / 0.075, 2.0));
        float a = uAlpha * band * smoothstep(0.12, 0.44, lace);
        vec3 col = mix(vec3(0.45, 0.55, 0.62), vec3(0.72, 0.76, 0.78), lace);
        fragColor = vec4(col, a);
    } else {
        // Foam wash: dense lace near the impact, thinning into streaks.
        float body = smoothstep(0.02, 0.20, r) * (1.0 - smoothstep(0.45, 1.0, r));
        float foam = smoothstep(0.22, 0.78, lace);
        float a = uAlpha * body * (0.25 + 0.75 * foam);
        vec3 col = mix(vec3(0.34, 0.42, 0.48), vec3(0.66, 0.70, 0.71), foam);
        fragColor = vec4(col, a);
    }
}
