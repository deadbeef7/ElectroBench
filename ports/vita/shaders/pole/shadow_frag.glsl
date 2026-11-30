// Hand-ported shadow-map stage for vitaGL / SceShaccCg (GLSL ES 1.00, shared by
// the Vita and Android GLES builds).
//
// The desktop scene stores the map in a depth texture. vitaGL cannot sample a
// depth attachment as a texture (depth is not even stored without a special
// build), so the port renders ordinary RGBA8 and packs the depth into red and
// green: 16 bits is a fraction of a millimetre per step across this corridor,
// far finer than the bias, and it needs nothing but a plain colour target.
#version 100
precision highp float;

vec4 packDepth16(float d) {
    float v = clamp(d, 0.0, 1.0) * 255.0;
    float hi = floor(v);
    float lo = clamp((v - hi) * 255.0, 0.0, 255.0);
    return vec4(hi / 255.0, lo / 255.0, 0.0, 1.0);
}

void main() {
    gl_FragColor = packDepth16(gl_FragCoord.z);
}
