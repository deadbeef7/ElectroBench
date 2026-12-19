#version 300 es
// Android GLES 3.00 port of vita/shaders/pole/sky_vert.glsl.
precision highp float;
precision highp int;

layout(location = 0) in vec3 aPos;

uniform mat4 uViewProj;
uniform mat4 uModel;

out highp vec3 vDir;

void main() {
    vec4 w = uModel * vec4(aPos, 1.0);
    vDir = w.xyz;
    gl_Position = uViewProj * w;
}
