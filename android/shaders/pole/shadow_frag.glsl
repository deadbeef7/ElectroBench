#version 300 es
// Android GLES 3.00 port of vita/shaders/pole/shadow_frag.glsl.
// Depth is packed into RGBA8 so it can be sampled as an ordinary texture.
precision highp float;
precision highp int;

out vec4 fragColor;

vec4 packDepth16(float d) {
    float v = clamp(d, 0.0, 1.0) * 255.0;
    float hi = floor(v);
    float lo = clamp((v - hi) * 255.0, 0.0, 255.0);
    return vec4(hi / 255.0, lo / 255.0, 0.0, 1.0);
}

void main() {
    fragColor = packDepth16(gl_FragCoord.z);
}
