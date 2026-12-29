#version 330 core

// 56k procedural snow streaks. No per-particle buffer is uploaded: the vertex
// shader derives position, drift and streak shape from gl_InstanceID. The last
// 16k instances are low blowing snow that skims the ground around the camera.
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
    bool drift = id > 40000.0;
    float h1 = hash11(id * 1.13 + 1.7);
    float h2 = hash11(id * 2.31 + 4.1);
    float h3 = hash11(id * 3.77 + 9.3);
    float h4 = hash11(id * 5.19 + 2.3);
    float h5 = hash11(id * 7.71 + 6.1);

    vec3 center;
    vec3 vel;
    float size;
    float streakMul;
    float nearFade;
    float farFade;
    float alphaMul;

    if (drift) {
        // Blowing snow: long, fast streaks in a low layer over the snow.
        vec3 box = vec3(46.0, 3.4, 46.0);
        float speed = 1.45 + 1.15 * h4;
        vec3 wind = vec3(uWind.x * 2.0, -0.12 - 0.30 * h2, uWind.z * 1.65) * speed;
        vec3 base = vec3(h1, h2, h3) * box;
        vec3 q = base + wind * uTime;
        vec2 rel = mod(q.xz - uCamPos.xz + box.xz * 0.5, box.xz) - box.xz * 0.5;
        float y = mod(q.y, box.y);
        center = vec3(uCamPos.x + rel.x, 0.10 + y, uCamPos.z + rel.y);
        vel = wind + vec3(0.0, sin(uTime * 2.0 + id) * 0.35, 0.0);
        float dist = length(center - uCamPos);
        size = mix(0.0060, 0.0125, h5);
        size = max(size, dist * 0.00055);
        float vlen0 = length(vec2(dot(vel, uCamRight), dot(vel, uCamUp)));
        streakMul = 4.4 + 3.2 * clamp(vlen0 / 10.0, 0.0, 1.0);
        nearFade = smoothstep(0.8, 3.0, dist);
        farFade = 1.0 - smoothstep(24.0, 38.0, dist);
        alphaMul = mix(0.16, 0.38, hash11(id * 11.7 + 1.1));
    } else {
        // Falling snow: fine flakes with a motion streak along their fall path.
        vec3 box = vec3(92.0, 46.0, 92.0);
        float speed = 0.55 + 0.9 * h4;
        vec3 wind = uWind * speed;
        vec3 base = vec3(h1, h2, h3) * box;
        vec3 q = base + wind * uTime;
        vec3 rel = mod(q - uCamPos + box * 0.5, box) - box * 0.5;
        center = uCamPos + rel;
        vel = wind + vec3(sin(uTime * 1.3 + id), -0.5, cos(uTime * 1.1 + id * 0.7)) * 0.9;
        float dist = length(center - uCamPos);
        size = mix(0.0075, 0.0165, h5);
        size = max(size, dist * 0.00070);
        float vlen0 = length(vec2(dot(vel, uCamRight), dot(vel, uCamUp)));
        streakMul = 3.2 + 3.4 * clamp(vlen0 / 8.0, 0.0, 1.0);
        nearFade = smoothstep(0.55, 2.2, dist);
        farFade = 1.0 - smoothstep(30.0, 44.0, dist);
        alphaMul = mix(0.55, 0.95, hash11(id * 11.7 + 1.1));
    }

    vec2 vp = vec2(dot(vel, uCamRight), dot(vel, uCamUp));
    float vlen = length(vp);
    vec2 axis = vlen > 0.02 ? vp / vlen : normalize(vec2(0.2, -1.0));
    vec2 side = vec2(-axis.y, axis.x);
    float streak = size * streakMul;
    vec2 qd = aUV * 2.0 - 1.0;
    vec2 off = side * qd.x * size + axis * qd.y * streak;
    vec3 wp = center + uCamRight * off.x + uCamUp * off.y;

    vUV = aUV;
    vSeed = hash11(id * 9.13 + 3.9);
    vAlpha = nearFade * farFade * alphaMul;
    gl_Position = uViewProj * vec4(wp, 1.0);
}
