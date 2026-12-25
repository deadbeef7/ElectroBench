#version 330 core

// Scene 1 shadow pass: same exploded-part displacement as the visible MP5s,
// so a separated receiver casts the shadow of its separated parts.

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec4 aTangent;
layout(location = 3) in vec2 aUV;
layout(location = 4) in vec4 iModel0;
layout(location = 5) in vec4 iModel1;
layout(location = 6) in vec4 iModel2;
layout(location = 7) in vec4 iModel3;
layout(location = 8) in vec4 iExtra;

uniform mat4 uLightVP;
uniform vec3 uPartShift;
uniform float uPartYaw;

void main() {
    float ex = clamp(iExtra.x, 0.0, 1.0);
    vec3 p = aPos + uPartShift * ex;
    float ang = uPartYaw * ex;
    float ca = cos(ang), sa = sin(ang);
    p = vec3(p.x * ca - p.z * sa, p.y, p.x * sa + p.z * ca);
    mat4 model = mat4(iModel0, iModel1, iModel2, iModel3);
    gl_Position = uLightVP * model * vec4(p, 1.0);
}
