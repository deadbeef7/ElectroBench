#version 330 core

// Scene 4 snowfall: every flake is derived on the GPU from its instance id,
// and the flakes the lens cannot focus become bokeh. A flake nearer than the
// focus plane is spread into a soft disc as wide as its circle of confusion
// (the same thin-lens rule the post-process depth of field uses for the
// scene), so the blizzard around the camera looks like footage shot with a
// real lens rather than dots pasted on the frame.

layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUV;

uniform mat4 uViewProj;
uniform vec3 uCamPos;
uniform vec3 uCamRight;
uniform vec3 uCamUp;
uniform vec3 uWind;
uniform float uTime;
uniform float uFocusDist;    // metres
uniform float uBokehScale;   // display pixels of blur at the near limit
uniform float uPixPerMetre;  // display pixels per metre at one metre

out vec2 vUV;
out float vAlpha;
out float vSeed;
out float vDisc;             // 0 = streak, 1 = bokeh disc
out float vDiscFade;

float hash11(float n) {
    float x = sin(n * 127.1 + 311.7) * 43758.5453;
    return fract(x);
}

void main() {
    float id = float(gl_InstanceID) + 1.0;
    bool drift = id > 40000.0;
    float h1 = hash11(id * 1.13 + 1.7);
    float h2 = hash11(id * 2.31 + 4.1);
    float h3 = hash11(id * 3.77 + 9.3);
    float h4 = hash11(id * 5.19 + 2.3);
    float h5 = hash11(id * 7.71 + 6.1);

    vec3 center;
    vec3 vel;
    float size;
    float streakMul;
    float nearFade;
    float farFade;
    float alphaMul;

    if (drift) {
        // Blowing snow: long, fast streaks in a low layer over the snow.
        vec3 box = vec3(46.0, 3.4, 46.0);
        float speed = 1.45 + 1.15 * h4;
        vec3 wind = vec3(uWind.x * 2.0, -0.12 - 0.30 * h2, uWind.z * 1.65) * speed;
        vec3 base = vec3(h1, h2, h3) * box;
        vec3 q = base + wind * uTime;
        vec2 rel = mod(q.xz - uCamPos.xz + box.xz * 0.5, box.xz) - box.xz * 0.5;
        float y = mod(q.y, box.y);
        center = vec3(uCamPos.x + rel.x, 0.10 + y, uCamPos.z + rel.y);
        vel = wind + vec3(0.0, sin(uTime * 2.0 + id) * 0.35, 0.0);
        float dist = length(center - uCamPos);
        size = mix(0.0090, 0.0180, h5);
        size = max(size, dist * 0.00070);
        float vlen0 = length(vec2(dot(vel, uCamRight), dot(vel, uCamUp)));
        streakMul = 5.0 + 3.6 * clamp(vlen0 / 10.0, 0.0, 1.0);
        nearFade = smoothstep(0.8, 3.0, dist);
        farFade = 1.0 - smoothstep(24.0, 38.0, dist);
        alphaMul = mix(0.22, 0.46, hash11(id * 11.7 + 1.1));
    } else {
        // Falling snow: fine flakes with a motion streak along their fall path.
        vec3 box = vec3(92.0, 46.0, 92.0);
        float speed = 0.55 + 0.9 * h4;
        vec3 wind = uWind * speed;
        vec3 base = vec3(h1, h2, h3) * box;
        vec3 q = base + wind * uTime;
        vec3 rel = mod(q - uCamPos + box * 0.5, box) - box * 0.5;
        center = uCamPos + rel;
        vel = wind + vec3(sin(uTime * 1.3 + id), -0.5, cos(uTime * 1.1 + id * 0.7)) * 0.9;
        float dist = length(center - uCamPos);
        size = mix(0.0110, 0.0220, h5);
        size = max(size, dist * 0.00085);
        float vlen0 = length(vec2(dot(vel, uCamRight), dot(vel, uCamUp)));
        streakMul = 4.2 + 4.2 * clamp(vlen0 / 8.0, 0.0, 1.0);
        nearFade = smoothstep(0.55, 2.2, dist);
        farFade = 1.0 - smoothstep(30.0, 44.0, dist);
        alphaMul = mix(0.68, 1.00, hash11(id * 11.7 + 1.1));
    }

    float dist = length(center - uCamPos);
    // Circle of confusion for a flake nearer than the focus plane, in display
    // pixels, then in world units at the flake's distance. Only the few flakes
    // right in front of the lens become bokeh discs; the rest stay crisp
    // streaks so the blizzard reads through the post depth of field.
    float bokehWin = 1.0 - smoothstep(5.5, 9.0, dist);
    float cocPx = uBokehScale * clamp(uFocusDist / max(dist, 0.05) - 1.0, 0.0, 2.4) * bokehWin;
    float cocWorld = cocPx * dist / max(uPixPerMetre, 1.0);

    vec2 vp = vec2(dot(vel, uCamRight), dot(vel, uCamUp));
    float vlen = length(vp);
    vec2 axis = vlen > 0.02 ? vp / vlen : normalize(vec2(0.2, -1.0));
    vec2 side = vec2(-axis.y, axis.x);
    vec2 qd = aUV * 2.0 - 1.0;
    vec3 wp;
    float disc = 0.0;
    float discFade = 0.0;
    if (cocWorld > size * 2.2) {
        // Bokeh disc: a soft circle the width of the confusion circle. Its
        // energy is the flake's, spread over the disc. A lower opacity floor
        // and a tighter radius keep hundreds of near flakes from stacking into
        // an opaque haze over the shot; a few bright discs still read clearly.
        float r = cocWorld * (0.75 + 0.25 * h3);
        wp = center + uCamRight * (qd.x * r) + uCamUp * (qd.y * r);
        disc = 1.0;
        discFade = clamp((size * size) / (r * r) * 1.8, 0.016, 0.15);
    } else {
        float streak = size * streakMul;
        vec2 off = side * qd.x * size + axis * qd.y * streak;
        // Blend toward a soft blob as the confusion circle grows.
        float soft = clamp(cocWorld / (size * 1.6), 0.0, 1.0);
        off = mix(off, qd * cocWorld, soft * 0.6);
        wp = center + uCamRight * off.x + uCamUp * off.y;
        discFade = mix(1.0, 0.5, soft);
    }

    vUV = aUV;
    vSeed = hash11(id * 9.13 + 3.9);
    vAlpha = nearFade * farFade * alphaMul;
    vDisc = disc;
    vDiscFade = discFade;
    gl_Position = uViewProj * vec4(wp, 1.0);
}
