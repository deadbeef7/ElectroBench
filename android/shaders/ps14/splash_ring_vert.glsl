#version 300 es
// Android GLES 3.00 port of master shaders/dusk/splash_ring_vert.glsl.
precision highp float;
precision highp int;

// Foam ribbon left by an impact. The unit grid is laid on the water and every
// vertex is pushed onto the wave surface, so the foam rides the swell instead
// of floating on a flat disc.

layout(location = 0) in vec2 aCorner;

uniform mat4  uViewProj;
uniform vec3  uCenter;
uniform float uRadius;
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
    vec2 xz = uCenter.xz + aCorner * uRadius;
    float dist = length(xz - uEyePos.xz);
    vec3 p = vec3(xz.x, waveHeight(xz, uTime, dist) + 0.05, xz.y);
    vUV = aCorner;
    vR = length(aCorner);
    vWorld = p;
    gl_Position = uViewProj * vec4(p, 1.0);
}
