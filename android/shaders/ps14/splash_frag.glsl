#version 300 es
// Android GLES 3.00 port of master shaders/dusk/splash_frag.glsl.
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
        // Mist: a wide, weak puff with no hard edge. Slightly irregular so a
        // cloud of puffs does not look like a grid of soft circles.
        float puff = (1.0 - r2);
        puff *= puff;
        float grain = 0.82 + 0.18 * sin(d.x * 9.0 + d.y * 7.0);
        fragColor = vec4(vec3(0.80, 0.76, 0.80), vAlpha * puff * grain * 0.60);
    } else {
        // Droplet: a round bead of water. The upper left catches the low sun,
        // the lower rim refracts the cool sky, so the spray reads as water and
        // not as sparks.
        vec2 off = d - vec2(-0.30, 0.32);
        float spec = exp(-dot(off, off) * 9.0);
        float rim = smoothstep(1.0, 0.35, r2);
        float body = smoothstep(0.95, 0.55, r2);
        vec3 col = mix(vec3(0.36, 0.46, 0.56), vec3(0.74, 0.72, 0.76), body * 0.55);
        col = mix(col, vec3(1.10, 0.90, 0.76), spec);
        fragColor = vec4(col, vAlpha * rim * (0.62 + 0.38 * spec));
    }
}
