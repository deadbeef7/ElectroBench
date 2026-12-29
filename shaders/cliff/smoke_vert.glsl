#version 330 core

// Instanced soft billboard for smoke grenades and explosion smoke.
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUV;
layout(location = 2) in vec3 aCenter;
layout(location = 3) in vec4 aParams; // size, rotation, alpha, seed
layout(location = 4) in vec4 aExtra;  // kind, tint r, g, b

uniform mat4 uViewProj;
uniform vec3 uCamRight;
uniform vec3 uCamUp;
uniform vec3 uEyePos;

out vec2 vUV;
out vec2 vLocal;
out vec3 vCenter;
out vec3 vRight;
out vec3 vUp;
out vec3 vViewDir;
out float vAlpha;
out float vSeed;
out float vKind;
out vec3 vTint;
out float vSize;

void main() {
    vec2 q = aPos * 2.0 - 1.0;
    float rot = aParams.y;
    float cs = cos(rot), sn = sin(rot);
    vec2 r = vec2(q.x * cs - q.y * sn, q.x * sn + q.y * cs);
    vec3 right = normalize(uCamRight);
    vec3 up = normalize(uCamUp);
    float size = aParams.x;
    vec3 wp = aCenter + (right * r.x + up * r.y) * size;

    vUV = aUV;
    vLocal = r;
    vCenter = aCenter;
    vRight = right;
    vUp = up;
    vViewDir = normalize(uEyePos - aCenter);
    vAlpha = aParams.z;
    vSeed = aParams.w;
    vKind = aExtra.x;
    vTint = aExtra.yzw;
    vSize = size;

    gl_Position = uViewProj * vec4(wp, 1.0);
}
