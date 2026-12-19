#version 300 es
// Android GLES 3.00 port of vita/shaders/pole/shadow_vert.glsl.
precision highp float;
precision highp int;

layout(location = 0) in vec3 aPos;

uniform mat4 uLightVP;
uniform float uDepthPush;   // NDC, away from the light

void main() {
    gl_Position = uLightVP * vec4(aPos, 1.0);
    gl_Position.z += uDepthPush * gl_Position.w;
}
