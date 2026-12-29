#version 330 core

// Foam ribbon left by an impact. The unit grid is laid on the water and every
// vertex is pushed onto the wave surface, so the foam rides the swell instead
// of floating on a flat disc. One instance per ring patch.

layout(location = 0) in vec2 aCorner;
layout(location = 1) in vec4 iCenterRadius; // xyz = centre, w = radius
layout(location = 2) in vec4 iStyleAlpha;   // x = style, y = alpha

uniform mat4  uViewProj;
uniform float uTime;
uniform vec3  uEyePos;
uniform float uGridCell;

#define WAVE_COUNT 16
uniform vec2  uWaveDir[WAVE_COUNT];
uniform float uWaveK[WAVE_COUNT];
uniform float uWaveAmp[WAVE_COUNT];
uniform float uWaveOmega[WAVE_COUNT];
uniform float uWavePhase[WAVE_COUNT];

out vec2  vUV;
out float vR;
out vec3  vWorld;
flat out float vStyle;
flat out float vAlpha;

const float kWavePixelAngle = 0.0018;

float bandFade(float k, float dist) {
    float lambda = 6.2831853 / k;
    float pixelFade = smoothstep(1.5, 4.0, lambda / max(dist * kWavePixelAngle, 1e-3));
    float gridFade = smoothstep(2.2, 4.2, lambda / max(uGridCell, 1e-3));
    return pixelFade * gridFade;
}

float waveHeight(vec2 p, float t, float dist) {
    float h = 0.0;
    for (int i = 0; i < WAVE_COUNT; i++) {
        float fade = bandFade(uWaveK[i], dist);
        if (fade <= 0.0) continue;
        float phase = dot(p, uWaveDir[i]) * uWaveK[i] + t * uWaveOmega[i] + uWavePhase[i];
        float c = sin(phase);
        h += uWaveAmp[i] * fade * (c + 0.20 * c * abs(c));
    }
    return h;
}

void main() {
    vec2 xz = iCenterRadius.xz + aCorner * iCenterRadius.w;
    float dist = length(xz - uEyePos.xz);
    vec3 p = vec3(xz.x, waveHeight(xz, uTime, dist) + 0.05, xz.y);
    vUV = aCorner;
    vR = length(aCorner);
    vWorld = p;
    vStyle = iStyleAlpha.x;
    vAlpha = iStyleAlpha.y;
    gl_Position = uViewProj * vec4(p, 1.0);
}
