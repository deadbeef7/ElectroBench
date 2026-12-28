#version 300 es
// Android GLES 3.00 port of master shaders/dusk/splash_crown_frag.glsl.
precision highp float;
precision highp int;

in vec2  vUV;
in float vH;
in float vJet;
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
    float fres = pow(1.0 - NoV, 2.6);
    float crest = smoothstep(0.20, 0.92, vH);

    // Aeration pattern in cylinder space: noise stretched upward along the
    // sheet and sliding down it as the water falls back. Three independent
    // channels: billows, torn lace, fine vertical fibres.
    float drift = uTime * 1.10 + uSeed * 3.7;
    // Large clumps and torn ribbons, a few centimetres to tens of centimetres
    // across: high frequencies turned the sheet into sugar-glass speckle.
    vec2 fuv = vec2(vUV.x * 3.2 + uSeed * 0.21, vH * 1.1 - drift * 0.28);
    float cell = texture(uFoamTex, fuv).r;
    float lace = texture(uFoamTex, vec2(vUV.x * 8.0 + 0.13, vH * 2.4 - drift * 0.50)).g;
    float fil  = texture(uFoamTex, vec2(vUV.x * 21.0, vH * 0.9 - drift * 0.20)).b;

    // Foam lives in torn ribbons: a little at the foot, most of it along the
    // crest where the sheet breaks up into spray.
    float streak = lace * 0.62 + fil * 0.38;
    float foam = smoothstep(0.42 - 0.22 * crest, 0.90, streak + 0.30 * cell * crest);
    foam *= 0.26 + 0.74 * crest;
    float jetFoam = smoothstep(0.30, 0.80, streak * 0.7 + cell * 0.5);
    if (vJet > 0.5) foam = mix(jetFoam, 1.0, 0.40 * smoothstep(0.55, 1.0, vH));

    // Clear water tears open where the noise is low; ribbons stay coherent.
    float tear = smoothstep(0.10, 0.48, cell * 0.55 + fil * 0.45 + 0.34 * crest);

    // Thickness and viewing angle set opacity: face-on water is see-through,
    // a grazing sheet reflects more, and foam is nearly opaque.
    float a = uAlpha * (0.17 + 0.44 * fres + 0.92 * foam);
    a *= mix(0.45, 1.0, tear);
    a *= smoothstep(0.0, 0.10, vH);
    if (vJet > 0.5) {
        a *= (1.0 - smoothstep(0.66, 1.0, vH)) * 1.05; // breaks apart at the top
        a *= 0.88;
    } else {
        // Dissolve the top rim so the wall ends in spray, not in a cut edge.
        a *= 1.0 - smoothstep(0.84, 1.0, vH) * 0.45;
    }
    a = clamp(a, 0.0, 1.0);

    // Water body: dark teal where it is thick, frothing to pale grey-blue as
    // the air content rises, lit from behind by the low sun.
    vec3 body = mix(vec3(0.028, 0.055, 0.072), vec3(0.16, 0.20, 0.23),
                    0.25 + 0.45 * cell);
    body *= 0.45 + 0.55 * NoL;
    float through = pow(clamp(dot(-V, L), 0.0, 1.0), 2.0);
    body += vec3(0.85, 0.46, 0.34) * through * (0.20 + 0.80 * crest) * 0.42 * (1.0 - foam * 0.5);

    // Foam: fine white air bubbles lit by sun and sky, warm on the sun side.
    vec3 foamCol = vec3(0.80, 0.82, 0.84) * (0.44 + 0.56 * NoL);
    foamCol += vec3(1.00, 0.76, 0.60) * through * 0.45 * crest;
    foamCol += vec3(0.52, 0.55, 0.64) * fres * 0.40;

    // Sharp glint where the sun catches the skin of the crest.
    vec3 H = normalize(L + V);
    float glint = pow(max(dot(N, H), 0.0), 80.0) * (0.20 + 0.80 * foam);
    vec3 col = mix(body, foamCol, foam);
    col += vec3(1.06, 0.82, 0.68) * glint * 1.35;

    fragColor = vec4(col, a);
}
