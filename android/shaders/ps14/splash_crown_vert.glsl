#version 300 es
precision highp float;
precision highp int;
// Crown and jet of a heavy sphere hitting the sea. A cylindrical grid is
// displaced into a fluted, ragged wall of water that rises, opens out and
// collapses back into the surface.

layout(location = 0) in vec2 aGrid; // x = angle 0..1, y = height 0..1

uniform mat4  uViewProj;
uniform vec3  uCenter;
uniform float uRadius;
uniform float uHeight;
uniform float uRise;  // 0..1 vertical envelope
uniform float uSeed;
uniform float uFoot;  // radius of the ball's waterline: the sheet starts here
uniform float uJet;   // 0 = crown, 1 = central jet

out vec2  vUV;
out float vH;
out vec3  vWorld;
out vec3  vNormal;

void main() {
    const float TAU = 6.2831853;
    float a = aGrid.x * TAU;
    float h = aGrid.y;

    // Flutes and a ragged rim: the wall must not look like a clean cone.
    float flute = sin(a * 9.0 + uSeed * 2.3);
    float rag = sin(a * 7.0 + uSeed * 3.1) * 0.055
              + sin(a * 13.0 - uSeed * 5.7) * 0.032
              + sin(a * 23.0 + uSeed * 1.9) * 0.018;

    float r, y, dr, dy;
    if (uJet > 0.5) {
        // Central column: narrow foot, bulbous head.
        r = uRadius * (0.30 + 0.22 * h) * (1.0 + 0.16 * flute * h);
        y = uHeight * uRise * h * (1.0 + 0.40 * h) * (1.0 + rag * 0.9);
        dr = uRadius * 0.22 * (1.0 + 0.16 * flute * h);
        dy = uHeight * uRise * (1.0 + 0.80 * h) * (1.0 + rag * 0.9);
    } else {
        // The sheet leaves the water on the ball's waterline ring and flares
        // outward from there, so it never grows out of the inside of the ball.
        r = uFoot + uRadius * (0.85 * h + 0.50 * h * h) * (1.0 + 0.07 * flute);
        y = uHeight * uRise * h * (1.0 + rag * 1.9);
        dr = uRadius * (0.85 + 1.00 * h) * (1.0 + 0.07 * flute);
        dy = uHeight * uRise * (1.0 + rag * 1.9);
    }

    vec3 p = vec3(uCenter.x + cos(a) * r,
                  uCenter.y + 0.03 + y,
                  uCenter.z + sin(a) * r);
    vWorld = p;
    // Normal from the radial and vertical slopes of the wall, pointing out of
    // the near face. The fragment shader turns it toward the eye, so the far
    // face of the thin sheet shades as its inner side.
    vNormal = normalize(vec3(cos(a) * dy, -dr, sin(a) * dy));
    vUV = vec2(aGrid.x, h);
    vH = h;
    gl_Position = uViewProj * vec4(p, 1.0);
}
