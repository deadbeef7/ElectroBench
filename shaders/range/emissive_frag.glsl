#version 330 core

// Scene 1 -- HDR emissive for the central beam core.

in vec3 vWorldPos;
in vec3 vNormal;
in vec2 vUV;

out vec4 fragColor;

uniform vec3 uColor;
uniform vec3 uEye;
uniform float uIntensity;

void main() {
    vec3 N = normalize(vNormal);
    vec3 V = normalize(uEye - vWorldPos);
    float facing = abs(dot(N, V));
    float edge = 0.35 + 0.65 * pow(facing, 0.65);
    float filament = 0.88 + 0.12 * sin(vUV.x * 62.8318) * sin(vUV.y * 40.0);
    vec3 c = uColor * uIntensity * edge * filament;
    fragColor = vec4(c, 1.0);
}
