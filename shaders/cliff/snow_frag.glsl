#version 330 core

in vec2 vUV;
in float vAlpha;
in float vSeed;

out vec4 fragColor;

uniform vec3 uSunColor;
uniform float uHdrOut;

void main() {
    vec2 q = vUV * 2.0 - 1.0;
    // Tapered streak: thin bright core, soft halo and faded ends.
    float ends = smoothstep(1.0, 0.06, abs(q.y));
    float core = exp(-q.x * q.x * 20.0) * ends * (0.72 + 0.28 * (1.0 - abs(q.y)));
    float halo = exp(-q.x * q.x * 5.5 - q.y * q.y * 2.2) * 0.16;
    float a = (core + halo) * vAlpha;
    if (a < 0.004) discard;
    vec3 col = mix(vec3(0.80, 0.88, 1.0), vec3(1.0, 0.95, 0.86), vSeed * 0.45);
    col *= 1.05 + 0.28 * dot(uSunColor, vec3(0.333));
    if (uHdrOut < 0.5) col = pow(col / (col + 1.0), vec3(1.0 / 2.2));
    fragColor = vec4(col, a);
}
