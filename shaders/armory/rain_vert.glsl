#version 330 core

// Scene 1 -- falling rain in the Armory of the Abyss.
// One segment per drop: each instance is a two-vertex line, built from
// gl_InstanceID and the index (0 = head, 1 = tail) with no vertex buffer. Drops
// wrap in a box around the eye, fall at their own speed and stop at the basin
// film. Streaks light up as they pass close to the central beam and are drawn
// additively, so the dark shaft keeps its depth and the beam gets a wet halo.

uniform mat4 uViewProj;
uniform vec3 uEye;
uniform vec3 uBeamColor;
uniform float uTime;
uniform float uWaterLevel;

out vec3 vColor;
out float vAlpha;

float Hash(float n) {
    return fract(sin(n * 12.9898) * 43758.5453);
}

void main() {
    float drop = float(gl_InstanceID);
    float tip = float(gl_VertexID);            // 0 = head, 1 = tail
    vec3 box = vec3(20.0, 16.0, 20.0);

    float h1 = Hash(drop * 1.37 + 0.11);
    float h2 = Hash(drop * 2.71 + 0.53);
    float h3 = Hash(drop * 4.13 + 0.97);
    float h4 = Hash(drop * 5.59 + 1.31);
    float speed = 8.0 + 5.0 * h4;
    float len = speed * 0.030;                 // shutter smear, 0.24 .. 0.39 m

    // xz wraps around the eye; y is anchored so the drops reach the basin.
    vec3 head;
    head.x = uEye.x + mod(h1 * box.x - uEye.x, box.x) - box.x * 0.5;
    head.z = uEye.z + mod(h3 * box.z - uEye.z, box.z) - box.z * 0.5;
    head.y = uEye.y + mod(h2 * box.y - speed * uTime, box.y) - 6.5;
    // The tail trails up and a little downwind of the head.
    vec3 p = head + vec3(0.16, 1.0, 0.05) * len * tip;

    float d = length(p - uEye);
    float nearFade = smoothstep(0.30, 1.10, d);
    float farFade = 1.0 - smoothstep(7.0, 14.0, d);
    float under = smoothstep(uWaterLevel, uWaterLevel + 0.06, head.y);

    // The beam column is the light source: drops near the axis burn bright.
    float r = length(head.xz);
    float beamGlow = 0.30 + 2.0 / (1.0 + 1.8 * r * r);
    vec3 c = mix(vec3(0.62, 0.72, 0.86), uBeamColor, 0.70) * (0.50 + 0.70 * beamGlow);

    float a = (0.06 + 0.15 * beamGlow) * nearFade * farFade * under
            * (0.55 + 0.45 * h3);
    a *= (tip > 0.5) ? 0.22 : 1.0;

    vColor = c;
    vAlpha = a;
    gl_Position = uViewProj * vec4(p, 1.0);
}
