// Hand-ported from ElectroBench v0.6 shaders/pole/shadow_vert.glsl for vitaGL /
// SceShaccCg (GLSL ES 1.00, shared by the Vita and Android GLES builds).
//
// One map over the corridor, built once from the static batch: the scene never
// moves and neither does the sun, so this pass only ever runs on the first
// frame.
#version 100
precision highp float;

attribute vec3 aPos;

uniform mat4 uLightVP;
uniform float uDepthPush;   // NDC, away from the light: stands in for polygon offset

void main() {
    gl_Position = uLightVP * vec4(aPos, 1.0);
    // Storing the caster a little further from the sun is the portable half of
    // the classic polygon offset, which the Vita's GL does not guarantee: the
    // receiver's own depth then stays in front of its shadow and does not
    // speckle.
    gl_Position.z += uDepthPush * gl_Position.w;
}
