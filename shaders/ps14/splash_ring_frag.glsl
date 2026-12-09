#version 330 core

in vec2  vUV;
in float vR;
in vec3  vWorld;

uniform float uAlpha;
uniform int   uStyle; // 0 = bright crown crest, 1 = broad foam wash

out vec4 fragColor;

void main() {
    float r = vR;
    if (r > 1.0) discard;

    if (uStyle == 0) {
        // A thin, bright crest of thrown water with a faint inner skirt.
        float crest = exp(-pow((r - 0.90) / 0.055, 2.0));
        float inner = smoothstep(0.30, 0.74, r) * (1.0 - smoothstep(0.82, 0.97, r));
        float a = uAlpha * (crest + inner * 0.10);
        vec3 col = mix(vec3(0.70, 0.82, 0.96), vec3(1.0), crest);
        fragColor = vec4(col, a);
    } else {
        // Foam: patchy lanes and bubbles, not a clean circle.
        float lanes = sin(r * 21.0 + vWorld.x * 1.7) * sin(r * 15.0 - vWorld.z * 1.3);
        float bubbles = 0.5 + 0.5 * sin(vWorld.x * 6.1 + vWorld.z * 4.7);
        float patch = 0.55 + 0.30 * lanes + 0.15 * bubbles;
        float body = smoothstep(0.04, 0.26, r) * (1.0 - smoothstep(0.55, 1.0, r));
        float a = uAlpha * body * clamp(patch, 0.0, 1.0);
        fragColor = vec4(vec3(0.80, 0.87, 0.95), a);
    }
}
