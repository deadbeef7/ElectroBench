#version 330 core

// Scene 1 -- the flooded mirror basin: a shallow film of rain-pocked water over
// wet black concrete at the foot of the shaft. The planar reflection target is
// sampled through a rippled normal, so the entire ascending spiral and the
// central beam appear upside down in the basin. Rain impacts are expanding
// ring waves on a jittered grid; grazing angles go near-perfect mirror while
// steep views show the dark concrete and slab joints beneath the water.

in vec3 vWorldPos;
in vec3 vNormal;
in vec2 vUV;

out vec4 fragColor;

uniform sampler2D uReflectTex;
uniform sampler2D uShadowMap;
uniform mat4 uReflectVP;
uniform vec2 uReflectTexel;
uniform mat4 uLightVP;
uniform vec2 uShadowTexel;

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
uniform float uWaterLevel;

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
        p = p * 2.03 + vec2(7.1, 3.7);
        a *= 0.5;
    }
    return s;
}

// Expanding rain rings. Each jittered cell holds a drop whose ring grows,
// fades and tilts the surface normal outward. Returns the xz normal tilt.
vec2 RainRipple(vec2 p, float t, float density, float strength, float seed) {
    vec2 q = p * density + seed;
    vec2 cell = floor(q);
    vec2 tilt = vec2(0.0);
    for (int j = -1; j <= 1; j++) {
        for (int i = -1; i <= 1; i++) {
            vec2 c = cell + vec2(float(i), float(j));
            float h1 = Hash(c + seed * 3.1);
            float h2 = Hash(c + vec2(17.0, 3.0) + seed);
            float h3 = Hash(c + vec2(5.0, 29.0) + seed);
            vec2 centre = c + vec2(h1, h2);
            float period = 0.9 + 0.7 * h3;
            float phase = fract(t / period + h1 * 5.0);
            float radius = phase * 1.20;
            vec2 d = q - centre;
            float dist = length(d);
            float ring = dist - radius;
            float env = exp(-ring * ring * 90.0) * (1.0 - phase) * (1.0 - phase);
            float wave = sin(ring * 34.0 - phase * 14.0);
            tilt += (d / max(dist, 1e-4)) * wave * env;
        }
    }
    return tilt * strength;
}

float ShadowFactor(vec3 p) {
    vec4 lp = uLightVP * vec4(p, 1.0);
    vec3 q = lp.xyz / lp.w * 0.5 + 0.5;
    if (q.x < 0.0 || q.x > 1.0 || q.y < 0.0 || q.y > 1.0 || q.z > 1.0) return 1.0;
    float sum = 0.0;
    for (int y = -1; y <= 1; y++) {
        for (int x = -1; x <= 1; x++) {
            float d = texture(uShadowMap, q.xy + vec2(x, y) * uShadowTexel * 1.6).r;
            sum += (q.z - 0.0020 > d) ? 0.0 : 1.0;
        }
    }
    return sum / 9.0;
}

void main() {
    vec2 p = vWorldPos.xz;
    float r = length(p);
    float ang = atan(p.y, p.x);
    float t = uTime;
    vec3 V = normalize(uEye - vWorldPos);
    float camDist = length(uEye - vWorldPos);

    // ---- rippling water surface -------------------------------------------
    // Long low swells + wind chop; fades with distance so the far basin stays
    // calm and does not alias.
    vec2 sw = vec2(
        sin(p.x * 1.35 + t * 0.55) + 0.6 * sin(p.x * 2.9 - p.y * 1.7 + t * 0.8),
        sin(p.y * 1.55 - t * 0.48) + 0.6 * sin(p.y * 2.6 + p.x * 1.9 - t * 0.7));
    float nearFade = 1.0 / (1.0 + camDist * 0.085);
    vec2 tilt = sw * 0.0085 * (0.35 + 0.65 * nearFade);

    // Two scales of rain impacts, concentrated toward the camera so the skim
    // shot catches crisp expanding rings and the plunge keeps them legible.
    tilt += RainRipple(p, t, 1.55, 0.030, 0.0) * (0.35 + 0.65 * nearFade);
    tilt += RainRipple(p, t + 3.7, 3.10, 0.016, 21.0) * nearFade;
    // Ring-wave crests also catch a pinch of high-frequency noise.
    tilt += (vec2(Noise(p * 9.0 + t * 2.0), Noise(p * 9.0 - t * 1.7 + 4.0)) - 0.5)
            * 0.010 * nearFade;

    vec3 N = normalize(vec3(tilt.x, 1.0, tilt.y));

    // ---- wet black concrete beneath the film ------------------------------
    vec3 concrete = vec3(0.030, 0.033, 0.038) * (0.62 + 0.70 * Fbm(p * 0.55));
    concrete *= 0.82 + 0.36 * Noise(p * 5.5);
    // Slab joints: concentric pours plus radial joints every 30 degrees.
    float ringJoint = abs(fract(r / 2.45) - 0.5) * 2.45;
    float slabLine = 1.0 - smoothstep(0.0, 0.035, 0.5 - abs(fract(r / 2.45) - 0.5) * 2.45 - 0.0);
    float rj = 1.0 - smoothstep(0.0, 0.030, 0.5 - abs(fract(r / 2.45 + 0.5) - 0.5) * 2.45);
    float aj = fract(ang / (3.14159265 / 6.0) + 0.5) - 0.5;
    float radialLine = 1.0 - smoothstep(0.0, 0.018, abs(aj) * r * 0.20);
    float joint = max(rj, radialLine) * smoothstep(1.0, 2.2, r);
    concrete *= 1.0 - 0.55 * joint;
    // Shallow film: a little more opaque near the rim and in puddle lenses.
    float depth = 0.55 + 0.45 * Fbm(p * 0.33 + 8.0);

    // ---- planar reflection ------------------------------------------------
    vec2 distortion = vec2(tilt.x, tilt.y) * 0.62;
    vec4 clip = uReflectVP * vec4(vWorldPos, 1.0);
    vec2 ruv = clip.xy / max(clip.w, 1e-4) * 0.5 + 0.5 + distortion;
    ruv = clamp(ruv, vec2(0.002), vec2(0.998));
    vec2 px = uReflectTexel * 0.9;
    vec3 refl = texture(uReflectTex, ruv).rgb * 0.34;
    refl += texture(uReflectTex, ruv + vec2(px.x, 0.0)).rgb * 0.13;
    refl += texture(uReflectTex, ruv - vec2(px.x, 0.0)).rgb * 0.13;
    refl += texture(uReflectTex, ruv + vec2(0.0, px.y)).rgb * 0.13;
    refl += texture(uReflectTex, ruv - vec2(0.0, px.y)).rgb * 0.13;
    refl += texture(uReflectTex, ruv + px).rgb * 0.035;
    refl += texture(uReflectTex, ruv - px).rgb * 0.035;
    // The reflection target is half-res and slightly soft; ripples hide it.

    float NoV = max(dot(N, V), 0.0);
    float fresnel = 0.035 + 0.965 * pow(1.0 - NoV, 5.0);
    // Wet concrete still reflects at steep angles through the water film.
    float mirror = clamp(mix(0.26, 0.97, fresnel) * (0.72 + 0.28 * depth), 0.0, 0.96);

    // ---- direct light on the film and the wet floor -----------------------
    float shadow = ShadowFactor(vWorldPos + vec3(0.0, 0.02, 0.0));
    float ndlK = max(dot(N, uKeyDir), 0.0);
    vec3 Hk = normalize(V + uKeyDir);
    float specK = pow(max(dot(N, Hk), 0.0), 260.0) * 2.6;

    // The central beam lights the basin in a pool; its waist is visible under
    // the water as a shimmering caustic disc.
    float pool = exp(-r * r * 0.055);
    float caust = Fbm(p * 2.3 + vec2(t * 0.11, -t * 0.07)) *
                  (0.55 + 0.45 * sin(p.x * 5.0 + t * 1.2) * sin(p.y * 4.3 - t * 0.9));
    vec3 col = concrete * (uGroundAmb * 1.6 + uSkyAmb * 0.25);
    col *= mix(0.55, 1.0, shadow);
    col += concrete * uBeamColor * pool * 0.55;
    col += uBeamColor * pool * 0.16 * (0.55 + 0.45 * caust);
    // Rain-pocked glints from the key light: minute bright specks on the wave
    // crests facing the top light.
    col += uKeyColor * (specK * 0.05 + ndlK * 0.015) * shadow;
    // Scanner ring lights spill faint cold runs across the water.
    for (int i = 0; i < kRings; i++) {
        float dy = uRingY[i];
        float atten = 1.0 / (1.0 + 0.04 * dy * dy + 0.02 * r * r);
        col += concrete * uRingColor * atten * 0.55;
    }

    // Fresnel-weighted mirror: water colour absorbs a touch of red at depth.
    vec3 waterTint = vec3(0.86, 0.94, 1.0);
    col = mix(col, refl * waterTint, mirror);

    // A last cold haze wedge so the far wall foot sinks into the dark.
    float haze = 1.0 - exp(-max(0.0, camDist - 4.0) * 0.045);
    col = mix(col, uGlowAmb * 0.035, clamp(haze, 0.0, 0.45));

    fragColor = vec4(max(col, vec3(0.0)), 1.0);
}
