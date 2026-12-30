#version 330 core

in vec3 vWorld;
in vec3 vNormal;
in vec2 vUV;
in vec4 vColor;
in float vMat;
in float vSeed;
in float vEmissive;
in float vTrail;
in float vHeight;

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

const float PI = 3.14159265359;

float hash21(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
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

float fbm2(vec2 p) {
    float n = 0.0, a = 0.5;
    for (int i = 0; i < 3; i++) {
        n += a * vnoise(p);
        p = mat2(0.80, -0.60, 0.60, 0.80) * p * 2.07 + 13.1;
        a *= 0.5;
    }
    return n;
}

float SnowRelief(vec2 xz) {
    float base = fbm2(xz * 0.95 + 3.7);
    float ridge = vnoise(vec2(xz.x * 2.6 + xz.y * 1.9, xz.y * 11.0 - xz.x * 7.5));
    return base + 0.18 * ridge;
}

float Ign(vec2 p) {
    return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

// Percentage-closer soft shadows (PCSS). A blocker search in the shadow map
// gives the average depth of the occluder, which sets the penumbra width: hard
// contact at the caster's foot, soft edges far away. The receiver then
// ray-marches a rotated Vogel disk across that penumbra.
float ShadowFactor(vec3 P, vec3 N) {
    vec4 sc = uLightVP * vec4(P + N * (uShadowBias + 0.018), 1.0);
    if (sc.w <= 0.0) return 1.0;
    vec3 p = sc.xyz / sc.w * 0.5 + 0.5;
    if (p.x < 0.0 || p.x > 1.0 || p.y < 0.0 || p.y > 1.0 || p.z > 1.0) return 1.0;
    float bias = 0.0012 + 0.0030 * (1.0 - clamp(dot(N, uSunDir), 0.0, 1.0));
    float rot = Ign(gl_FragCoord.xy) * 6.2831853;
    float cs = cos(rot), sn = sin(rot);
    mat2 rm = mat2(cs, -sn, sn, cs);

    const int BS = 25;
    float searchR = uShadowTexel * 8.0;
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
    float penumbra = clamp((p.z - avgBlocker) * 0.085,
                           uShadowTexel * 0.8, uShadowTexel * 7.0);

    const int TS = 16;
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
    if (NdotL <= 0.0) { specOut = vec3(0.0); return vec3(0.0); }
    vec3 Hv = V + L;
    float hl = length(Hv);
    vec3 H = hl > 1e-5 ? Hv / hl : N;
    float NdotV = clamp(dot(N, V), 0.001, 1.0);
    float NdotH = clamp(dot(N, H), 0.0, 1.0);
    float VdotH = clamp(dot(V, H), 0.0, 1.0);

    vec3 F0 = mix(vec3(0.04), albedo, metal);
    vec3 F = F0 + (1.0 - F0) * pow(1.0 - VdotH, 5.0);
    float a = rough * rough;
    float a2 = a * a;
    float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
    float D = a2 / (PI * d * d + 1e-5);
    float k = (rough + 1.0) * (rough + 1.0) / 8.0;
    float G = (NdotL / (NdotL * (1.0 - k) + k)) *
              (NdotV / (NdotV * (1.0 - k) + k));
    vec3 spec = F * (D * G / (4.0 * NdotL * NdotV + 1e-4));
    // White-furnace energy compensation: a single-scatter GGX lobe loses energy
    // at high roughness; put the missing share back into the specular term.
    spec *= 1.0 + (1.0 - rough) * 0.18;
    specOut = spec * radiance * NdotL;
    // Burley (Disney) diffuse, the model most game engines use: retro-
    // reflective at grazing angles and rougher surfaces, unlike plain Lambert.
    float fd90 = 0.5 + 2.0 * rough * VdotH * VdotH;
    float lightScatter = 1.0 + (fd90 - 1.0) * pow(1.0 - NdotL, 5.0);
    float viewScatter = 1.0 + (fd90 - 1.0) * pow(1.0 - NdotV, 5.0);
    return albedo * (1.0 - metal) / PI * radiance * NdotL * lightScatter * viewScatter;
}

void main() {
    vec3 N = normalize(vNormal);
    vec3 V = normalize(uEyePos - vWorld);
    float dist = length(uEyePos - vWorld);
    float foot = dist * 0.0022;
    float n1 = vnoise(vWorld.xz * 0.13 + vWorld.y * 0.21 + vSeed * 3.1);
    float n2 = vnoise(vWorld.xz * 1.35 + vWorld.y * 0.9 + vSeed * 5.7);
    float n3 = vnoise(vWorld.xz * 6.5 + vWorld.y * 4.1);

    float mat = floor(vMat + 0.5);
    vec3 snowCol = vec3(0.80, 0.84, 0.91);
    vec3 albedo = vColor.rgb;
    float rough = 0.78;
    float metal = 0.0;
    vec3 emission = vec3(0.0);
    float snowAccum = 0.0;

    if (mat < 0.5) {
        // Snow-covered mountain terrain. Steep faces shed snow onto dark rock.
        vec3 rock = vec3(0.052, 0.059, 0.072) * (0.72 + 0.55 * n2);
        float rockMask = smoothstep(0.82, 0.46, N.y + (n1 - 0.5) * 0.22 + (n2 - 0.5) * 0.30 + (n3 - 0.5) * 0.14);
        rockMask = max(rockMask, smoothstep(0.48, 0.22, N.y));
        albedo = mix(snowCol * (0.88 + 0.16 * n2), rock, rockMask);
        // Altitude tint: higher snow is whiter, low snow is dirtier.
        float altT = clamp((vWorld.y - 8.0) / 55.0, 0.0, 1.0);
        albedo = mix(albedo, snowCol * 1.06, altT * 0.18 * (1.0 - rockMask));
        // Tilted sedimentary strata on exposed faces, with snow caught on ledges.
        float bedCoord = vWorld.y * 0.85 + vWorld.x * 0.11 - vWorld.z * 0.07
                       + (vnoise(vWorld.xz * 0.23) - 0.5) * 2.4;
        float detailFade = clamp(1.0 - foot * 1.5, 0.0, 1.0);
        float bed = vnoise(vec2(bedCoord * 1.9, 0.5));
        float ledge = smoothstep(0.66, 0.84, vnoise(vec2(bedCoord * 3.1, n2 * 1.5)));
        float crevice = smoothstep(0.60, 0.80, vnoise(vec2((vWorld.x + vWorld.z) * 1.9, vWorld.y * 0.35)));
        albedo *= 1.0 + rockMask * ((bed - 0.5) * 0.8 - crevice * 0.35 * detailFade);
        albedo = mix(albedo, snowCol * 0.85, rockMask * ledge * 0.7 * detailFade);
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
        for (int i=0;i<9;i++){
            float age = uTime - scorchT[i];
            if (age < 0.0) continue;
            float r = distance(vWorld.xz, scorchPos[i]);
            float k = exp(-r*r*0.018) * (1.0 - exp(-age*0.6));
            albedo = mix(albedo, vec3(0.05,0.045,0.04), k*0.55);
            rough = mix(rough, 0.95, k*0.4);
        }
        // Wind scoured blue-grey patches and shallow troughs in the snow.
        float drift = smoothstep(0.52, 0.86, vnoise(vec2(vWorld.x * 0.42 + vWorld.z * 0.31,
                                                           vWorld.z * 1.65 - vWorld.x * 1.15) + vSeed));
        albedo = mix(albedo, vec3(0.61, 0.70, 0.82), (1.0 - rockMask) * smoothstep(0.55, 0.88, n1) * 0.22);
        albedo *= 1.0 - drift * (1.0 - rockMask) * 0.10;
        albedo *= 1.0 - vTrail * 0.52;
        rough = mix(0.58, 0.94, rockMask);
        rough += vTrail * 0.15;
        // Fine drifting grain.
        float grain = vnoise(vWorld.xz * 32.0 + vWorld.y * 23.0);
        albedo *= 0.92 + 0.15 * grain * clamp(1.0 - foot * 4.0, 0.0, 1.0);
    } else if (mat < 1.5) {
        // Painted steel cladding: horizontal ribs, seams, rust bleed and frost.
        float wallness = 1.0 - smoothstep(0.35, 0.75, abs(N.y));
        float ribs = 0.5 + 0.5 * sin(vWorld.y * 9.5 + n2 * 0.8);
        float seams = smoothstep(0.46, 0.50, abs(fract(vWorld.y * 0.72 + vWorld.x * 0.05) - 0.5));
        float streak = smoothstep(0.50, 0.86, vnoise(vec2((vWorld.x + vWorld.z) * 1.7, vWorld.y * 0.22 + 3.1)));
        float rust = smoothstep(0.60, 0.90, vnoise(vec2((vWorld.x - vWorld.z) * 2.8, vWorld.y * 1.1))) * wallness;
        float frost = smoothstep(0.55, 0.90, vnoise(vec2((vWorld.x + vWorld.z) * 0.9, vWorld.y * 2.2 + 7.0))) * wallness;
        albedo = vColor.rgb * (0.78 + 0.26 * n2);
        albedo *= mix(1.0, 0.80 + 0.16 * ribs - 0.22 * seams + 0.08 * streak, wallness);
        albedo = mix(albedo, vec3(0.16, 0.075, 0.035), rust * 0.32);
        albedo = mix(albedo, snowCol * 0.92, frost * 0.30);
        rough = 0.48 + 0.16 * n1 + 0.20 * rust - 0.10 * frost;
        metal = 0.35;
        snowAccum = 1.0;
    } else if (mat < 2.5) {
        // Corrugated dark steel: door leaves, vents and beams.
        float corr = 0.5 + 0.5 * sin((vWorld.x + vWorld.z) * 22.0);
        float wear = smoothstep(0.55, 0.88, n3) * 0.35;
        albedo = vColor.rgb * (0.70 + 0.28 * n2) * (0.86 + 0.20 * corr);
        albedo = mix(albedo, vec3(0.20, 0.16, 0.12), wear);
        rough = 0.34 + 0.18 * n1 + wear;
        metal = 0.82;
        snowAccum = 0.7;
    } else if (mat < 3.5) {
        // Cast concrete: stains, pores and hairline cracks.
        float stain = smoothstep(0.48, 0.82, vnoise(vec2(vWorld.x * 0.8 + vWorld.z * 0.5, vWorld.z * 0.35)));
        float cracks = smoothstep(0.74, 0.80, vnoise(vec2(vWorld.x * 2.4, vWorld.z * 0.8) + vWorld.y)) * 0.35;
        albedo = vColor.rgb * (0.76 + 0.32 * n2) * (0.90 + 0.15 * stain) * (1.0 - cracks * 0.5);
        rough = 0.88;
        snowAccum = 0.78;
    } else if (mat < 4.5) {
        albedo = vec3(0.018, 0.024, 0.032);
        rough = 0.08;
        metal = 0.15;
        float lit = smoothstep(0.25, 0.55, n2 + vSeed * 0.2);
        emission = vec3(1.0, 0.56, 0.24) * (0.25 + 1.25 * lit) * (0.50 + vEmissive);
        snowAccum = 0.0;
    } else if (mat < 5.5) {
        // Timber crates: planks, grain and dark seams.
        float planks = 0.5 + 0.5 * sin((vWorld.x + vWorld.z + vWorld.y * 0.7) * 11.0);
        float grain2 = vnoise(vec2(vWorld.x * 7.0 + vWorld.z * 3.0, vWorld.y * 9.0));
        albedo = vColor.rgb * (0.76 + 0.34 * n2) * (0.88 + 0.18 * planks) * (0.90 + 0.18 * grain2);
        rough = 0.86;
        snowAccum = 1.0;
    } else if (mat < 6.5) {
        albedo = vColor.rgb * (0.72 + 0.55 * n2);
        rough = 0.92;
        snowAccum = 1.0;
    } else if (mat < 7.5) {
        albedo = snowCol * (0.90 + 0.18 * n2);
        rough = 0.60;
        snowAccum = 1.0;
    } else if (mat < 8.5) {
        // Painted red hazard steel with chipped, weathered patches.
        float chip = smoothstep(0.62, 0.86, vnoise(vec2(vWorld.x * 5.0 + vWorld.z * 3.0, vWorld.y * 4.0)));
        albedo = vColor.rgb * (0.80 + 0.28 * n2);
        albedo = mix(albedo, vec3(0.17, 0.16, 0.15), chip * 0.35);
        rough = 0.30 + chip * 0.25;
        metal = 0.45;
        snowAccum = 0.15;
    } else if (mat < 9.5) {
        albedo = vColor.rgb * (0.65 + 0.35 * n2);
        rough = 0.96;
        snowAccum = 0.35;
    } else if (mat < 10.5) {
        // Pine bark: furrowed vertical ridges and corky plates with lichen,
        // built the same way as the scene 3 street trees.
        float hcoord = vWorld.x + vWorld.z * 1.31 + vSeed * 2.7;
        float warp = vnoise(vec2(hcoord * 1.9, vWorld.y * 0.55));
        float along = vWorld.y * 1.05 + warp * 1.6;
        float ridge = vnoise(vec2(hcoord * 7.5 + warp * 2.2, along));
        float plate = vnoise(vec2(hcoord * 3.1 + warp, vWorld.y * 1.7 + 4.0));
        float furrow = 1.0 - smoothstep(0.0, 0.16, abs(ridge - 0.5));
        float gRidge = 1.0 - smoothstep(0.10, 0.40, foot * 7.5);
        albedo = vColor.rgb * (0.80 + 0.34 * plate);
        albedo *= mix(1.0, 0.84 + 0.34 * ridge, gRidge * 0.9 + 0.1);
        albedo *= 1.0 - 0.50 * furrow * gRidge;
        float lichen = smoothstep(0.62, 0.88, vnoise(vec2(hcoord * 2.7, vWorld.y * 1.35) + 17.0));
        albedo = mix(albedo, vec3(0.150, 0.158, 0.128), lichen * 0.32);
        rough = 0.92;
        snowAccum = 0.5;
    } else if (mat < 11.5) {
        // Conifer foliage: each bough and needle card carries its own green
        // tint and a crown-blended shading normal, like the scene 3 trees. The
        // noise adds clumps, dark pockets inside the crown and sunlit tips.
        float big = vnoise(vWorld.xz * 0.85 + vec2(vWorld.y * 0.50, 3.1));
        float mid = vnoise(vWorld.xz * 3.4 + vec2(vWorld.y * 2.1, 7.3));
        float fine = vnoise(vWorld.xz * 11.0 + vWorld.y * 5.6 + 1.7);
        float gMid = 1.0 - smoothstep(0.18, 0.55, foot * 3.4);
        float gFine = 1.0 - smoothstep(0.18, 0.55, foot * 11.0);
        albedo = vColor.rgb;
        albedo *= 0.78 + 0.36 * big + 0.26 * (mid - 0.5) * gMid;
        float gap = smoothstep(0.30, 0.72, mid);
        albedo *= mix(0.64, 1.12, gap);
        albedo *= mix(1.0, 0.78 + 0.50 * fine, gFine);
        albedo = mix(albedo, albedo * 1.30 + vec3(0.016, 0.020, 0.004),
                     smoothstep(0.66, 0.95, fine) * 0.40 * gFine);
        rough = mix(0.62, 0.86, 1.0 - gap) + 0.08 * fine;
        snowAccum = 0.62;
    } else if (mat < 12.5) {
        // Storage tanks: rolled painted steel with plate courses, horizontal
        // and vertical weld seams, rivet rows, rust streaks running down from
        // the roof, grime at the base and rime frost on the upper shell.
        float wall = 1.0 - smoothstep(0.35, 0.70, abs(N.y));
        float bands = 0.5 + 0.5 * sin(vWorld.y * 4.4 + 0.6);
        float seamsV = smoothstep(0.94, 1.0, abs(sin((vWorld.x + vWorld.z) * 2.8 + vWorld.y * 0.4)));
        float course = smoothstep(0.035, 0.0, abs(fract(vWorld.y * 0.42 + 0.21) - 0.5));
        float weather = smoothstep(0.52, 0.86, vnoise(vec2((vWorld.x - vWorld.z) * 1.9, vWorld.y * 0.6)));
        // Long vertical rust and dirt streaks that start near the rim.
        float streak = smoothstep(0.54, 0.90, vnoise(vec2((vWorld.x + vWorld.z) * 4.4, vWorld.y * 0.16 + 3.1)));
        streak *= wall * smoothstep(2.2, 6.8, vWorld.y);
        // Dotted rivet rows along the seams.
        float rivet = smoothstep(0.80, 0.96, vnoise(vec2((vWorld.x - vWorld.z) * 15.0,
                                                         vWorld.y * 15.0 + 1.3)));
        rivet *= wall * smoothstep(0.02, 0.0, abs(fract(vWorld.y * 0.42 + 0.21) - 0.5) - 0.045);
        float frost = smoothstep(0.58, 0.90, vnoise(vec2((vWorld.x + vWorld.z) * 1.4, vWorld.y * 2.4)));
        float rime = smoothstep(5.0, 7.0, vWorld.y) * frost * wall;
        albedo = vColor.rgb * (0.80 + 0.20 * n2 + 0.05 * bands);
        albedo *= 1.0 - wall * (seamsV * 0.30 + course * 0.26);
        albedo *= 1.0 - rivet * 0.32;
        albedo = mix(albedo, vec3(0.42, 0.27, 0.13), weather * 0.14 + streak * 0.34);
        albedo = mix(albedo, vec3(0.20, 0.19, 0.17), smoothstep(1.8, 0.0, vWorld.y) * wall * 0.32);
        albedo = mix(albedo, snowCol * 0.94, rime * 0.30);
        rough = 0.26 + 0.16 * n1 + weather * 0.20 + streak * 0.22 + rime * 0.28;
        metal = mix(0.78, 0.30, streak * 0.6);
        snowAccum = 1.0;
    } else if (mat < 13.5) {
        // Ploughed runway and apron: wet dark tarmac with slush and ice sheen.
        float plowed = vnoise(vec2(vWorld.x * 0.85 + 3.0, vWorld.z * 0.12));
        float slush = smoothstep(0.46, 0.78, plowed * 0.65 + n2 * 0.35);
        float wet = smoothstep(0.55, 0.85, n1 * 0.6 + n3 * 0.4);
        albedo = vColor.rgb * (0.70 + 0.40 * n2);
        albedo = mix(albedo, snowCol * 0.72, slush * 0.50);
        rough = mix(0.26, 0.62, slush);
        rough += 0.18 * wet * (1.0 - slush);
        snowAccum = 0.0;
    } else if (mat < 14.5) {
        albedo = vColor.rgb * (0.78 + 0.25 * n2);
        rough = 0.66;
        snowAccum = 0.0;
    } else if (mat < 15.5) {
        albedo = vColor.rgb;
        rough = 0.35;
        emission = vec3(1.0, 0.72, 0.40) * (3.2 + 2.0 * vEmissive);
        snowAccum = 0.0;
    } else if (mat < 16.5) {
        // Snow heaped on pine boughs and the leader spire.
        albedo = snowCol * (0.90 + 0.16 * n2);
        rough = 0.58;
        snowAccum = 1.0;
    } else {
        albedo = vColor.rgb * (0.75 + 0.4 * n2);
        rough = 0.75;
        snowAccum = 0.8;
    }

    // Snow settles on every upward face: roofs, tanks, crates, pine tiers.
    if (snowAccum > 0.0) {
        float cover = smoothstep(0.52, 0.86, N.y + (n1 - 0.5) * 0.24 + (n2 - 0.5) * 0.12);
        cover *= snowAccum;
        if (mat > 6.5 && mat < 7.5) cover = max(cover, 0.55);
        albedo = mix(albedo, snowCol * (0.88 + 0.2 * n2), cover);
        rough = mix(rough, 0.56, cover);
        metal = mix(metal, 0.0, cover);
    }

    // Procedural relief normal: snow sastrugi, drifting ridges and rough rock/metal.
    if (foot < 0.8) {
        float eps = max(0.06, foot * 1.4);
        if (mat < 0.5) {
            float hC = SnowRelief(vWorld.xz);
            float hX = SnowRelief(vWorld.xz + vec2(eps, 0.0));
            float hZ = SnowRelief(vWorld.xz + vec2(0.0, eps));
            vec3 bump = clamp(vec3(hC - hX, 0.0, hC - hZ) * (0.90 / eps), vec3(-1.8), vec3(1.8));
            vec3 Np = N + bump * clamp(1.0 - foot * 0.8, 0.0, 1.0);
            N = Np / max(length(Np), 1e-4);
        } else {
            float hC = fbm2(vWorld.xz * 1.7 + vWorld.y * 1.1);
            float hX = fbm2((vWorld.xz + vec2(eps, 0.0)) * 1.7 + vWorld.y * 1.1);
            float hZ = fbm2((vWorld.xz + vec2(0.0, eps)) * 1.7 + vWorld.y * 1.1);
            float strength = (mat < 3.5) ? 0.38 : (mat < 6.5 ? 0.30 : 0.14);
            vec3 bump = vec3(hC - hX, 0.0, hC - hZ) * (strength / eps);
            vec3 Np = N + bump * clamp(1.0 - foot * 0.8, 0.0, 1.0);
            float nl = length(Np);
            if (nl > 1e-4) N = Np / nl;
        }
    }

    float shadow = ShadowFactor(vWorld, N);
    vec3 total = vec3(0.0);
    vec3 specSum;
    total += LightSurface(albedo, rough, metal, N, V, uSunDir, uSunColor * shadow, specSum);
    total += specSum;

    // Sky and snow-bounce ambient.
    vec3 ambient = mix(uGroundColor, uSkyColor, 0.5 + 0.5 * N.y);
    total += albedo * (1.0 - metal) * ambient;
    // A little sunlight wraps through the top snow layer, softening shadows.
    total += albedo * uSunColor * shadow * ((mat < 0.5) ? 0.040 : 0.018);

    // Sky reflection: ice, glass, wet steel and grazing snow pick up the
    // overcast, integrated with the split-sum environment BRDF.
    float NoVe = clamp(dot(N, V), 0.0, 1.0);
    vec3 f0e = mix(vec3(0.04), albedo, metal);
    vec3 Re = reflect(-V, N);
    vec3 envCol = mix(uGroundColor, uSkyColor * 1.35, smoothstep(-0.25, 0.45, Re.y));
    total += envCol * EnvBRDFApprox(f0e, rough, NoVe);
    // Light scattered inside snow keeps its shaded side cold blue, not grey.
    if (mat < 0.5) {
        float snowy = smoothstep(0.25, 0.65, dot(albedo, vec3(0.333)));
        total += albedo * vec3(0.010, 0.028, 0.060) * snowy * (1.0 - shadow * 0.75);
        // Subsurface scattering: sunlight that enters the snow grain and exits
        // toward the camera when looking into the sun, plus warm wrap light
        // through thin drift edges. This is what makes lit snow glow.
        vec3 Ns = normalize(N + vec3(0.0, 0.45, 0.0));
        float wrapSun = clamp(dot(Ns, uSunDir) * 0.5 + 0.5, 0.0, 1.0);
        float through = pow(clamp(dot(-V, uSunDir), 0.0, 1.0), 2.2);
        total += albedo * uSunColor * snowy * (0.015 * wrapSun * (0.35 + 0.65 * shadow)
                 + 0.070 * through * (0.30 + 0.70 * shadow));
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
        total += LightSurface(albedo, rough, metal, N, V, L,
                              uLightColor[i] * att, lcol);
        total += lcol;
    }

    // Thin evergreen needles glow green-gold when the sun is behind them,
    // the same back-light term the scene 3 foliage uses.
    if (mat > 10.5 && mat < 11.5) {
        float leafBack = pow(clamp(dot(-V, uSunDir), 0.0, 1.0), 2.4);
        total += albedo * uSunColor * leafBack * (0.16 + 0.20 * shadow) * vec3(1.10, 1.06, 0.62);
    }

    total += emission;

    // Baked contact shadows from every airbase footprint.
    float contact = 1.0;
    if (mat < 0.5) {
        vec2 cuv = vec2((vWorld.x + 70.0) / 140.0, (vWorld.z + 85.0) / 180.0);
        if (cuv.x > 0.0 && cuv.x < 1.0 && cuv.y > 0.0 && cuv.y < 1.0)
            contact = texture(uContactTex, cuv).r;
    }
    total *= mix(0.32, 1.0, contact);

    // Contact darkening at the foot of walls, poles, crates and vehicles.
    if (mat > 0.5 && mat < 14.5) {
        float hem = mix(0.64, 1.0, smoothstep(-0.15, 1.35, vHeight + (n2 - 0.5) * 0.45));
        total *= hem;
    }

    // Wind-polished snow grains glint in the sun near the camera.
    if (mat < 0.5) {
        float nearW = clamp(1.0 - foot * 7.0, 0.0, 1.0);
        if (nearW > 0.001) {
            vec2 cell = floor(vWorld.xz * 42.0 + vWorld.y * 9.0);
            float rnd = hash21(cell);
            vec3 Hh = normalize(uSunDir + V);
            float glint = pow(clamp(dot(N, Hh), 0.0, 1.0), 90.0);
            float flash = smoothstep(0.965, 1.0, rnd) * glint;
            total += uSunColor * flash * nearW * shadow * 2.6;
        }
    }

    // Blizzard height fog.
    float fogAmt = 1.0 - exp(-dist * uFogDensity * exp(-max(vWorld.y + 12.0, 0.0) * 0.018));
    fogAmt = clamp(fogAmt, 0.0, 0.90);
    float forward = pow(max(dot(-V, uSunDir), 0.0), 5.0);
    vec3 fogCol = mix(uFogColor, uSunColor * 0.42, forward * 0.55);
    total = mix(total, fogCol, fogAmt);

    if (uHdrOut < 0.5) {
        total = total / (total + 1.0);
        total = pow(total, vec3(1.0 / 2.2));
    }
    fragColor = vec4(total, 1.0);
}
