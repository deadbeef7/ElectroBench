#version 330 core

// Crown and jet of a heavy sphere hitting the sea. A cylindrical grid is
// displaced into a fluted, ragged wall of water that rises, opens out and
// collapses back into the surface. Every crown and jet is one instance.

layout(location = 0) in vec2 aGrid; // x = angle 0..1, y = height 0..1
layout(location = 1) in vec4 iCenterRadius; // xyz = centre, w = base radius
layout(location = 2) in vec4 iBall;         // xyz = ball centre, w = ball radius
layout(location = 3) in vec4 iShape;        // x height, y rise, z alpha, w jet
layout(location = 4) in vec4 iMisc;         // x seed, y foot radius

uniform mat4  uViewProj;

out vec2  vUV;
out float vH;
out float vJet;
out vec3  vWorld;
out vec3  vNormal;
flat out vec4  vBall;
flat out float vAlpha;
flat out float vSeed;

void main() {
    const float TAU = 6.2831853;
    vec3 center = iCenterRadius.xyz;
    float radius = iCenterRadius.w;
    float height = iShape.x;
    float rise = iShape.y;
    float alpha = iShape.z;
    float jet = iShape.w;
    float seed = iMisc.x;
    float foot = iMisc.y;

    float a = aGrid.x * TAU;
    float h = aGrid.y;

    // Flutes: broad lobes twisted slightly with height, plus finer ribs.
    float twist = a + 0.018 * sin(seed * 4.1 + h * 2.2);
    float flute = sin(twist * 7.0 + seed * 2.3) * 0.62
                + sin(twist * 11.0 - seed * 1.7 + h * 1.4) * 0.38;
    // Rim height variation. Only grows into the top of the sheet, so the wall
    // stays round at the foot and breaks into fingers at the crest.
    float rag = sin(a * 5.0 + seed * 3.1) * 0.46
              + sin(a * 9.0 - seed * 5.7) * 0.30
              + sin(a * 15.0 + seed * 1.9) * 0.18;
    // Slight lopsidedness so the crown is never a perfect cone.
    float wob = sin(seed * 2.7) * 0.05 + 0.05 * sin(a + seed * 1.3);

    float r, y, dr, dy;
    if (jet > 0.5) {
        // Central column: narrow foot, swells and wobbles as it climbs.
        float wobble = 1.0 + 0.24 * sin(h * 5.5 + seed * 6.0 + a * 2.0) * h;
        float lean = 0.16 * h * h;
        r = radius * (0.36 + 0.42 * h) * wobble * (1.0 + 0.12 * flute * h);
        y = height * rise * h * (1.0 + 0.55 * h) * (1.0 + rag * 0.42 * h);
        dr = radius * 0.42 * wobble * (1.0 + 0.12 * flute * h);
        dy = height * rise * (1.0 + 1.10 * h) * (1.0 + rag * 0.42 * h);
        vec3 p = vec3(center.x + cos(a + lean) * r,
                      center.y + 0.03 + y,
                      center.z + sin(a + lean) * r);
        vWorld = p;
        vNormal = normalize(vec3(cos(a) * dy, -dr, sin(a) * dy));
    } else {
        // The sheet leaves the water on the ball's waterline ring and flares
        // outward into a wide, fluted bowl, so it never grows out of the inside
        // of the ball and never stands up as a straight glass tube.
        r = foot + radius * (0.95 * h + 0.95 * h * h) * (1.0 + 0.20 * flute * h)
          + radius * wob * h * h;
        y = height * rise * h * (1.0 + 0.28 * h) * (1.0 + rag * 0.55 * h * h);
        dr = radius * (0.95 + 1.90 * h) * (1.0 + 0.20 * flute * h);
        dy = height * rise * (1.0 + 0.56 * h) * (1.0 + rag * 0.55 * h * h);
        vec3 p = vec3(center.x + cos(a) * r,
                      center.y + 0.03 + y,
                      center.z + sin(a) * r);
        vWorld = p;
        // Normal from the radial and vertical slopes of the wall, pointing out
        // of the near face. The fragment shader turns it toward the eye, so the
        // far face of the thin sheet shades as its inner side.
        vNormal = normalize(vec3(cos(a) * dy, -dr, sin(a) * dy));
    }
    vUV = vec2(aGrid.x, h);
    vH = h;
    vJet = jet;
    vBall = iBall;
    vAlpha = alpha;
    vSeed = seed;
    gl_Position = uViewProj * vec4(vWorld, 1.0);
}
