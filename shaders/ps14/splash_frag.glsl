#version 330 core

in float vAlpha;

out vec4 fragColor;

void main() {
    vec2 d = gl_PointCoord * 2.0 - 1.0;
    float r2 = dot(d, d);
    if (r2 > 1.0) discard;
    float soft = smoothstep(1.0, 0.25, r2);
    float a = vAlpha * soft;
    // Cool white spray, slightly brighter at the centre of each droplet.
    vec3 col = mix(vec3(0.70, 0.80, 0.94), vec3(1.0), soft) * 1.15;
    fragColor = vec4(col, a);
}
