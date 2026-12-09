#version 330 core

in float vAlpha;
in float vSoft;

out vec4 fragColor;

void main() {
    vec2 d = gl_PointCoord * 2.0 - 1.0;
    float r2 = dot(d, d);
    if (r2 > 1.0) discard;

    if (vSoft > 0.5) {
        // Mist: a wide, weak halo with no hard edge.
        float a = vAlpha * (1.0 - r2) * (1.0 - r2);
        fragColor = vec4(vec3(0.80, 0.86, 0.95), a);
    } else {
        // Droplet: a bright bead with a cooler, dimmer rim, like water in
        // backlight. The bright core makes the spray read as many tiny specks.
        float core = smoothstep(1.0, 0.15, r2);
        float rim = smoothstep(1.0, 0.62, r2) * (1.0 - smoothstep(0.55, 0.18, r2));
        vec3 col = mix(vec3(0.52, 0.66, 0.86), vec3(1.06, 1.06, 1.02), core);
        fragColor = vec4(col, vAlpha * clamp(core * 0.85 + rim * 0.55, 0.0, 1.0));
    }
}
