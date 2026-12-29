#version 330 core

// 48k procedural snow streaks. No per-particle buffer is uploaded: the vertex
// shader derives position, drift and streak shape from gl_InstanceID.
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUV;

uniform mat4 uViewProj;
uniform vec3 uCamPos;
uniform vec3 uCamRight;
uniform vec3 uCamUp;
uniform vec3 uWind;
uniform float uTime;

out vec2 vUV;
out float vAlpha;
out float vSeed;

float hash11(float n) {
    float x = sin(n * 127.1 + 311.7) * 43758.5453;
    return fract(x);
}

void main() {
    float id = float(gl_InstanceID) + 1.0;
    vec3 box = vec3(92.0, 46.0, 92.0);
    vec3 base = vec3(hash11(id * 1.13 + 1.7), hash11(id * 2.31 + 4.1),
                     hash11(id * 3.77 + 9.3)) * box;
    float speed = 0.55 + 0.9 * hash11(id * 5.19 + 2.3);
    vec3 wind = uWind * speed;
    vec3 q = base + wind * uTime;
    vec3 rel = mod(q - uCamPos + box * 0.5, box) - box * 0.5;
    vec3 center = uCamPos + rel;

    float dist = length(center - uCamPos);
    float size = mix(0.018, 0.044, hash11(id * 7.71 + 6.1));
    size = max(size, dist * 0.00110);

    // Visible streak runs along the screen projection of the fall velocity.
    vec3 vel = wind + vec3(sin(uTime * 1.3 + id), -0.5, cos(uTime * 1.1 + id * 0.7)) * 0.7;
    vec2 vp = vec2(dot(vel, uCamRight), dot(vel, uCamUp));
    float vlen = length(vp);
    vec2 axis = vlen > 0.02 ? vp / vlen : normalize(vec2(0.2, -1.0));
    vec2 side = vec2(-axis.y, axis.x);
    float streak = size * (1.15 + 2.6 * clamp(vlen / 9.0, 0.0, 1.0));
    vec2 qd = aUV * 2.0 - 1.0;
    vec2 off = side * qd.x * size + axis * qd.y * streak;
    vec3 wp = center + uCamRight * off.x + uCamUp * off.y;

    vUV = aUV;
    vSeed = hash11(id * 9.13 + 3.9);
    float nearFade = smoothstep(0.7, 3.0, dist);
    float farFade = 1.0 - smoothstep(28.0, 42.0, dist);
    vAlpha = nearFade * farFade * mix(0.38, 0.78, hash11(id * 11.7 + 1.1));
    gl_Position = uViewProj * vec4(wp, 1.0);
}
