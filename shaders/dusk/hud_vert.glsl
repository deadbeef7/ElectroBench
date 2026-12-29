#version 330 core


// HUD glyph quads are instanced: one unit quad, one instance per glyph.
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUV;
layout(location = 2) in vec4 iRect; // x0, y0, x1, y1 in pixels
layout(location = 3) in vec4 iUV;   // u0, v0, u1, v1 in atlas

uniform vec2 uResolution;

out vec2 vUV;

void main() {
    vec2 pos = mix(iRect.xy, iRect.zw, aPos);
    vec2 clip = vec2(pos.x / uResolution.x * 2.0 - 1.0,
                     1.0 - pos.y / uResolution.y * 2.0);
    gl_Position = vec4(clip, 0.0, 1.0);
    vUV = mix(iUV.xy, iUV.zw, aUV);
}
