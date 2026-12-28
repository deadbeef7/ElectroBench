#version 330 core


in vec2 vUV;

uniform sampler2D uAtlas;

out vec4 fragColor;

void main() {
    // The atlas is an anti-aliased RGBA glyph sheet: coverage is in alpha.
    float a = texture(uAtlas, vUV).a;
    if (a < 0.004) discard;
    fragColor = vec4(vec3(1.0, 0.86, 0.55), a * 0.9);
}
