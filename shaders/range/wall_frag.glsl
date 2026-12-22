#version 330 core

// Scene 1 -- the brutalist shaft wall: dark board-formed concrete with pours,
// tie holes, water streaks, damp lower courses and cold wash from the central
// beam and the scanner rings. The ribs and gallery ledges are real geometry;
// this shader supplies the concrete surface.

in vec3 vWorldPos;
in vec3 vNormal;
in vec2 vUV;

out vec4 fragColor;

uniform vec3 uEye;
uniform vec3 uKeyDir;
uniform vec3 uKeyColor;
uniform vec3 uBeamColor;
uniform vec3 uRingColor;
uniform float uRingY[5];
uniform vec3 uSkyAmb;
uniform vec3 uGroundAmb;
uniform vec3 uGlowAmb;
uniform float uTime;
uniform float uReflectPass;

const int kRings = 5;

float Hash(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}

float Noise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = Hash(i), b = Hash(i + vec2(1.0, 0.0));
    float c = Hash(i + vec2(0.0, 1.0)), d = Hash(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

float Fbm(vec2 p) {
    float s = 0.0, a = 0.5;
    for (int i = 0; i < 4; i++) {
        s += a * Noise(p);
        p = p * 2.03 + vec2(11.3, 7.7);
        a *= 0.5;
    }
    return s;
}

void main() {
    vec3 N = normalize(vNormal);
    float ang = atan(vWorldPos.z, vWorldPos.x);
    float y = vWorldPos.y;
    float u = ang * 11.5;           // metres along the curved wall
    bool refl = uReflectPass > 0.5;

    // ---- board-formed concrete -------------------------------------------
    float big = Fbm(vec2(u * 0.55, y * 0.30));
    float mid = Fbm(vec2(u * 2.1 + 4.0, y * 0.85));
    float fine = Noise(vec2(u * 26.0, y * 26.0));
    vec3 base = vec3(0.050, 0.055, 0.064);
    base *= 0.62 + 0.50 * big + 0.22 * (mid - 0.5);
    base *= 0.88 + 0.20 * fine;

    // Horizontal pour joints every 2.55 m with a faint lipped highlight.
    float fy = fract(y / 2.55);
    float jd = min(fy, 1.0 - fy) * 2.55;
    float joint = 1.0 - smoothstep(0.0, 0.028, jd);
    base *= 1.0 - 0.55 * joint;
    base *= 0.94 + 0.12 * smoothstep(0.0, 0.10, fy);

    // Formwork tie holes in a regular grid on each pour.
    vec2 cell = vec2(fract(u / 1.27 + 0.5) - 0.5, fract(y / 2.55 + 0.5) - 0.5);
    float hole = smoothstep(0.050, 0.020, length(cell * vec2(1.27, 2.55)));
    base *= 1.0 - 0.75 * hole;
    float holeRim = smoothstep(0.085, 0.050, length(cell * vec2(1.27, 2.55))) *
                    (1.0 - hole);
    base *= 0.94 + 0.10 * holeRim;

    // Vertical water streaks down from the galleries and from the top.
    float streakN = Noise(vec2(u * 2.6, y * 0.07));
    float streak = smoothstep(0.58, 0.90, streakN);
    base = mix(base, base * 0.52 + vec3(0.008, 0.010, 0.012), streak * 0.55);
    // Pale mineral bloom under the ledges where water evaporates.
    float bloomN = Noise(vec2(u * 3.4 + 9.0, y * 0.45));
    float bloom = smoothstep(0.62, 0.95, bloomN) * smoothstep(0.15, 0.9, fy) *
                  (1.0 - smoothstep(0.9, 1.5, fy));
    base = mix(base, base * 1.35 + vec3(0.030, 0.032, 0.034), bloom * 0.30);

    // Damp, dark, slightly glossy band near the flooded floor.
    float damp = 1.0 - smoothstep(0.0, 2.4, y);
    base = mix(base, base * 0.48 + vec3(0.006, 0.008, 0.009), damp * 0.85);

    // Cold shaft ambient, darker toward the top. Recessed wall bays between
    // the pilasters sit in occlusion; the projecting rib faces catch more.
    float heightFade = mix(1.0, 0.42, smoothstep(24.0, 58.0, y));
    float rdist = length(vWorldPos.xz);
    float cavity = mix(1.0, 0.58, smoothstep(10.35, 11.42, rdist));
    cavity *= mix(0.62, 1.0, smoothstep(0.0, 2.2, y));

    // ---- lighting ---------------------------------------------------------
    // Central beam: a line light on the axis at the same height.
    vec3 toBeam = vec3(-vWorldPos.x, 0.0, -vWorldPos.z);
    float bd = length(toBeam);
    vec3 Lb = bd > 1e-4 ? toBeam / bd : vec3(0.0, 1.0, 0.0);
    float beamAtten = 1.0 / (1.0 + 0.055 * bd + 0.0045 * bd * bd);
    float ndlB = max(dot(N, Lb), 0.0);
    vec3 col = base * uBeamColor * beamAtten * (0.55 + 0.95 * ndlB) * 0.95;

    // Scanner rings: cold point lights at each gate.
    for (int i = 0; i < kRings; i++) {
        vec3 d = vec3(0.0, uRingY[i], 0.0) - vWorldPos;
        float dist = length(d);
        vec3 Lr = d / max(dist, 1e-4);
        float atten = 1.0 / (1.0 + 0.07 * dist + 0.035 * dist * dist);
        col += base * uRingColor * atten * (0.45 + 0.55 * max(dot(N, Lr), 0.0)) * 0.85;
    }

    // Key light skims the ledges and rib faces.
    float ndlK = max(dot(N, uKeyDir), 0.0);
    col += base * uKeyColor * ndlK * 0.35;
    col *= cavity;

    // Ambient fill, occluded toward the base and top.
    vec3 amb = mix(uGroundAmb, uSkyAmb, 0.5 + 0.5 * N.y) * heightFade;
    col += base * amb * 1.35;

    // Wet sheen from the beam on the damp lower courses.
    vec3 V = normalize(uEye - vWorldPos);
    vec3 H = normalize(V + Lb);
    float spec = pow(max(dot(N, H), 0.0), mix(18.0, 70.0, damp));
    float fres = pow(1.0 - max(dot(N, V), 0.0), 5.0);
    col += uBeamColor * spec * (0.06 + 0.45 * damp) * beamAtten;
    col += uGlowAmb * fres * 0.06 * (0.4 + 0.6 * damp);

    // Warm architectural reveal strips: a straight slot tucked under every
    // gallery lip and a low amber band just above the flood line, each set in
    // the recessed concrete panels between the pilasters. They read as sodium
    // practicals and reflect in the basin as broken amber arcs.
    vec3 warm = vec3(1.0, 0.50, 0.20);
    float gyStrip = fract((y - 0.20) / 8.0);
    float galleryStrip = smoothstep(0.052, 0.060, gyStrip) *
                         (1.0 - smoothstep(0.066, 0.076, gyStrip));
    float baseStrip = smoothstep(0.50, 0.54, y) * (1.0 - smoothstep(0.60, 0.64, y));
    // Only the bay surfaces (radius near kShaftRadius): the projecting ribs
    // stay dark, so the strip never traces the rib silhouette.
    float bay = smoothstep(10.78, 10.94, rdist);
    float stripMask = max(galleryStrip, baseStrip * 0.85) * bay;
    col += warm * stripMask * 1.8 * (0.45 + 0.55 * cavity);

    // A whisper of cold haze so the far side of the shaft separates in depth.
    if (!refl) {
        float fog = 1.0 - exp(-max(0.0, bd - 6.0) * 0.060);
        col = mix(col, uGlowAmb * 0.032, clamp(fog, 0.0, 0.40));
    }

    fragColor = vec4(max(col, vec3(0.0)), 1.0);
}
