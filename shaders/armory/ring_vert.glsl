#version 330 core

// Scene 1 -- instanced scanner rings. One instance per gate; the ring's height
// comes from uRingY[gl_InstanceID], so all gates draw in one instanced call.

#define kScannerRings 5
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUV;

uniform mat4 uViewProj;
uniform float uRingY[kScannerRings];
uniform float uRingRadius;
uniform float uRingHalfHeight;

out vec3 vWorldPos;
out vec3 vNormal;
out vec2 vUV;
flat out float vRingIndex;

void main() {
    int idx = gl_InstanceID;
    vec3 scale = vec3(uRingRadius, uRingHalfHeight, uRingRadius);
    vec4 wp = vec4(aPos * scale + vec3(0.0, uRingY[idx], 0.0), 1.0);
    vWorldPos = wp.xyz;
    // Inverse-transpose of a diagonal scale.
    vNormal = normalize(aNormal / scale);
    vUV = aUV;
    vRingIndex = float(idx);
    gl_Position = uViewProj * wp;
}
