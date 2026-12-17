#version 300 es
precision highp float;
precision highp int;
in vec2  vUV;
in float vH;
in vec3  vWorld;
in vec3  vNormal;

uniform sampler2D uFoamTex;
uniform vec3  uEyePos;
uniform vec3  uSunDir;
uniform vec4  uBall; // xyz = centre of the ball, w = its radius
uniform float uAlpha;
uniform float uTime;
uniform float uSeed;

out vec4 fragColor;

void main() {
    // The ball is solid, so water cannot fill it. Discard the fragments that
    // fall inside it, so no sheet or jet paints over the sphere.
    if (distance(vWorld, uBall.xyz) < uBall.w) discard;

    vec3 L = normalize(uSunDir);
    vec3 V = normalize(uEyePos - vWorld);
    // A thin sheet shows one face to the eye: use that face's normal.
    vec3 N = normalize(vNormal);
    if (dot(N, V) < 0.0) N = -N;
    float NoL = clamp(dot(N, L), 0.0, 1.0);
    float NoV = clamp(dot(N, V), 0.0, 1.0);

    // Lacy cells, stretched upward along the falling sheet and sliding down it
    // as the water falls back.
    float drift = uTime * 1.35 + uSeed * 3.7;
    vec2 fuv = vec2(vUV.x * 10.0, vH * 5.0 + drift);
    float cell = texture(uFoamTex, fuv).r;
    float lace = texture(uFoamTex, fuv * 2.17 + vec2(0.31, 0.72)).g;
    float foam = clamp(cell * 0.80 + lace * 0.45, 0.0, 1.0);

    float crest = smoothstep(0.42, 1.0, vH);
    foam = clamp(mix(foam, 1.0, crest * 0.42), 0.0, 1.0);

    // Thin places in the sheet break into holes, denser at the crest.
    float holes = smoothstep(0.08, 0.34, foam);
    float a = uAlpha * mix(0.35, 1.0, crest) * holes;
    a *= smoothstep(0.0, 0.12, vH);              // welds to the sea at the foot
    a *= mix(1.0, 0.55, pow(1.0 - NoV, 2.0));    // thinner when seen edge-on

    // Thick water is dark teal; aerated water turns to white foam.
    vec3 body = vec3(0.045, 0.070, 0.085);
    vec3 foamCol = vec3(0.54, 0.59, 0.62) * (0.38 + 0.62 * NoL);
    vec3 col = mix(body, foamCol, foam);

    // Low sun burning through the thin part of the crest.
    float through = pow(clamp(dot(-V, L), 0.0, 1.0), 2.2);
    col += vec3(1.00, 0.70, 0.62) * through * crest * 0.85;
    // Soft sky sheen on the windward face.
    col += vec3(0.64, 0.60, 0.76) * pow(NoV, 6.0) * foam * 0.35;

    fragColor = vec4(col, clamp(a, 0.0, 1.0));
}
