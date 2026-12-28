#version 300 es
// Android GLES 3.00 port of master shaders/dusk/splash_vert.glsl.
precision highp float;
precision highp int;

// Water splash: droplets (hard points) and mist (soft points).
layout(location = 0) in vec3 aPos;
layout(location = 1) in float aAlpha;
layout(location = 2) in float aSize;
layout(location = 3) in float aSoft;

uniform mat4 uViewProj;
uniform float uPxScale; // pixels per world unit at one metre

out float vAlpha;
out float vSoft;

void main() {
    vec4 clip = uViewProj * vec4(aPos, 1.0);
    gl_Position = clip;
    float px = clamp(aSize * uPxScale / max(clip.w, 0.1), 1.5, 96.0);
    // A droplet that passes close to the eye must not swell into a ball. Mist
    // keeps its width, or the spray turns into dots.
    gl_PointSize = (aSoft > 0.5) ? px : min(px, 18.0);
    vAlpha = aAlpha;
    vSoft = aSoft;
}
