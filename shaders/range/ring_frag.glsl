#version 330 core

// Scene 1 -- horizontal laser-scanner rings (exploded-assembly gates).
// Emissive HDR band with bright dashes that sweep around the ring and a thin
// flicker, so the gate reads as an active scanner rather than a plain strip.

in vec3 vWorldPos;
in vec3 vNormal;
in vec2 vUV;

out vec4 fragColor;

uniform vec3 uColor;
uniform vec3 uEye;
uniform float uIntensity;
uniform float uTime;
uniform float uRingIndex;

void main() {
    float along = vUV.x;
    float V = vUV.y;                       // 0 bottom edge, 1 top edge
    float edgeFade = 0.55 + 0.45 * sin(V * 3.14159265);
    float sweep = 0.5 + 0.5 * sin(along * 6.2831853 * 5.0 + uTime * 2.2 + uRingIndex * 1.9);
    sweep = 0.30 + 0.70 * smoothstep(0.25, 0.95, sweep);
    float dotPattern = 0.82 + 0.18 * sin(along * 6.2831853 * 60.0 + uTime * 3.0 + uRingIndex);
    float flicker = 0.93 + 0.07 * sin(uTime * 15.0 + uRingIndex * 3.1 + along * 40.0);
    float facing = 0.70 + 0.30 * abs(dot(normalize(vNormal), normalize(uEye - vWorldPos)));
    vec3 c = uColor * uIntensity * edgeFade * sweep * dotPattern * flicker * facing;
    fragColor = vec4(c, 1.0);
}
