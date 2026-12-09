#version 330 core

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
    gl_PointSize = clamp(aSize * uPxScale / max(clip.w, 0.1), 1.5, 64.0);
    vAlpha = aAlpha;
    vSoft = aSoft;
}
