#version 330 core

// Scene 1 (ARMORY OF THE ABYSS) -- instanced MP5 vertex stage.
// One model matrix per weapon, plus an explosion factor. Each of the five
// mesh parts is drawn as its own instanced batch with uPartShift/uPartYaw so a
// weapon passing a scanner ring separates into its parts and snaps back.

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec4 aTangent; // xyz + handedness
layout(location = 3) in vec2 aUV;
layout(location = 4) in vec4 iModel0;
layout(location = 5) in vec4 iModel1;
layout(location = 6) in vec4 iModel2;
layout(location = 7) in vec4 iModel3;
layout(location = 8) in vec4 iExtra;   // x = exploded-assembly factor 0..1

uniform mat4 uViewProj;
uniform vec3 uPartShift;   // local-space offset of this part at full explosion
uniform float uPartYaw;    // extra local yaw (radians) at full explosion

out vec3 vWorldPos;
out vec3 vNormal;
out vec4 vTangent;
out vec2 vUV;
out float vExplode;

void main() {
    float ex = clamp(iExtra.x, 0.0, 1.0);
    vec3 p = aPos + uPartShift * ex;
    float ang = uPartYaw * ex;
    float ca = cos(ang), sa = sin(ang);
    p = vec3(p.x * ca - p.z * sa, p.y, p.x * sa + p.z * ca);

    mat4 model = mat4(iModel0, iModel1, iModel2, iModel3);
    vec4 wp = model * vec4(p, 1.0);
    vWorldPos = wp.xyz;
    mat3 nm = mat3(model);
    vNormal = normalize(nm * aNormal);
    vTangent = vec4(normalize(nm * aTangent.xyz), aTangent.w);
    vUV = aUV;
    vExplode = ex;
    gl_Position = uViewProj * wp;
}
