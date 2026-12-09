#version 330 core

// Expanding foam ring left by an impact. The unit quad is stretched to the
// ring's current radius on the water surface.
layout(location = 0) in vec2 aCorner;

uniform mat4 uViewProj;
uniform vec3 uCenter;
uniform float uRadius;

out vec2 vUV;

void main() {
    vUV = aCorner;
    vec3 p = uCenter + vec3(aCorner.x, 0.0, aCorner.y) * uRadius;
    gl_Position = uViewProj * vec4(p, 1.0);
}
