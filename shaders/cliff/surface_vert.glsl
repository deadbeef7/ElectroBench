#version 330 core

// Shared geometry pass for terrain, airbase buildings, instanced pines and
// dynamic instanced boxes (hangar sheets, debris). One instance record carries
// a model matrix, a tint/seed and a material override/emissive.
//
// Besides world position and normal, every vertex carries metric face
// coordinates (vLocal) so the fragment shader can lay out corrugation, board
// seams, planks and needle sprays in real units:
//   aInst2.w = 0  static meshes and instanced pines: the mesh UVs (metres
//                 along the face edges for built geometry, card coordinates
//                 for foliage),
//   aInst2.w = 1  dynamic boxes: position in the box's own frame, in metres,
//   aInst2.w = 2  far-LOD foliage: card coordinates, drawn without cut-outs.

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
layout(location = 10) in vec4 aInst2; // material override (<0 keep), emissive, unused, local mode

uniform mat4 uViewProj;
uniform sampler2D uTrailTex;
uniform float uTime;

// Coarse value noise for the snowfield relief displaced in the vertex shader:
// wind drifts a couple of metres long, which the 0.6 m terrain grid resolves.
float vhash(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}
float vnoise2(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = vhash(i);
    float b = vhash(i + vec2(1.0, 0.0));
    float c = vhash(i + vec2(0.0, 1.0));
    float d = vhash(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}
float SnowReliefY(vec2 p) {
    vec2 wdir = normalize(vec2(4.2, 1.7));
    float warp = vnoise2(p * 0.21 + 3.0);
    float along = dot(p, wdir) * 7.8 + warp * 3.2;
    float driftPatch = smoothstep(0.36, 0.74, vnoise2(p * 0.055 + 9.0));
    float sast = sin(along) * (0.25 + 0.75 * driftPatch) * 0.55;
    float dune = vnoise2(p * 0.75 + 1.3) - 0.5;
    float fine = vnoise2(p * 4.2 + 7.7) - 0.5;
    return (sast * 0.45 + dune * 1.1 + fine * 0.28) * 0.10;
}

out vec3 vWorld;
out vec3 vNormal;
out vec2 vUV;
out vec4 vColor;
out float vMat;
out float vSeed;
out float vEmissive;
out float vTrail;
out float vHeight;
out vec3 vLocal;
out float vMode;

void main() {
    mat4 model = mat4(aM0, aM1, aM2, aM3);
    vec3 wp = (model * vec4(aPos, 1.0)).xyz;
    vec3 wn = normalize(mat3(model) * aNormal);

    vLocal = (aInst2.w > 0.5 && aInst2.w < 1.5) ? wp - model[3].xyz : vec3(aUV, 0.0);
    vMode = aInst2.w;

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

    // Snowfield relief: only the flat valley floor carries sastrugi; the
    // ranges are steep rock and keep the modelled height.
    if (aMat < 0.5) wp.y += SnowReliefY(wp.xz) * smoothstep(1.5, 0.3, wp.y);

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
