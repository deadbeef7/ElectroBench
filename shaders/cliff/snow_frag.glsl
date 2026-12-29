#version 330 core

in vec2 vUV;
in float vAlpha;
in float vSeed;

out vec4 fragColor;

uniform vec3 uSunColor;
uniform float uHdrOut;

void main() {
    vec2 q = vUV * 2.0 - 1.0;
    // Soft elongated flake: sharp core with a cold halo.
    float d = length(q * vec2(1.0, 0.72));
    float core = smoothstep(1.0, 0.20, d);
    float halo = smoothstep(1.0, 0.42, d) * 0.16;
    float a = (core + halo) * vAlpha;
    if (a < 0.004) discard;
    vec3 col = mix(vec3(0.76, 0.85, 1.0), vec3(1.0, 0.93, 0.82), vSeed * 0.35);
    col *= 1.15 + 0.35 * dot(uSunColor, vec3(0.333));
    if (uHdrOut < 0.5) col = pow(col / (col + 1.0), vec3(1.0 / 2.2));
    fragColor = vec4(col, a);
}
