#version 300 es
precision highp float;
precision highp int;
in float vAlpha;
in float vSoft;

out vec4 fragColor;

void main() {
    vec2 d = gl_PointCoord * 2.0 - 1.0;
    float r2 = dot(d, d);
    if (r2 > 1.0) discard;

    if (vSoft > 0.5) {
        // Mist: a wide, weak puff with no hard edge.
        float puff = (1.0 - r2) * (1.0 - r2);
        fragColor = vec4(vec3(0.72, 0.66, 0.76), vAlpha * puff * 0.55);
    } else {
        // Droplet: a round bead of water. The upper left catches the low sun,
        // the rim stays cool, so the spray reads as water and not as sparks.
        vec2 off = d - vec2(-0.32, 0.34);
        float spec = exp(-dot(off, off) * 12.0);
        float edge = smoothstep(1.0, 0.25, r2);
        vec3 col = mix(vec3(0.42, 0.52, 0.60), vec3(1.05, 0.86, 0.72), spec);
        fragColor = vec4(col, vAlpha * edge * (0.55 + 0.45 * spec));
    }
}
