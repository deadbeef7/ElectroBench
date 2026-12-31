#version 330 core

in vec2 vUV;
in float vAlpha;
in float vSeed;
in float vDisc;
in float vDiscFade;

out vec4 fragColor;

uniform vec3 uSunColor;
uniform vec3 uSkyAmbient;
uniform float uHdrOut;

void main() {
    vec2 q = vUV * 2.0 - 1.0;
    float a;
    if (vDisc > 0.5) {
        // Bokeh disc: bright rim and a soft fall-off, like a real defocused
        // highlight, carrying the flake's energy spread over its area.
        float r = length(q);
        if (r > 1.0) discard;
        float rim = smoothstep(1.0, 0.78, r) * (0.72 + 0.28 * smoothstep(0.45, 0.95, r));
        a = rim * vAlpha * vDiscFade;
    } else {
        // Tapered streak: thin bright core, soft halo and faded ends.
        float ends = smoothstep(1.0, 0.06, abs(q.y));
        float core = exp(-q.x * q.x * 20.0) * ends * (0.72 + 0.28 * (1.0 - abs(q.y)));
        float halo = exp(-q.x * q.x * 5.5 - q.y * q.y * 2.2) * 0.16;
        a = (core + halo) * vAlpha * vDiscFade;
    }
    if (a < 0.004) discard;
    // Flakes scatter the sky and the sun; the ones toward the light warm up.
    vec3 col = uSkyAmbient * (0.55 + 0.45 * vSeed) + uSunColor * (0.012 + 0.030 * vSeed);
    if (uHdrOut < 0.5) col = pow(col / (col + 1.0), vec3(1.0 / 2.2));
    fragColor = vec4(col, a);
}
