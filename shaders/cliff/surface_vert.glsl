#version 330 core

// Shared geometry pass for terrain, airbase buildings, instanced pines and
// dynamic instanced boxes (debris, snowmobile). One instance record carries
// a model matrix, a tint/seed and a material override/emissive.

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUV;
layout(location = 3) in vec4 aColor;
layout(location = 4) in float aMat;

layout(location = 5) in vec4 aM0;
layout(location = 6) in vec4 aM1;
layout(location = 7) in vec4 aM2;
layout(location = 8) in vec4 aM3;
layout(location = 9) in vec4 aInst;   // tint rgb, seed
layout(location = 10) in vec4 aInst2; // material override (<0 keep), emissive

uniform mat4 uViewProj;
uniform sampler2D uTrailTex;
uniform float uTime;

out vec3 vWorld;
out vec3 vNormal;
out vec2 vUV;
out vec4 vColor;
out float vMat;
out float vSeed;
out float vEmissive;
out float vTrail;
out float vHeight;

void main() {
    mat4 model = mat4(aM0, aM1, aM2, aM3);
    vec3 wp = (model * vec4(aPos, 1.0)).xyz;
    vec3 wn = normalize(mat3(model) * aNormal);

    // Layered wind sway on pine trees: trunk stays, tips whip. Snow cards
    // (material 16) ride the same sway so they stay on their boughs.
    if (aMat > 10.5 || (aMat > 15.5 && aMat < 16.5)) {
        float h = clamp(aPos.y / 8.0, 0.0, 1.0);
        float h2 = h * h;
        float ph = aInst.a * 6.2831853 + aPos.y * 0.35;
        float sway = (sin(uTime * 1.35 + ph) * 0.05
                    + sin(uTime * 2.70 + ph * 1.7) * 0.02
                    + sin(uTime * 0.62 + ph * 0.4) * 0.015) * h2;
        wp.x += sway;
        wp.z += sway * 0.35;
    }

    float trail = 0.0;
    if (aMat < 0.5) {
        vec2 tuv = vec2((wp.x + 12.0) / 24.0, (wp.z - 15.0) / 70.0);
        if (tuv.x > 0.0 && tuv.x < 1.0 && tuv.y > 0.0 && tuv.y < 1.0) {
            trail = texture(uTrailTex, tuv).r;
            wp.y -= trail * 0.34;
        }
    }

    vWorld = wp;
    vNormal = wn;
    vUV = aUV;
    vColor = vec4(aColor.rgb * aInst.rgb, aColor.a);
    vMat = aInst2.x >= 0.0 ? aInst2.x : aMat;
    vSeed = aInst.a;
    vEmissive = aInst2.y;
    vTrail = trail;
    vHeight = wp.y;

    gl_Position = uViewProj * vec4(wp, 1.0);
}
