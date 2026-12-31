#version 330 core

// ElectroBench scene 4 — winter storm sky.
//
// One program serves three targets, selected by uMode:
//   0  per-frame view sky: broken stratocumulus deck ray-marched through a
//      slab, low winter sun glowing through it, two ranges of distant peaks and
//      the snow haze that sits against them. The sun disc itself is added by
//      the cheap sky-fill pass at full supersampled resolution.
//   1  environment capture: the same sky plus the snow field in the lower
//      hemisphere (its radiance comes from the CPU, which integrates the upper
//      half first), for image-based lighting.
//   2  sky-only capture: clouds and sun glow without the ranges or the ground,
//      for aerial perspective and blizzard fog. Alpha is the transmittance
//      toward the sun along the ray, so the texel under the sun disc tells the
//      CPU how much of the sun the clouds let through.

in vec2 vNdc;
out vec4 fragColor;

uniform mat4 uInvViewProj;
uniform vec3 uEyePos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform float uTime;
uniform float uHdrOut;
uniform int uMode;
uniform vec3 uGroundRad;

const float PI = 3.14159265359;

// --------------------------------------------------------------- cloud noise
float hash31(vec3 p) {
    p = fract(p * 0.1031);
    p += dot(p, p.yzx + 33.33);
    return fract((p.x + p.y) * p.z);
}

float valueNoise3(vec3 p) {
    vec3 i = floor(p);
    vec3 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float n000 = hash31(i);
    float n100 = hash31(i + vec3(1.0, 0.0, 0.0));
    float n010 = hash31(i + vec3(0.0, 1.0, 0.0));
    float n110 = hash31(i + vec3(1.0, 1.0, 0.0));
    float n001 = hash31(i + vec3(0.0, 0.0, 1.0));
    float n101 = hash31(i + vec3(1.0, 0.0, 1.0));
    float n011 = hash31(i + vec3(0.0, 1.0, 1.0));
    float n111 = hash31(i + vec3(1.0, 1.0, 1.0));
    return mix(mix(mix(n000, n100, f.x), mix(n010, n110, f.x), f.y),
               mix(mix(n001, n101, f.x), mix(n011, n111, f.x), f.y), f.z);
}

const mat3 kRot = mat3(0.00, 0.80, 0.60,
                      -0.80, 0.36, -0.48,
                      -0.60, -0.48, 0.64);

float fbm3(vec3 p, int oct) {
    float n = 0.0, a = 0.5, norm = 0.0;
    for (int i = 0; i < 5; i++) {
        if (i >= oct) break;
        n += a * valueNoise3(p);
        norm += a;
        p = kRot * p * 2.07 + 11.3;
        a *= 0.5;
    }
    return n / norm;
}

// Cloud deck: a slab between 760 m and 1500 m. Density is a shape field that
// decides where the bank is, a detail field that carves the cauliflower edges
// and a height profile that is densest in the lower-middle of the slab.
const float kCloudBase = 760.0;
const float kCloudTop = 1500.0;
const vec3 kWind = vec3(19.0, 0.0, 6.0);

float CloudShape(vec3 p) {
    vec3 q = p * vec3(0.00052, 0.00095, 0.00052) + vec3(uTime * 0.0062, 0.0, uTime * 0.0021);
    // Domain warp tears the deck into wind-sheared banks and rolls.
    float w = fbm3(q * 1.7 + 3.1, 2);
    return fbm3(q + w * 0.55, 3);
}

float CloudDensity(vec3 p, float shape) {
    float h = (p.y - kCloudBase) / (kCloudTop - kCloudBase);
    float profile = smoothstep(0.0, 0.16, h) * (1.0 - smoothstep(0.45, 1.0, h));
    // A gap in the deck lets the low sun through; it is soft and sits over
    // the sun's bearing so the shadows on the airbase stay defined.
    vec3 sunAz = normalize(vec3(uSunDir.x, 0.0, uSunDir.z) + vec3(1e-4));
    vec3 pAz = normalize(vec3(p.x - uEyePos.x, 0.0, p.z - uEyePos.z) + vec3(1e-4));
    float gap = smoothstep(0.30, 0.90, dot(pAz, sunAz)) * smoothstep(0.45, 0.98, dot(normalize(p - uEyePos), uSunDir));
    float cover = 0.545 - 0.12 * gap;
    float detail = fbm3(p * 0.0062 + vec3(uTime * 0.05, 0.0, 0.0), 2);
    float d = shape + (detail - 0.5) * 0.42 - cover;
    // The gap thins whatever bank happens to sit over the sun instead of
    // only shifting the threshold, so the disc always shows through it.
    return clamp(d * 4.2, 0.0, 1.0) * profile * (1.0 - 0.985 * gap);
}

float Hg(float g, float c) {
    float g2 = g * g;
    return (1.0 - g2) / (12.566 * pow(max(1.0 + g2 - 2.0 * g * c, 0.001), 1.5));
}

// March the deck along d. Returns radiance in rgb and optical transmittance in
// a, so the caller can fade the ranges and the sun disc behind it.
vec4 MarchClouds(vec3 d, float sd, float jitter) {
    float dy = max(d.y, 1e-3);
    // Rays close to the horizon would march for ever through the slab: cap
    // the path length and let the haze below swallow the rest.
    float t0 = (kCloudBase - uEyePos.y) / dy;
    float t1 = (kCloudTop - uEyePos.y) / dy;
    t1 = min(t1, t0 + 9000.0);
    if (t0 < 0.0) t0 = 0.0;

    const int N = 20;
    float dt = (t1 - t0) / float(N);
    float t = t0 + dt * jitter;
    vec3 acc = vec3(0.0);
    float trans = 1.0;

    // Scattering: a forward lobe for the silver lining, an isotropic share for
    // the multiple scattering that lights cloud bodies from every direction.
    float ph = 0.55 * Hg(0.62, sd) + 0.45 * Hg(0.12, sd);
    vec3 sunCol = uSunColor * 0.80;
    // Skylight and snow bounce reaching the cloud from above and below.
    // Cloud bodies are lit from every side by the bright sky and the snow
    // below; even their shaded undersides stay a light grey.
    vec3 skyTop = vec3(1.10, 1.20, 1.40);
    vec3 snowBounce = vec3(0.98, 1.00, 1.04) * 0.90;
    float sigma = 0.011;

    for (int i = 0; i < N; i++) {
        vec3 p = uEyePos + d * t;
        p.xz += kWind.xz * uTime * 0.08;
        float shape = CloudShape(p);
        // Early out on the cheap field before paying for the detail octaves.
        if (shape < 0.42 || trans < 0.004) { t += dt; continue; }
        float dens = CloudDensity(p, shape);
        if (dens > 0.004) {
            // Light march: three samples toward the sun give the optical depth
            // that decides whether this cell is lit or in the cloud's shadow.
            float tauL = 0.0;
            float ls = 70.0;
            for (int j = 0; j < 3; j++) {
                vec3 q = p + uSunDir * (ls * (float(j) + 0.6));
                q.xz += kWind.xz * uTime * 0.08;
                float s2 = CloudShape(q);
                if (s2 > 0.42) tauL += CloudDensity(q, s2) * ls;
            }
            float lit = exp(-tauL * 0.021);
            // The powder effect: thin, sun-facing edges go dark and grumpy,
            // dense bodies scatter more evenly. Two-lobe blend.
            float powder = 1.0 - exp(-dens * 2.6);
            float sunTerm = lit * (0.35 + 0.65 * powder);
            float ambUp = 0.55 + 0.45 * clamp((p.y - kCloudBase) / 640.0, 0.0, 1.0);
            vec3 S = sunCol * (ph * sunTerm * 3.2 + 0.05 * lit)
                   + mix(snowBounce, skyTop, ambUp) * (0.72 + 0.28 * powder);
            float dtau = dens * dt * sigma;
            float a = 1.0 - exp(-dtau);
            acc += trans * a * S;
            trans *= exp(-dtau);
        }
        t += dt;
    }
    return vec4(acc, trans);
}

// ------------------------------------------------------------------- ranges
// Two ranges of peaks sampled on the azimuth circle (no seam behind the
// camera), with a pseudo-normal from the ridge slope so the sun lights one
// side of each crest and snow sticks to the flatter faces.
vec3 ShadeRange(vec3 dir, float layer, out float cover) {
    float fi = float(layer);
    vec2 az = dir.xz / max(length(dir.xz), 1e-4);
    vec2 q = az * (3.0 + fi * 2.0) + fi * 19.7;
    float r1 = 1.0 - abs(2.0 * valueNoise3(vec3(q * 3.0, fi)) - 1.0);
    float r2 = 1.0 - abs(2.0 * valueNoise3(vec3(q * 7.5, fi + 2.0)) - 1.0);
    float r3 = 1.0 - abs(2.0 * valueNoise3(vec3(q * 17.0, fi + 4.0)) - 1.0);
    float ridge = r1 * r1 * (0.62 + 0.30 * r2) + r2 * r3 * 0.22;
    float crest = (0.085 - fi * 0.030) + ridge * (0.19 - fi * 0.075);
    cover = 1.0 - smoothstep(crest - 0.0015, crest + 0.0015, dir.y);
    if (cover <= 0.0) return vec3(0.0);
    // Slope of the crest line along the azimuth: faces turned toward the sun
    // catch light, the lee sides fall into blue shadow.
    float e = 0.012;
    float q2a = (3.0 + fi * 2.0);
    vec2 qa = normalize(az + vec2(e, 0.0)) * q2a + fi * 19.7;
    vec2 qb = normalize(az - vec2(e, 0.0)) * q2a + fi * 19.7;
    float ra = 1.0 - abs(2.0 * valueNoise3(vec3(qa * 3.0, fi)) - 1.0);
    float rb = 1.0 - abs(2.0 * valueNoise3(vec3(qb * 3.0, fi)) - 1.0);
    float slope = ((ra * ra) - (rb * rb)) / (2.0 * e);
    vec2 sunAz = normalize(uSunDir.xz + vec2(1e-4));
    float facing = clamp(dot(normalize(az + vec2(1e-4)), sunAz) * 0.6 + slope * 0.55, -1.0, 1.0);
    float depthBelow = clamp((crest - dir.y) * 9.0, 0.0, 1.0);
    float snow = smoothstep(0.35, 0.75, valueNoise3(vec3(dir.xz * 220.0, dir.y * 140.0 + fi)) + 0.35 - depthBelow * 0.25);
    vec3 rock = vec3(0.055, 0.062, 0.080);
    vec3 snowCol = vec3(0.80, 0.85, 0.93);
    vec3 albedo = mix(rock, snowCol, snow);
    float ndl = clamp(facing, 0.0, 1.0) * uSunDir.y * 1.6 + 0.08;
    vec3 col = albedo * (uSunColor * ndl * 0.55 + vec3(0.55, 0.63, 0.78) * 0.75);
    return col;
}

vec3 Aces(vec3 x) {
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

void main() {
    vec4 farP = uInvViewProj * vec4(vNdc, 1.0, 1.0);
    vec3 dir = normalize(farP.xyz / farP.w - uEyePos);
    float h = max(dir.y, 0.0);
    float sd = max(dot(dir, uSunDir), 0.0);

    // Clear winter air between the banks: deep steel blue overhead, pale and
    // bright toward the horizon, with the sun's forward scattering brightening
    // the air on its side of the sky.
    vec3 zenith = vec3(0.46, 0.58, 0.86);
    vec3 horizon = vec3(1.08, 1.14, 1.26);
    vec3 sky = mix(horizon, zenith, pow(h, 0.55));
    sky += uSunColor * (pow(sd, 6.0) * 0.17 + pow(sd, 36.0) * 0.55) * (0.35 + 0.65 * exp(-h * 3.0));

    // Ranges sit under the deck; the deck decides how much of them shows.
    vec3 ranges = vec3(0.0);
    float rangeCover = 0.0;
    if (uMode != 2 && dir.y > -0.02) {
        for (int i = 1; i >= 0; i--) {
            float c;
            vec3 rc = ShadeRange(dir, float(i), c);
            float air = mix(0.62, 0.40, float(i)) + 0.35 * exp(-max(dir.y, 0.0) * 16.0);
            vec3 hazed = mix(rc, horizon + uSunColor * pow(sd, 3.0) * 0.16, clamp(air, 0.0, 1.0));
            ranges = mix(ranges, hazed, c);
            rangeCover = max(rangeCover, c);
        }
    }

    vec4 clouds = vec4(0.0, 0.0, 0.0, 1.0);
    if (dir.y > 0.0) {
        float jitter = hash31(vec3(gl_FragCoord.xy, 3.7));
        clouds = MarchClouds(dir, sd, jitter);
    }

    vec3 col = mix(sky, ranges, rangeCover);
    // Only the upper range pokes above the low horizon haze; it is nearer and
    // so takes less air than the far one.
    col = mix(col, clouds.rgb, 1.0 - clouds.a);
    // The deck is thicker than the air under it, so the ranges fade behind it.
    col = mix(col, clouds.rgb, rangeCover * (1.0 - clouds.a) * 0.5);

    // Snow haze sits low against the mountains, brighter on the sun side.
    float haze = exp(-max(dir.y, 0.0) * 9.0);
    vec3 hazeCol = vec3(0.98, 1.04, 1.14) + uSunColor * pow(sd, 3.0) * 0.30;
    if (uMode != 2) col = mix(col, hazeCol, haze * 0.55);

    if (uMode == 1) {
        // Snow field below the horizon: its radiance is the sun and sky
        // irradiance reflected by an 0.9 albedo, integrated by the CPU.
        float below = smoothstep(0.0, -0.08, dir.y);
        col = mix(col, uGroundRad, below);
        // Darker far down: the near ground is shaded by trees and buildings.
        col *= 1.0 - 0.18 * smoothstep(-0.2, -1.0, dir.y);
    } else if (dir.y < 0.0) {
        col = mix(hazeCol, vec3(0.62, 0.68, 0.76), clamp(-dir.y * 6.0, 0.0, 1.0));
    }

    float alpha = 1.0;
    if (uMode == 2) alpha = clouds.a;

    if (uHdrOut < 0.5) {
        col = Aces(col * 0.75);
        col = pow(col, vec3(1.0 / 2.2));
    }
    fragColor = vec4(col, alpha);
}
