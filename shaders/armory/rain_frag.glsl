#version 330 core

// Scene 1 -- rain streaks: additive, one flat colour per vertex, bright head
// and faded tail. No texture, no lighting maths here on purpose; the vertex
// stage already folded the beam light in.

in vec3 vColor;
in float vAlpha;

out vec4 fragColor;

void main() {
    fragColor = vec4(vColor * vAlpha, 1.0);
}
