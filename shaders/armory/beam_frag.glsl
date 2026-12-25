#version 330 core

// Scene 1 -- central volumetric light beam (additive halo cylinder).
// A tall soft column is drawn around the emissive core; view-facing falloff
// gives the beam a round volume, and slow rising strata of dust break it up.
// Drawn with depth writes off, additive blending.

in vec3 vWorldPos;
in vec3 vNormal;
in vec2 vUV;

out vec4 fragColor;

uniform vec3 uEye;
uniform vec3 uColor;
uniform float uIntensity;
uniform float uTime;

float Hash(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}

float Noise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = Hash(i), b = Hash(i + vec2(1.0, 0.0));
    float c = Hash(i + vec2(0.0, 1.0)), d = Hash(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

void main() {
    vec3 N = normalize(vNormal);
    vec3 V = normalize(uEye - vWorldPos);
    float facing = abs(dot(N, V));
    float body = pow(facing, 2.4);
    float core = pow(facing, 7.0);

    float y = vUV.y;                 // 0 at the basin floor, 1 at the shaft top
    float ang = vUV.x * 6.2831853;

    // The column thickens slightly with height and fades into the roof dark.
    float ends = smoothstep(0.0, 0.020, y) * (1.0 - 0.50 * smoothstep(0.72, 1.0, y));
    float dust = 0.74 + 0.26 * Noise(vec2(ang * 4.0 + y * 6.0, y * 34.0 - uTime * 0.55));
    float strata = 0.86 + 0.14 * sin(y * 26.0 + uTime * 0.9 + ang * 2.0);
    float shaft = 0.78 + 0.22 * Noise(vec2(ang * 9.0, y * 3.5 - uTime * 0.12));

    float a = (body * 0.80 + core * 0.55) * ends * dust * strata * shaft * uIntensity;
    fragColor = vec4(uColor * a, a);
}
