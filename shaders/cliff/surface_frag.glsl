#version 330 core

// ElectroBench scene 4 — surface shading.
//
// Every surface is shaded with a Cook-Torrance BRDF (Burley diffuse, GGX
// specular) under a sun whose strength follows the cloud deck, plus
// image-based lighting from the captured storm sky: a nine-coefficient
// spherical-harmonic irradiance for the diffuse term and the cubemap's mip
// chain, selected by roughness, for the specular term. The lower hemisphere of
// that capture is the snow field, so shadowed snow is filled with the cold
// bounce a real snowfield gives. Materials are laid out in metric face
// coordinates (vLocal), so corrugation pitch, board seams, planks and needle
// sprays are all in real units and keep their scale on every object.

in vec3 vWorld;
in vec3 vNormal;
in vec2 vUV;
in vec4 vColor;
in float vMat;
in float vSeed;
in float vEmissive;
in float vTrail;
in float vHeight;
in vec3 vLocal;
in float vMode;

out vec4 fragColor;

uniform vec3 uEyePos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uSkyColor;
uniform vec3 uGroundColor;
uniform vec3 uFogColor;
uniform float uFogDensity;
uniform float uTime;
uniform float uHdrOut;

uniform sampler2D uShadowMap;
uniform sampler2D uContactTex;
uniform mat4 uLightVP;
uniform float uShadowTexel;
uniform float uShadowBias;

uniform int uLightCount;
uniform vec4 uLightPos[12];   // xyz world position, w radius
uniform vec3 uLightColor[12]; // colour * intensity

uniform samplerCube uEnvMap;    // sky, ranges and snow ground, mip-mapped
uniform samplerCube uSkyEnv;    // sky only, mip-mapped (aerial perspective)
uniform vec3 uShIrr[9];         // SH irradiance coefficients of uEnvMap
uniform float uEnvMaxLod;

const float PI = 3.14159265359;

// ------------------------------------------------------------------- noise
float hash21(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}
vec3 hash33(vec3 p) {
    p = fract(p * vec3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return fract((p.xxy + p.yxx) * p.zyx);
}
float vnoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}
float fbm3(vec2 p) {
    float n = 0.0, a = 0.5;
    for (int i = 0; i < 3; i++) {
        n += a * vnoise(p);
        p = mat2(0.80, -0.60, 0.60, 0.80) * p * 2.07 + 13.1;
        a *= 0.5;
    }
    return n / 0.875;
}
float fbm5(vec2 p) {
    float n = 0.0, a = 0.5;
    for (int i = 0; i < 5; i++) {
        n += a * vnoise(p);
        p = mat2(0.80, -0.60, 0.60, 0.80) * p * 2.03 + 17.3;
        a *= 0.5;
    }
    return n / 0.96875;
}
float Ign(vec2 p) {
    return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

// ---------------------------------------------------------------- shadows
// Percentage-closer soft shadows. A blocker search in the 4096 map gives the
// average occluder depth, which sets the penumbra width: hard at the caster's
// foot, soft far away. The receiver then filters a rotated Vogel disk of that
// width, so a pole's shadow is a line where it meets the ground and a soft
// smear twenty metres out.
float ShadowFactor(vec3 P, vec3 N) {
    vec4 sc = uLightVP * vec4(P + N * (uShadowBias + 0.012), 1.0);
    if (sc.w <= 0.0) return 1.0;
    vec3 p = sc.xyz / sc.w * 0.5 + 0.5;
    if (p.x < 0.0 || p.x > 1.0 || p.y < 0.0 || p.y > 1.0 || p.z > 1.0) return 1.0;
    float bias = 0.0006 + 0.0016 * (1.0 - clamp(dot(N, uSunDir), 0.0, 1.0));
    float rot = Ign(gl_FragCoord.xy) * 6.2831853;
    float cs = cos(rot), sn = sin(rot);
    mat2 rm = mat2(cs, -sn, sn, cs);

    const int BS = 32;
    float searchR = uShadowTexel * 11.0;
    float blockerSum = 0.0, blockers = 0.0;
    for (int i = 0; i < BS; i++) {
        float fi = float(i) + 0.5;
        float r = sqrt(fi / float(BS));
        float a = fi * 2.39996323;
        vec2 o = rm * vec2(cos(a), sin(a)) * r * searchR;
        float d = texture(uShadowMap, p.xy + o).r;
        if (d < p.z - bias) { blockerSum += d; blockers += 1.0; }
    }
    if (blockers < 0.5) return 1.0;
    float avgBlocker = blockerSum / blockers;
    float penumbra = clamp((p.z - avgBlocker) * 0.095, uShadowTexel * 0.7, uShadowTexel * 9.0);

    const int TS = 32;
    float sum = 0.0;
    for (int i = 0; i < TS; i++) {
        float fi = float(i) + 0.5;
        float r = sqrt(fi / float(TS));
        float a = fi * 2.39996323;
        vec2 o = rm * vec2(cos(a), sin(a)) * r * penumbra;
        float d = texture(uShadowMap, p.xy + o).r;
        sum += (p.z - bias <= d) ? 1.0 : 0.0;
    }
    return sum / float(TS);
}

// ------------------------------------------------------------- BRDF pieces
// Karis' analytic split-sum environment BRDF: a two-term fit of the
// prefiltered-radiance integral, so the sky reflection has the right shape
// across viewing angle and roughness instead of a flat F0 guess.
vec3 EnvBRDFApprox(vec3 f0, float rough, float NoV) {
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, -0.022);
    const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
    vec4 r = rough * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NoV)) * r.x + r.y;
    vec2 AB = vec2(-1.04, 1.04) * a004 + r.zw;
    return f0 * AB.x + AB.y;
}

vec3 LightSurface(vec3 albedo, float rough, float metal, vec3 N, vec3 V,
                  vec3 L, vec3 radiance, out vec3 specOut) {
    float NdotL = clamp(dot(N, L), 0.0, 1.0);
    specOut = vec3(0.0);
    if (NdotL <= 0.0) return vec3(0.0);
    vec3 Hv = V + L;
    float hl = length(Hv);
    vec3 H = hl > 1e-5 ? Hv / hl : N;
    float NdotV = clamp(dot(N, V), 0.001, 1.0);
    float NdotH = clamp(dot(N, H), 0.0, 1.0);
    float VdotH = clamp(dot(V, H), 0.0, 1.0);

    vec3 F0 = mix(vec3(0.04), albedo, metal);
    vec3 F = F0 + (1.0 - F0) * pow(1.0 - VdotH, 5.0);
    float a = max(rough * rough, 0.002);
    float a2 = a * a;
    float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
    float D = a2 / (PI * d * d + 1e-7);
    float k = (rough + 1.0) * (rough + 1.0) / 8.0;
    float G = (NdotL / (NdotL * (1.0 - k) + k)) * (NdotV / (NdotV * (1.0 - k) + k));
    vec3 spec = F * (D * G / (4.0 * NdotL * NdotV + 1e-4));
    // White-furnace energy compensation: a single-scatter GGX lobe loses energy
    // at high roughness; put the missing share back into the specular term.
    spec *= 1.0 + (1.0 - rough) * 0.18;
    specOut = spec * radiance * NdotL;
    // Burley (Disney) diffuse: retro-reflective at grazing angles and on rough
    // surfaces, unlike plain Lambert.
    float fd90 = 0.5 + 2.0 * rough * VdotH * VdotH;
    float lightScatter = 1.0 + (fd90 - 1.0) * pow(1.0 - NdotL, 5.0);
    float viewScatter = 1.0 + (fd90 - 1.0) * pow(1.0 - NdotV, 5.0);
    return albedo * (1.0 - metal) / PI * radiance * NdotL * lightScatter * viewScatter;
}

// Irradiance from the captured sky for a surface facing n (nine SH terms).
vec3 ShIrradiance(vec3 n) {
    const float kA = 0.282095, kB = 0.488603, kC = 1.092548, kD = 0.315392, kE = 0.546274;
    vec3 E = uShIrr[0] * kA;
    E += uShIrr[1] * (kB * n.y) + uShIrr[2] * (kB * n.z) + uShIrr[3] * (kB * n.x);
    E += uShIrr[4] * (kC * n.x * n.y) + uShIrr[5] * (kC * n.y * n.z)
       + uShIrr[6] * (kD * (3.0 * n.z * n.z - 1.0)) + uShIrr[7] * (kC * n.x * n.z)
       + uShIrr[8] * (kE * (n.x * n.x - n.y * n.y));
    return max(E, vec3(0.0));
}

// Prefiltered specular: roughness picks the mip of the captured environment.
vec3 EnvSpecular(vec3 R, float rough, vec3 f0, float NoV) {
    float lod = 0.6 + rough * rough * (uEnvMaxLod - 0.6);
    vec3 pre = textureLod(uEnvMap, R, lod).rgb;
    return pre * EnvBRDFApprox(f0, rough, NoV);
}

// Tangent frame from screen-space derivatives of position and the metric
// coordinates, so any surface with a 2D layout can carry a bump map without
// precomputed tangents (Schuler, "Normal Mapping Without Precomputed Tangents").
vec3 PerturbNormal(vec3 N, vec3 p, vec2 uv, vec2 dh) {
    vec3 dp1 = dFdx(p), dp2 = dFdy(p);
    vec2 duv1 = dFdx(uv), duv2 = dFdy(uv);
    vec3 dp2perp = cross(dp2, N);
    vec3 dp1perp = cross(N, dp1);
    vec3 T = dp2perp * duv1.x + dp1perp * duv2.x;
    vec3 B = dp2perp * duv1.y + dp1perp * duv2.y;
    float invmax = inversesqrt(max(max(dot(T, T), dot(B, B)), 1e-10));
    vec3 n = normalize(N + (T * dh.x + B * dh.y) * invmax * 0.5);
    return dot(n, N) < 0.0 ? N : n;
}

// ------------------------------------------------------------------- snow
// Snow relief in metres: wind-aligned sastrugi ridges in patches, soft dunes,
// a fine drifted grain and the sparkle facet field.
float SnowHeight(vec2 p) {
    vec2 wdir = normalize(vec2(4.2, 1.7));
    float warp = fbm3(p * 0.21 + 3.0);
    float along = dot(p, wdir) * 7.8 + warp * 3.2;
    float driftPatch = smoothstep(0.36, 0.74, fbm3(p * 0.055 + 9.0));
    float sast = sin(along) * (0.25 + 0.75 * driftPatch) * 0.55
               + sin(along * 2.3 + 1.0 + warp) * 0.14 * driftPatch;
    float dune = fbm3(p * 0.75 + 1.3) - 0.5;
    float fine = fbm3(p * 4.2 + 7.7) - 0.5;
    float grain = vnoise(p * 21.0) - 0.5;
    float grain2 = vnoise(p * 47.0 + 3.0) - 0.5;
    return sast + dune * 1.1 + fine * 0.50 + grain * 0.16 + grain2 * 0.07;
}

// Wind-polished facets: each 1.4 cm cell carries a random mirror tilt; a few
// of them catch the sun and flare. Fades out when a cell is smaller than a
// pixel, which is when real snow stops glittering too.
float SnowSparkle(vec2 p, vec3 N, vec3 H, float foot) {
    float fade = 1.0 - smoothstep(0.006, 0.016, foot);
    if (fade <= 0.001) return 0.0;
    vec3 rnd = hash33(vec3(floor(p * 72.0), 2.7));
    vec3 fn = normalize(N + vec3(rnd.x - 0.5, 0.0, rnd.y - 0.5) * 1.35);
    float g = pow(max(dot(fn, H), 0.0), 2400.0);
    float present = step(0.78, rnd.z);
    // A coarser, weaker glitter that survives to a few tens of metres.
    vec3 rnd2 = hash33(vec3(floor(p * 19.0), 9.1));
    vec3 fn2 = normalize(N + vec3(rnd2.x - 0.5, 0.0, rnd2.y - 0.5) * 0.9);
    float g2 = pow(max(dot(fn2, H), 0.0), 420.0) * step(0.5, rnd2.z);
    float fade2 = 1.0 - smoothstep(0.02, 0.05, foot);
    return g * present * fade + g2 * fade2 * 0.35;
}

// ---------------------------------------------------------------- foliage
// A pine bough card: a central twig with side twigs sweeping toward the tip,
// each lined with needles. Returns coverage (0 = see through).
float SegDist(vec2 p, vec2 a, vec2 b) {
    vec2 ab = b - a;
    float t = clamp(dot(p - a, ab) / max(dot(ab, ab), 1e-6), 0.0, 1.0);
    return length(p - (a + ab * t));
}
float SprayCoverage(vec2 c, float seed) {
    float cov = smoothstep(0.011, 0.006, abs(c.x - 0.5)) * smoothstep(0.0, 0.06, c.y);
    for (int i = 0; i < 7; i++) {
        float side = ((i & 1) == 0) ? 1.0 : -1.0;
        float v0 = 0.10 + 0.125 * float(i) + (hash21(vec2(float(i), seed)) - 0.5) * 0.04;
        vec2 sA = vec2(0.5, v0);
        vec2 sB = vec2(0.5 + side * 0.46, min(v0 + 0.33 + 0.08 * hash21(vec2(seed, float(i))), 1.0));
        float alongMax = length(sB - sA);
        vec2 dir = (sB - sA) / alongMax;
        vec2 nrm = vec2(-dir.y, dir.x);
        vec2 rel = c - sA;
        float along = dot(rel, dir);
        float perp = dot(rel, nrm);
        if (along < -0.02 || along > alongMax + 0.02) continue;
        cov = max(cov, smoothstep(0.008, 0.004, abs(perp)) * step(along, alongMax));
        // Needles leave the twig on both sides and sweep toward the twig tip.
        float nl = 0.17 * (1.0 - 0.7 * clamp(along / alongMax, 0.0, 1.0));
        float ap = abs(perp);
        float q = (along + ap * 0.45 + seed) * 44.0;
        float f = abs(fract(q) - 0.5);
        float w = 0.13 * (1.0 - ap / max(nl, 1e-3));
        float needle = smoothstep(w, w - 0.035, f) * step(ap, nl) * step(0.0, along) * step(along, alongMax);
        cov = max(cov, needle);
    }
    // The leader at the top of the card carries its own short needles.
    if (c.y > 0.82) {
        float ap = abs(c.x - 0.5);
        float q = (c.y + ap * 0.6) * 50.0;
        float f = abs(fract(q) - 0.5);
        float w = 0.14 * (1.0 - ap / 0.16);
        cov = max(cov, smoothstep(w, w - 0.035, f) * step(ap, 0.16));
    }
    return cov;
}

// --------------------------------------------------------------- materials
void main() {
    vec3 N = normalize(vNormal);
    vec3 V = normalize(uEyePos - vWorld);
    float dist = length(uEyePos - vWorld);
    float foot = dist * 0.0022;              // roughly metres per display pixel
    float n1 = vnoise(vWorld.xz * 0.13 + vWorld.y * 0.21 + vSeed * 3.1);
    float n2 = vnoise(vWorld.xz * 1.35 + vWorld.y * 0.9 + vSeed * 5.7);
    float n3 = vnoise(vWorld.xz * 6.5 + vWorld.y * 4.1);

    float mat = floor(vMat + 0.5);
    vec3 snowCol = vec3(0.90, 0.93, 0.975);
    vec3 albedo = vColor.rgb;
    float rough = 0.78;
    float metal = 0.0;
    vec3 emission = vec3(0.0);
    float snowAccum = 0.0;
    // Bump in metric face coordinates: (dh/du, dh/dv) with the layout chosen
    // per material; the tangent frame turns it into a world-space normal.
    vec2 buv = vLocal.xy;
    vec2 dh = vec2(0.0);
    float bumpScale = 1.0;
    bool isSnow = false;
    bool isFoliage = false;
    float foliageCut = 1.0;

    if (mat < 0.5) {
        // Snow-covered mountain terrain. Steep faces shed snow onto dark rock.
        isSnow = true;
        buv = vWorld.xz;
        // Wind-blown snow plastered over dark rock: the bare patches are a
        // dusted grey-brown, not black, and only the steepest ribs clear off.
        vec3 rock = vec3(0.21, 0.215, 0.235) * (0.62 + 0.60 * n2);
        float rockMask = smoothstep(0.62, 0.18, N.y + (n1 - 0.5) * 0.26 + (n2 - 0.5) * 0.34 + (n3 - 0.5) * 0.14);
        rockMask = max(rockMask, smoothstep(0.30, 0.10, N.y));
        float detailFade = clamp(1.0 - foot * 1.5, 0.0, 1.0);
        // Tilted sedimentary strata on exposed faces, with snow caught on ledges.
        float bedCoord = vWorld.y * 0.85 + vWorld.x * 0.11 - vWorld.z * 0.07
                       + (vnoise(vWorld.xz * 0.23) - 0.5) * 2.4;
        float bed = vnoise(vec2(bedCoord * 1.9, 0.5));
        float ledge = smoothstep(0.62, 0.84, vnoise(vec2(bedCoord * 3.1, n2 * 1.5)));
        float crevice = smoothstep(0.58, 0.80, vnoise(vec2((vWorld.x + vWorld.z) * 1.9, vWorld.y * 0.35)));
        rock *= 1.0 + ((bed - 0.5) * 0.8 - crevice * 0.35 * detailFade);
        rock = mix(rock, snowCol * 0.9, ledge * 0.75 * detailFade);
        // Clean snow with faint wind-packed variation; dirtier low down.
        float altT = clamp((vWorld.y - 4.0) / 55.0, 0.0, 1.0);
        vec3 snow = snowCol * (0.93 + 0.10 * n2 + 0.04 * n3);
        snow = mix(snow * vec3(0.93, 0.94, 0.95), snow, altT);
        // Wind-scoured blue-grey patches.
        float drift = smoothstep(0.50, 0.86, vnoise(vec2(vWorld.x * 0.42 + vWorld.z * 0.31,
                                                           vWorld.z * 1.65 - vWorld.x * 1.15) + vSeed));
        snow = mix(snow, snow * vec3(0.86, 0.90, 0.98), drift * 0.5);
        albedo = mix(snow, rock, rockMask);
        // Grit and dirt where the airbase is ploughed and trafficked.
        float nearBase = 1.0 - smoothstep(60.0, 95.0, max(abs(vWorld.x), abs(vWorld.z + 3.0)));
        float grit = smoothstep(0.62, 0.90, fbm3(vWorld.xz * 0.35 + 2.0)) * nearBase;
        albedo = mix(albedo, vec3(0.30, 0.29, 0.27), grit * 0.45 * (1.0 - rockMask));
        // Explosion scorch marks on the ground.
        vec2 scorchPos[9];
        scorchPos[0] = vec2(48.0, -8.0); scorchPos[1] = vec2(-37.0, -28.0);
        scorchPos[2] = vec2(21.5, -28.0); scorchPos[3] = vec2(52.0, 2.0);
        scorchPos[4] = vec2(-46.0, -48.0); scorchPos[5] = vec2(-10.0, 30.0);
        scorchPos[6] = vec2(11.0, 61.0); scorchPos[7] = vec2(-6.0, 87.0);
        scorchPos[8] = vec2(34.0, -36.0);
        float scorchT[9];
        scorchT[0]=11.2;scorchT[1]=15.6;scorchT[2]=20.2;scorchT[3]=24.2;
        scorchT[4]=28.6;scorchT[5]=33.2;scorchT[6]=38.8;scorchT[7]=43.2;
        scorchT[8]=25.0;
        for (int i = 0; i < 9; i++) {
            float age = uTime - scorchT[i];
            if (age < 0.0) continue;
            float r = distance(vWorld.xz, scorchPos[i]);
            float k = exp(-r * r * 0.018) * (1.0 - exp(-age * 0.6));
            k *= 0.7 + 0.3 * vnoise(vWorld.xz * 1.7 + float(i));
            albedo = mix(albedo, vec3(0.045, 0.040, 0.036), k * 0.80 * (1.0 - rockMask));
        }
        albedo *= 1.0 - vTrail * 0.30;
        rough = mix(0.52, 0.92, rockMask);
        rough += vTrail * 0.12;
        // Relief: sastrugi and drifts on the snow, strata on the rock.
        float eps = max(0.012, foot * 0.7);
        float hC = SnowHeight(buv);
        float hX = SnowHeight(buv + vec2(eps, 0.0));
        float hZ = SnowHeight(buv + vec2(0.0, eps));
        dh = vec2(hC - hX, hC - hZ) * (0.55 / eps);
        float rockH = vnoise(buv * 2.3 + vWorld.y * 1.1) + 0.5 * vnoise(buv * 7.0 + vWorld.y * 3.0);
        float rockHx = vnoise((buv + vec2(eps, 0.0)) * 2.3 + vWorld.y * 1.1) + 0.5 * vnoise((buv + vec2(eps, 0.0)) * 7.0 + vWorld.y * 3.0);
        float rockHz = vnoise((buv + vec2(0.0, eps)) * 2.3 + vWorld.y * 1.1) + 0.5 * vnoise((buv + vec2(0.0, eps)) * 7.0 + vWorld.y * 3.0);
        dh = mix(dh, vec2(hC * 0.0 + (rockH - rockHx), (rockH - rockHz)) * (0.9 / eps), rockMask);
        bumpScale = 1.0 - smoothstep(0.10, 0.45, foot) * 0.7;
    } else if (mat < 1.5) {
        // Painted corrugated steel cladding. The sheet's width runs across
        // vLocal.x and its length along vLocal.z, so the ribs are a sine in x
        // with a 76 mm pitch; sheet edges and fastener rows sit at |x| = half
        // width, which the unit box places at +-0.5.
        buv = (vMode > 0.5 && vMode < 1.5) ? vLocal.xz : vLocal.xy;
        float pitch = 0.0762;
        float phase = buv.x * 6.2831853 / pitch;
        float ribFade = 1.0 - smoothstep(0.012, 0.030, foot);
        float corr = sin(phase);
        dh.x = cos(phase) * 1.4 * ribFade;
        float wallness = 1.0 - smoothstep(0.35, 0.75, abs(N.y));
        // Weathering runs down the sheet: rust bleeding from the fixings and
        // the top edge, chalking paint, frost in the shaded lower third. The
        // streaks are laid out in world space so they run on across sheet seams
        // instead of restarting on every sheet.
        float streakN = fbm5(vec2((vWorld.x + vWorld.z) * 1.7, vWorld.y * 0.22 + 1.0));
        float streak = smoothstep(0.66, 0.94, streakN) * wallness;
        float chip = smoothstep(0.70, 0.90, vnoise(buv * 14.0 + vSeed * 7.0));
        float frost = smoothstep(0.55, 0.90, vnoise(vec2(buv.x * 2.2, buv.y * 0.7 + 7.0))) * wallness;
        albedo = vColor.rgb * (0.86 + 0.14 * n2);
        albedo *= 1.0 - 0.06 * ribFade * (0.5 - 0.5 * corr);
        albedo = mix(albedo, vec3(0.21, 0.11, 0.06), streak * 0.22);
        albedo = mix(albedo, vec3(0.26, 0.27, 0.28), chip * 0.40);
        albedo = mix(albedo, snowCol * 0.93, frost * 0.28);
        // Individual sheets (dynamic boxes): a shadow line where each sheet
        // meets its neighbour and a row of fasteners along both edges.
        if (vMode > 0.5 && vMode < 1.5) {
            float ex = abs(vLocal.x) / max(0.5f * 1.0f, 1e-3);   // 0 centre .. 1 edge (1 m sheets)
            float seam = smoothstep(0.93f, 1.0f, ex);
            albedo *= 1.0 - seam * 0.13;
            dh.y -= seam * 1.2;
            float fx = abs(abs(vLocal.x) - 0.40f);
            float fz = abs(fract(vLocal.z * 3.33f + 0.5f) - 0.5f) / 3.33f;
            float fast = smoothstep(0.03f, 0.015f, fx) * smoothstep(0.05f, 0.025f, fz);
            albedo = mix(albedo, vec3(0.32f, 0.33f, 0.34f), fast * 0.7f * (1.0f - smoothstep(0.01f, 0.03f, foot)));
            rough = mix(rough, 0.5f, fast);
        }
        rough = 0.42 + 0.14 * n1 + streak * 0.40 + chip * 0.10 - frost * 0.08;
        metal = chip * 0.75;
        // Snow holds on the shallower parts of the arch and sheds from the
        // steep sides, which stay bare painted steel with rust streaks.
        snowAccum = 0.88;
    } else if (mat < 2.5) {
        // Dark steel: corrugated door leaves, galvanised posts, beams and pipes.
        float corr = sin(buv.x * 41.9 + vSeed);
        float ribFade = (1.0 - smoothstep(0.02, 0.05, foot)) * (1.0 - smoothstep(0.55, 0.8, abs(N.y))) * 0.6;
        dh.x = cos(buv.x * 41.9 + vSeed) * 1.0 * ribFade;
        float spangle = smoothstep(0.55, 0.85, vnoise(buv * 23.0 + vSeed * 5.0));
        float whiteRust = smoothstep(0.60, 0.88, fbm3(buv * 2.1 + 3.0));
        float wear = smoothstep(0.55, 0.88, n3) * 0.35;
        albedo = vColor.rgb * (0.80 + 0.22 * n2) * (0.90 + 0.10 * corr * ribFade);
        albedo = mix(albedo, vec3(0.42, 0.44, 0.46), spangle * 0.25);
        albedo = mix(albedo, vec3(0.55, 0.57, 0.58), whiteRust * 0.55);
        albedo = mix(albedo, vec3(0.20, 0.16, 0.12), wear);
        rough = 0.38 + 0.14 * n1 + whiteRust * 0.45 + wear * 0.2;
        metal = mix(0.85, 0.25, whiteRust * 0.7);
        snowAccum = 0.7;
    } else if (mat < 3.5) {
        // Cast concrete: board-form courses every 20 cm with tie holes, damp
        // stains, efflorescence and hairline cracks.
        float board = smoothstep(0.045, 0.0, abs(fract(buv.y * 5.0) - 0.5) - 0.42);
        dh.y = board * 0.6 * (1.0 - smoothstep(0.02, 0.06, foot));
        vec2 tieCell = floor(buv * 1.6);
        vec2 tieF = fract(buv * 1.6) - 0.5;
        float tie = smoothstep(0.06, 0.03, length(tieF)) * step(0.72, hash21(tieCell + vSeed));
        float stain = smoothstep(0.48, 0.82, fbm3(vec2(buv.x * 0.7 + 3.0, buv.y * 0.22 + vSeed)));
        float stain2 = smoothstep(0.55, 0.85, fbm3(vec2(buv.x * 2.5 + 8.0, buv.y * 0.5)));
        float cracks = smoothstep(0.76, 0.80, vnoise(buv * 1.9 + vSeed)) * 0.45;
        float pores = smoothstep(0.70, 0.95, vnoise(buv * 60.0));
        float bloom = smoothstep(0.62, 0.90, fbm3(buv * 1.1 + 5.0)) * (1.0 - abs(N.y)) * 0.5;
        albedo = vColor.rgb * (0.84 + 0.22 * n2) * (0.92 + 0.10 * board);
        albedo = mix(albedo, albedo * 0.72, stain * 0.7);
        albedo = mix(albedo, albedo * 0.86, stain2 * 0.5);
        albedo = mix(albedo, vec3(0.70, 0.70, 0.66), bloom * 0.5);
        albedo *= 1.0 - cracks * 0.5 - pores * 0.25 * (1.0 - smoothstep(0.004, 0.012, foot));
        albedo *= 1.0 - tie * 0.6;
        rough = 0.88 + 0.08 * n1 - stain * 0.10;
        snowAccum = 0.85;
    } else if (mat < 4.5) {
        // Glazing: dark glass with a warm lit room behind, mirror-sharp sky.
        albedo = vec3(0.012, 0.016, 0.022);
        rough = 0.06;
        metal = 0.0;
        float lit = smoothstep(0.40, 0.62, vnoise(vWorld.xy * 0.9 + vWorld.z * 0.4 + vSeed * 3.0));
        // Daylight glass: a dark mirror with a faint warm room behind it.
        emission = vec3(1.0, 0.80, 0.55) * (0.03 + 0.14 * lit) * (0.50 + vEmissive);
        snowAccum = 0.0;
    } else if (mat < 5.5) {
        // Timber crates: planks along the face with grain, seams and steel banding.
        float plankW = 0.14;
        float pi = floor(buv.y / plankW);
        float plankF = fract(buv.y / plankW);
        float seam = smoothstep(0.08, 0.0, plankF) + smoothstep(0.92, 1.0, plankF);
        float grain = vnoise(vec2(buv.x * 3.0 + hash21(vec2(pi, vSeed)) * 7.0, buv.y * 55.0));
        float grain2 = vnoise(vec2(buv.x * 0.6, buv.y * 9.0 + pi));
        float band = smoothstep(0.012, 0.0, abs(fract(buv.x * 1.1 + 0.5) - 0.5) - 0.47) * step(0.5, hash21(vec2(pi, 3.0)));
        dh.y = (grain - 0.5) * 0.5 * (1.0 - smoothstep(0.01, 0.03, foot)) - seam * 1.2;
        albedo = vColor.rgb * (0.78 + 0.34 * grain2) * (0.86 + 0.24 * grain);
        albedo *= 1.0 - seam * 0.6;
        albedo = mix(albedo, vec3(0.30, 0.31, 0.33), band * 0.8);
        rough = 0.86 - band * 0.4;
        metal = band * 0.6;
        snowAccum = 1.0;
    } else if (mat < 6.5) {
        // Broken rock and rubble chunks thrown out by the blasts.
        albedo = vColor.rgb * (0.70 + 0.55 * n2);
        float pits = smoothstep(0.60, 0.90, vnoise(buv * 40.0));
        albedo *= 1.0 - pits * 0.3;
        dh = vec2(vnoise(buv * 30.0) - 0.5, vnoise(buv * 30.0 + 5.0) - 0.5) * 2.0 * (1.0 - smoothstep(0.01, 0.04, foot));
        rough = 0.92;
        snowAccum = 1.0;
    } else if (mat < 7.5) {
        // Snow heaped on pine boughs and the leader spire: lumpy, softly lit.
        isSnow = true;
        float lump = fbm3(buv * 7.0 + vSeed * 11.0);
        dh = vec2(vnoise(buv * 14.0 + 1.0) - 0.5, vnoise(buv * 14.0 + 3.0) - 0.5) * 1.2;
        albedo = snowCol * (0.90 + 0.12 * lump);
        rough = 0.55;
    } else if (mat < 8.5) {
        // Painted red hazard steel with chipped, weathered patches.
        float chip = smoothstep(0.62, 0.86, vnoise(buv * 5.0 + 3.0));
        float streak = smoothstep(0.58, 0.90, fbm3(vec2(buv.x * 6.0, buv.y * 0.5 + 2.0)));
        albedo = vColor.rgb * (0.82 + 0.26 * n2);
        albedo = mix(albedo, vec3(0.19, 0.18, 0.17), chip * 0.45);
        albedo = mix(albedo, albedo * 0.75, streak * 0.4);
        rough = 0.32 + chip * 0.30 + streak * 0.15;
        metal = chip * 0.6;
        snowAccum = 0.15;
    } else if (mat < 9.5) {
        // Rubber tyres and dark plastics.
        albedo = vColor.rgb * (0.65 + 0.35 * n2);
        rough = 0.72;
        snowAccum = 0.35;
    } else if (mat < 10.5) {
        // Pine bark: furrowed vertical ridges and corky plates with lichen.
        float hcoord = buv.x + vSeed * 2.7;
        float warp = vnoise(vec2(hcoord * 1.9, buv.y * 0.55));
        float ridge = vnoise(vec2(hcoord * 7.5 + warp * 2.2, buv.y * 1.05 + warp * 1.6));
        float plate = vnoise(vec2(hcoord * 3.1 + warp, buv.y * 1.7 + 4.0));
        float gRidge = 1.0 - smoothstep(0.10, 0.40, foot * 7.5);
        dh.x = (ridge - 0.5) * 3.0 * gRidge;
        albedo = vColor.rgb * (0.80 + 0.34 * plate);
        albedo *= mix(1.0, 0.84 + 0.34 * ridge, gRidge * 0.9 + 0.1);
        albedo *= 1.0 - 0.50 * (1.0 - smoothstep(0.0, 0.16, abs(ridge - 0.5))) * gRidge;
        float lichen = smoothstep(0.62, 0.88, vnoise(vec2(hcoord * 2.7, buv.y * 1.35) + 17.0));
        albedo = mix(albedo, vec3(0.150, 0.158, 0.128), lichen * 0.32);
        rough = 0.92;
        snowAccum = 0.5;
    } else if (mat < 11.5) {
        // Conifer foliage: the card is a twig with side twigs and needles
        // (cut out where there is none), shaded with a crown-blended normal,
        // darker toward the twig and in the pockets inside the crown.
        isFoliage = true;
        isSnow = false;
        float big = vnoise(vWorld.xz * 0.85 + vec2(vWorld.y * 0.50, 3.1));
        float mid = vnoise(vWorld.xz * 3.4 + vec2(vWorld.y * 2.1, 7.3));
        float fine = vnoise(vWorld.xz * 11.0 + vWorld.y * 5.6 + 1.7);
        albedo = vColor.rgb;
        albedo *= 0.72 + 0.36 * big + 0.26 * (mid - 0.5);
        float twig = smoothstep(0.16, 0.0, abs(vLocal.x - 0.5));
        albedo = mix(albedo, vec3(0.10, 0.075, 0.045), twig * 0.8);
        albedo *= 0.86 + 0.28 * fine;
        rough = 0.68;
        if (vMode < 1.5) {
            foliageCut = SprayCoverage(vLocal.xy, vSeed * 7.0);
            if (foliageCut < 0.5) discard;
        }
        dh = vec2(fine - 0.5, mid - 0.5) * 0.6;
    } else if (mat < 12.5) {
        // Storage tanks: rolled painted steel with plate courses, weld seams,
        // rivet rows, rust streaks running down from the roof, grime at the
        // base and rime frost on the upper shell. u wraps the shell.
        float wall = 1.0 - smoothstep(0.35, 0.70, abs(N.y));
        float bands = 0.5 + 0.5 * sin(buv.y * 4.4 + 0.6);
        float course = smoothstep(0.035, 0.0, abs(fract(buv.y * 0.42 + 0.21) - 0.5));
        dh.y = course * 0.8 * (1.0 - smoothstep(0.02, 0.06, foot));
        float weather = smoothstep(0.52, 0.86, fbm3(vec2(buv.x * 1.9, buv.y * 0.6)));
        float streak = smoothstep(0.54, 0.90, fbm5(vec2(buv.x * 4.4, buv.y * 0.16 + 3.1)));
        streak *= wall * smoothstep(2.2, 6.8, vWorld.y);
        float rivet = smoothstep(0.80, 0.96, vnoise(vec2(buv.x * 15.0, buv.y * 15.0 + 1.3)));
        rivet *= wall * smoothstep(0.02, 0.0, abs(fract(buv.y * 0.42 + 0.21) - 0.5) - 0.045);
        float frost = smoothstep(0.58, 0.90, vnoise(vec2(buv.x * 1.4, buv.y * 2.4)));
        float rime = smoothstep(5.0, 7.0, vWorld.y) * frost * wall;
        albedo = vColor.rgb * (0.82 + 0.18 * n2 + 0.04 * bands);
        albedo *= 1.0 - wall * course * 0.26;
        albedo *= 1.0 - rivet * 0.32;
        albedo = mix(albedo, vec3(0.42, 0.27, 0.13), weather * 0.12 + streak * 0.34);
        albedo = mix(albedo, vec3(0.20, 0.19, 0.17), smoothstep(1.8, 0.0, vWorld.y) * wall * 0.32);
        albedo = mix(albedo, snowCol * 0.94, rime * 0.30);
        rough = 0.26 + 0.14 * n1 + weather * 0.20 + streak * 0.22 + rime * 0.28;
        metal = mix(0.80, 0.30, streak * 0.6);
        snowAccum = 1.0;
    } else if (mat < 13.5) {
        // Ploughed runway and apron: wet dark tarmac with slush, ice sheen and
        // standing water that mirrors the sky.
        float plowed = fbm3(vec2(vWorld.x * 0.85 + 3.0, vWorld.z * 0.12));
        float slush = smoothstep(0.44, 0.74, plowed * 0.65 + n2 * 0.35);
        float puddle = smoothstep(0.62, 0.72, fbm3(vWorld.xz * 0.45 + 11.0)) * (1.0 - slush);
        float aggregate = smoothstep(0.55, 0.85, vnoise(vWorld.xz * 48.0));
        albedo = vColor.rgb * (0.70 + 0.40 * n2) * (0.85 + 0.30 * aggregate);
        albedo = mix(albedo, snowCol * 0.80, slush * 0.55);
        albedo = mix(albedo, vec3(0.045, 0.047, 0.052), puddle * 0.9);
        rough = mix(0.42, 0.66, slush);
        rough = mix(rough, 0.04, puddle);
        rough += 0.10 * aggregate * (1.0 - puddle);
        dh = vec2(aggregate - 0.5, vnoise(vWorld.xz * 48.0 + 3.0) - 0.5) * 0.5 * (1.0 - smoothstep(0.01, 0.03, foot)) * (1.0 - puddle);
        snowAccum = 0.0;
    } else if (mat < 14.5) {
        // Painted lines and markings, worn and snow-dusted.
        albedo = vColor.rgb * (0.80 + 0.22 * n2);
        float wear = smoothstep(0.50, 0.80, fbm3(vWorld.xz * 3.0));
        albedo = mix(albedo, vec3(0.12, 0.12, 0.13), wear * 0.55);
        rough = 0.60;
        snowAccum = 0.25;
    } else if (mat < 15.5) {
        albedo = vColor.rgb;
        rough = 0.35;
        emission = vec3(1.0, 0.72, 0.40) * (3.2 + 2.0 * vEmissive);
        snowAccum = 0.0;
    } else if (mat < 16.5) {
        // Snow resting on the boughs: a soft, lumpy cap that follows the card.
        isSnow = true;
        float lump = fbm3(vLocal.xy * 5.0 + vSeed * 9.0);
        float edge = smoothstep(0.0, 0.25, vLocal.x) * smoothstep(1.0, 0.75, vLocal.x);
        if (lump * edge < 0.22) discard;
        dh = vec2(vnoise(vLocal.xy * 12.0 + 1.0) - 0.5, vnoise(vLocal.xy * 12.0 + 3.0) - 0.5) * 1.0;
        albedo = snowCol * (0.91 + 0.10 * lump);
        rough = 0.56;
    } else if (mat < 17.5) {
        // Creosoted timber pole: dark, oily brown with long vertical grain,
        // silvered where the weather has worn the tar off, sawn flat on top.
        float grain = vnoise(vec2((vWorld.x + vWorld.z) * 9.0, vWorld.y * 0.6));
        float grain2 = vnoise(vec2((vWorld.x - vWorld.z) * 31.0, vWorld.y * 2.0));
        float wear = smoothstep(0.55, 0.85, fbm3(vec2((vWorld.x + vWorld.z) * 1.3, vWorld.y * 0.25 + 3.0)));
        albedo = vColor.rgb * (0.70 + 0.45 * grain + 0.18 * grain2) * (0.85 + 0.3 * n2);
        albedo = mix(albedo, vec3(0.42, 0.40, 0.36), wear * 0.45);
        dh.x = (grain - 0.5) * 0.8;
        rough = 0.86;
        snowAccum = 0.85;
    } else {
        albedo = vColor.rgb * (0.75 + 0.4 * n2);
        rough = 0.75;
        snowAccum = 0.8;
    }

    // Snow settles on every upward face: roofs, tanks, crates, pine tiers.
    if (snowAccum > 0.0 && !isFoliage) {
        float cover = smoothstep(0.42, 1.05, N.y + (n1 - 0.5) * 0.30 + (n2 - 0.5) * 0.16);
        cover *= snowAccum;
        if (cover > 0.001) {
            vec3 snowA = snowCol * (0.90 + 0.12 * n2);
            albedo = mix(albedo, snowA, cover);
            rough = mix(rough, 0.52, cover);
            metal = mix(metal, 0.0, cover);
            // Snow lying on a surface follows its relief (ribs, planks, boards)
            // and adds its own drifted grain on top.
            vec2 drift = vec2(vnoise(vWorld.xz * 3.1 + 1.0) - 0.5, vnoise(vWorld.xz * 3.1 + 4.0) - 0.5) * 1.1
                       + vec2(vnoise(vWorld.xz * 14.0) - 0.5, vnoise(vWorld.xz * 14.0 + 7.0) - 0.5) * 0.5;
            dh = mix(dh, dh * 0.45 + drift, cover);
            isSnow = isSnow || cover > 0.5;
        }
    }

    // Relief normal in world space.
    if (abs(dh.x) + abs(dh.y) > 1e-4) {
        vec3 Np = PerturbNormal(N, vWorld, buv, dh * bumpScale);
        N = normalize(mix(N, Np, 0.9));
    }

    float shadow = ShadowFactor(vWorld, N);
    vec3 NoVn = N;
    float NoV = clamp(dot(N, V), 0.0, 1.0);
    vec3 f0 = mix(vec3(0.04), albedo, metal);

    vec3 total = vec3(0.0);
    vec3 specSum;
    if (isSnow) {
        // Snow: a half-wrapped diffuse lobe (light leaks a little around the
        // grains into the terminator) plus the broad, weak specular of ice.
        vec3 L = uSunDir;
        float NdotL = clamp(dot(N, L), 0.0, 1.0);
        float wrap = clamp((dot(N, L) + 0.45) / 1.45, 0.0, 1.0);
        vec3 sunRad = uSunColor * shadow;
        total += albedo / PI * sunRad * mix(NdotL, wrap * NdotL * 1.15, 0.35);
        total += LightSurface(albedo, rough, metal, N, V, L, sunRad, specSum);
        total += specSum * 0.35;
        // Light that enters the top layer and scatters out toward the camera:
        // strongest looking into the sun, where snow glows instead of shading.
        float through = pow(clamp(dot(-V, L), 0.0, 1.0), 3.0);
        float thin = 1.0 - NdotL;
        total += albedo * uSunColor * (0.030 + 0.11 * through) * thin * (0.35 + 0.65 * shadow);
    } else {
        total += LightSurface(albedo, rough, metal, N, V, uSunDir, uSunColor * shadow, specSum);
        total += specSum;
    }

    // Image-based lighting: sky and snow-bounce irradiance for the diffuse
    // term, the prefiltered capture for the specular term.
    vec3 irradiance = ShIrradiance(N);
    total += albedo * (1.0 - metal) / PI * irradiance;
    vec3 R = reflect(-V, N);
    total += EnvSpecular(R, rough, f0, NoV);

    // Thin evergreen needles glow green-gold when the sun is behind them.
    if (isFoliage) {
        float leafBack = pow(clamp(dot(-V, uSunDir), 0.0, 1.0), 2.4);
        total += albedo * uSunColor * leafBack * (0.16 + 0.20 * shadow) * vec3(1.10, 1.06, 0.62);
    }

    // Dynamic explosion flashes and fires.
    for (int i = 0; i < uLightCount; i++) {
        vec3 Lvec = uLightPos[i].xyz - vWorld;
        float d2 = dot(Lvec, Lvec);
        float radius = max(uLightPos[i].w, 0.1);
        if (d2 > radius * radius) continue;
        float d = sqrt(d2);
        vec3 L = Lvec / max(d, 0.001);
        float win = clamp(1.0 - d / radius, 0.0, 1.0);
        float att = win * win / (1.0 + 0.035 * d2);
        vec3 lcol;
        total += LightSurface(albedo, rough, metal, N, V, L, uLightColor[i] * att, lcol);
        total += lcol;
    }

    total += emission;

    // Wind-polished snow grains glint in the sun near the camera.
    if (isSnow) {
        vec3 Hh = normalize(uSunDir + V);
        float glint = SnowSparkle(vWorld.xz, N, Hh, foot);
        total += uSunColor * glint * shadow * 22.0;
    }

    // Baked contact shadows from every airbase footprint.
    float contact = 1.0;
    if (mat < 0.5) {
        vec2 cuv = vec2((vWorld.x + 70.0) / 140.0, (vWorld.z + 85.0) / 180.0);
        if (cuv.x > 0.0 && cuv.x < 1.0 && cuv.y > 0.0 && cuv.y < 1.0)
            contact = texture(uContactTex, cuv).r;
    }
    total *= mix(0.40, 1.0, contact);

    // Contact darkening at the foot of walls, poles, crates and vehicles.
    if (mat > 0.5 && mat < 14.5) {
        float hem = mix(0.70, 1.0, smoothstep(-0.15, 1.35, vHeight + (n2 - 0.5) * 0.45));
        total *= hem;
    }

    // Aerial perspective: the storm haze between the camera and the surface
    // takes the colour of the sky in the viewing direction (brighter toward the
    // sun), thickening with distance and near the ground.
    float fogAmt = 1.0 - exp(-dist * uFogDensity * exp(-max(vWorld.y + 12.0, 0.0) * 0.010));
    fogAmt = clamp(fogAmt, 0.0, 0.97);
    vec3 hazeDir = normalize(vec3(-V.x, 0.0, -V.z) + vec3(1e-4));
    hazeDir = normalize(vec3(hazeDir.x, 0.045, hazeDir.z));
    vec3 fogCol = textureLod(uSkyEnv, hazeDir, 2.5).rgb;
    total = mix(total, fogCol, fogAmt);

    if (uHdrOut < 0.5) {
        total = total / (total + 1.0);
        total = pow(total, vec3(1.0 / 2.2));
    }
    fragColor = vec4(total, 1.0);
}
