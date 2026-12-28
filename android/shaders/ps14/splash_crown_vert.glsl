#version 300 es
// Android GLES 3.00 port of master shaders/dusk/splash_crown_vert.glsl.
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
out float vJet;
out vec3  vWorld;
out vec3  vNormal;

void main() {
    const float TAU = 6.2831853;
    float a = aGrid.x * TAU;
    float h = aGrid.y;

    // Flutes: broad lobes twisted slightly with height, plus finer ribs.
    float twist = a + 0.018 * sin(uSeed * 4.1 + h * 2.2);
    float flute = sin(twist * 7.0 + uSeed * 2.3) * 0.62
                + sin(twist * 11.0 - uSeed * 1.7 + h * 1.4) * 0.38;
    // Rim height variation. Only grows into the top of the sheet, so the wall
    // stays round at the foot and breaks into fingers at the crest.
    float rag = sin(a * 5.0 + uSeed * 3.1) * 0.46
              + sin(a * 9.0 - uSeed * 5.7) * 0.30
              + sin(a * 15.0 + uSeed * 1.9) * 0.18;
    // Slight lopsidedness so the crown is never a perfect cone.
    float wob = sin(uSeed * 2.7) * 0.05 + 0.05 * sin(a + uSeed * 1.3);

    float r, y, dr, dy;
    if (uJet > 0.5) {
        // Central column: narrow foot, swells and wobbles as it climbs.
        float wobble = 1.0 + 0.24 * sin(h * 5.5 + uSeed * 6.0 + a * 2.0) * h;
        float lean = 0.16 * h * h;
        r = uRadius * (0.36 + 0.42 * h) * wobble * (1.0 + 0.12 * flute * h);
        y = uHeight * uRise * h * (1.0 + 0.55 * h) * (1.0 + rag * 0.42 * h);
        dr = uRadius * 0.42 * wobble * (1.0 + 0.12 * flute * h);
        dy = uHeight * uRise * (1.0 + 1.10 * h) * (1.0 + rag * 0.42 * h);
        vec3 p = vec3(uCenter.x + cos(a + lean) * r,
                      uCenter.y + 0.03 + y,
                      uCenter.z + sin(a + lean) * r);
        vWorld = p;
        vNormal = normalize(vec3(cos(a) * dy, -dr, sin(a) * dy));
    } else {
        // The sheet leaves the water on the ball's waterline ring and flares
        // outward into a wide, fluted bowl, so it never grows out of the inside
        // of the ball and never stands up as a straight glass tube.
        r = uFoot + uRadius * (0.95 * h + 0.95 * h * h) * (1.0 + 0.20 * flute * h)
          + uRadius * wob * h * h;
        y = uHeight * uRise * h * (1.0 + 0.28 * h) * (1.0 + rag * 0.55 * h * h);
        dr = uRadius * (0.95 + 1.90 * h) * (1.0 + 0.20 * flute * h);
        dy = uHeight * uRise * (1.0 + 0.56 * h) * (1.0 + rag * 0.55 * h * h);
        vec3 p = vec3(uCenter.x + cos(a) * r,
                      uCenter.y + 0.03 + y,
                      uCenter.z + sin(a) * r);
        vWorld = p;
        // Normal from the radial and vertical slopes of the wall, pointing out
        // of the near face. The fragment shader turns it toward the eye, so the
        // far face of the thin sheet shades as its inner side.
        vNormal = normalize(vec3(cos(a) * dy, -dr, sin(a) * dy));
    }
    vUV = vec2(aGrid.x, h);
    vH = h;
    vJet = uJet;
    gl_Position = uViewProj * vec4(vWorld, 1.0);
}
