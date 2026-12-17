#version 300 es
precision highp float;
precision highp int;
// Polished metal sphere (vertex stage).
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;

uniform mat4 uViewProj;
uniform mat4 uModel;

out vec3 vWorld;
out vec3 vNormal;

void main() {
    vec4 world = uModel * vec4(aPos, 1.0);
    vWorld = world.xyz;
    // The model matrix is a uniform scale and a translation, so its upper
    // 3x3 block rotates and scales the normal without shearing it.
    vNormal = normalize(mat3(uModel) * aNormal);
    gl_Position = uViewProj * world;
}
