#version 330 core

in vec2 vUV;
uniform float uAlpha;

out vec4 fragColor;

void main() {
    float r = length(vUV);
    if (r > 1.0) discard;
    // A bright thin crest with a soft inner wash of disturbed water.
    float crest = exp(-pow((r - 0.86) / 0.085, 2.0));
    float wash = smoothstep(0.10, 0.45, r) * (1.0 - smoothstep(0.62, 0.88, r));
    float a = uAlpha * (crest * 0.95 + wash * 0.16);
    vec3 col = vec3(0.84, 0.90, 0.98);
    fragColor = vec4(col, a);
}
