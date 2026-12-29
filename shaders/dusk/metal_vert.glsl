#version 330 core

// Polished metal sphere (vertex stage). One instance per ball.
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec4 iSphere; // xyz = centre, w = radius
layout(location = 3) in vec4 iTint;   // rgb = metal tint

uniform mat4 uViewProj;

out vec3 vWorld;
out vec3 vNormal;
flat out vec3 vTint;
flat out int vSelf;

void main() {
    vec4 world = vec4(aPos * iSphere.w + iSphere.xyz, 1.0);
    vWorld = world.xyz;
    vNormal = aNormal;
    vTint = iTint.rgb;
    vSelf = gl_InstanceID;
    gl_Position = uViewProj * world;
}
