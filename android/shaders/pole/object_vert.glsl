#version 300 es
// Android GLES 3.00 port of vita/shaders/pole/object_vert.glsl.
precision highp float;
precision highp int;

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec3 aColor;
layout(location = 3) in float aMat;
layout(location = 4) in float aAlpha;

uniform mat4 uViewProj;
uniform mat4 uModel;

out highp vec3 vWorld;
out highp vec3 vNormal;
out highp vec3 vColor;
flat out highp float vMat;
out highp float vAlpha;

void main() {
    vec4 w = uModel * vec4(aPos, 1.0);
    vWorld = w.xyz;

    vec3 n = mat3(uModel) * aNormal;
    float nLen = length(n);
    vNormal = nLen > 1e-6 ? n / nLen : vec3(0.0, 1.0, 0.0);
    vColor = aColor;
    vMat = aMat;
    vAlpha = aAlpha;
    gl_Position = uViewProj * w;
}
