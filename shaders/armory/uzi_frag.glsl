#version 330 core

// Scene 1 -- the MP5 material for the Armory of the Abyss.
//
// The five mesh parts keep their six PBR maps (base colour, tangent-space
// normal, metallic, height/parallax, AO, roughness). The lighting is the
// shaft's: a cold top key light (shadow-mapped), the tall central volumetric
// beam acting as an analytic line light, and one point light per scanner ring,
// so a weapon flares cyan-white as it separates inside a gate.

in vec3 vWorldPos;
in vec3 vNormal;
in vec4 vTangent;
in vec2 vUV;
in float vExplode;

out vec4 fragColor;

uniform sampler2D uBaseColor;   // sRGB8, hardware-linearised
uniform sampler2D uNormalMap;
uniform sampler2D uMetallicMap;
uniform sampler2D uHeightMap;
uniform sampler2D uAOMap;
uniform sampler2D uRoughnessMap;
uniform sampler2D uShadowMap;
uniform mat4 uLightVP;
uniform vec2 uShadowTexel;

uniform vec3 uEye;
uniform vec3 uKeyDir;       // unit vector from surface towards the key light
uniform vec3 uKeyColor;
uniform vec3 uBeamColor;    // central light column (cold blue-white)
uniform vec3 uRingColor;    // scanner rings
uniform float uRingY[5];
uniform vec3 uSkyAmb;
uniform vec3 uGroundAmb;
uniform vec3 uGlowAmb;
uniform float uParallax;
uniform float uTime;
uniform int uReflect;

const float kPi = 3.14159265;
const int kRings = 5;

// ------------------------------------------------------------------- BxDF
float D_GGX(float NoH, float a) {
    float a2 = a * a;
    float d = NoH * NoH * (a2 - 1.0) + 1.0;
    return a2 / (kPi * d * d + 1e-7);
}

float VisSmith(float NoV, float NoL, float a) {
    float a2 = a * a;
    float gv = NoL * sqrt(NoV * NoV * (1.0 - a2) + a2);
    float gl = NoV * sqrt(NoL * NoL * (1.0 - a2) + a2);
    return 0.5 / max(gv + gl, 1e-6);
}

vec3 F_Schlick(vec3 f0, float u) {
    return f0 + (1.0 - f0) * pow(1.0 - u, 5.0);
}

// Cook-Torrance direct lighting for one light. `rad` carries the light colour
// and its distance falloff.
vec3 BxDF(vec3 N, vec3 V, vec3 L, vec3 rad, vec3 diff, float rough, vec3 f0) {
    float NoL = max(dot(N, L), 0.0);
    if (NoL <= 0.0) return vec3(0.0);
    vec3 H = normalize(V + L);
    float NoV = max(dot(N, V), 1e-4);
    float NoH = max(dot(N, H), 0.0);
    float VoH = max(dot(V, H), 0.0);
    float a = max(rough * rough, 0.0016);
    vec3 F = F_Schlick(f0, VoH);
    // clamp the GGX lobe: at a distance the normal map is minified far below
    // its texel size and unclamped NDF peaks turn into crawling fireflies
    vec3 spec = min(vec3(D_GGX(NoH, a) * VisSmith(NoV, NoL, a)), vec3(1.6)) * F;
    vec3 kd = (1.0 - F) * diff / kPi;
    return (kd + spec) * rad * NoL;
}

vec3 PointLight(vec3 N, vec3 V, vec3 pos, vec3 colour, vec3 diff, float rough, vec3 f0) {
    vec3 d = pos - vWorldPos;
    float dist = length(d);
    vec3 L = d / max(dist, 1e-4);
    float atten = 1.0 / (1.0 + 0.16 * dist + 0.085 * dist * dist);
    return BxDF(N, V, L, colour * atten, diff, rough, f0);
}

float ShadowFactor(vec3 N) {
    vec4 lp = uLightVP * vec4(vWorldPos, 1.0);
    vec3 p = lp.xyz / lp.w * 0.5 + 0.5;
    if (p.x < 0.0 || p.x > 1.0 || p.y < 0.0 || p.y > 1.0 || p.z > 1.0) return 1.0;
    float ndl = clamp(dot(N, uKeyDir), 0.0, 1.0);
    float bias = max(0.0022 * (1.0 - ndl), 0.0007);
    float sum = 0.0;
    for (int y = -1; y <= 1; y++) {
        for (int x = -1; x <= 1; x++) {
            float d = texture(uShadowMap, p.xy + vec2(x, y) * uShadowTexel * 1.20).r;
            sum += (p.z - bias > d) ? 0.0 : 1.0;
        }
    }
    return sum / 9.0;
}

void main() {
    vec3 N = normalize(vNormal);
    vec3 T = normalize(vTangent.xyz - N * dot(N, vTangent.xyz));
    vec3 B = cross(N, T) * vTangent.w;
    vec3 V = normalize(uEye - vWorldPos);
    float NoV = max(dot(N, V), 1e-4);

    // ---- parallax: the height map displaces uv along the view ray, so the
    // receiver's stamped slots and the magazine ridges have real depth -------
    vec2 uv = vUV;
    if (uReflect == 0) {
        vec3 Vt = vec3(dot(V, T), dot(V, B), dot(V, N));
        float h = texture(uHeightMap, uv).r - 0.5;
        uv -= Vt.xy * (h * uParallax) / max(abs(Vt.z) + 0.7, 0.7);
    }

    // Very dark parkerised steel: lift the base so the surface detail reads.
    vec3 albedo = texture(uBaseColor, uv).rgb * 1.38 + vec3(0.007);
    float metal = clamp(texture(uMetallicMap, uv).r * 1.0, 0.0, 1.0);
    float rough = clamp(texture(uRoughnessMap, uv).r * 0.72 + 0.22, 0.28, 0.95);
    float camDist = length(uEye - vWorldPos);
    rough = mix(rough, 0.58, smoothstep(2.5, 9.0, camDist));
    float ao = clamp(texture(uAOMap, uv).r, 0.0, 1.0);

    vec3 nTex = texture(uNormalMap, uv).rgb * 2.0 - 1.0;
    nTex.xy *= mix(0.28, 0.70, NoV);
    N = normalize(T * nTex.x + B * nTex.y + N * nTex.z);
    NoV = max(dot(N, V), 1e-4);

    vec3 f0 = mix(vec3(0.045), albedo, metal);
    vec3 diff = albedo * (1.0 - metal);

    vec3 col = vec3(0.0);
    float shadow = ShadowFactor(N);

    // Cold top key light (shadow-mapped).
    col += BxDF(N, V, uKeyDir, uKeyColor * shadow, diff, rough, f0);

    // Central volumetric beam as a vertical line light: closest point on the
    // shaft axis, radial attenuation only.
    vec3 toBeam = vec3(-vWorldPos.x, 0.0, -vWorldPos.z);
    float beamD = length(toBeam);
    vec3 Lb = beamD > 1e-4 ? toBeam / beamD : vec3(0.0, 1.0, 0.0);
    float beamAtten = 1.0 / (1.0 + 0.30 * beamD + 0.075 * beamD * beamD);
    vec3 beamRad = uBeamColor * beamAtten * 2.2;
    col += BxDF(N, V, Lb, beamRad, diff, rough, f0);

    // One point light per horizontal scanner ring: weapons inside a gate are
    // bathed in cyan-white light.
    for (int i = 0; i < kRings; i++) {
        vec3 d = vec3(0.0, uRingY[i], 0.0) - vWorldPos;
        float dist = length(d);
        float atten = 1.0 / (1.0 + 0.12 * dist + 0.16 * dist * dist);
        vec3 rad = uRingColor * atten * 0.9;
        col += BxDF(N, V, d / max(dist, 1e-4), rad, diff, rough, f0);
    }

    // Warm sodium bounce from the gallery reveals and the basin film: a low
    // fill that rims the underside of separated parts and the magazine.
    vec3 Lw = normalize(vec3(0.05, -0.86, 0.16));
    col += BxDF(N, V, Lw, vec3(1.0, 0.46, 0.18) * 0.42, diff, rough, f0);

    // Ambient: cold shaft fill from above, darker floor bounce, plus a soft
    // wrap of the beam glow. Shadowed sides see less of the room.
    vec3 amb = mix(uGroundAmb, uSkyAmb, 0.5 + 0.5 * N.y) * ao
             * mix(0.50, 1.0, shadow);
    amb += uBeamColor * ao * 0.045 / (1.0 + 0.06 * beamD);
    col += diff * amb * 1.05;
    col += albedo * amb * metal * 1.3;

    // Cheap studio environment for the ambient specular: dark shaft with the
    // cold column at the horizon and a strip of ring light overhead.
    vec3 R = reflect(-V, N);
    float horizon = exp(-pow((R.y - 0.04) * 2.4, 2.0));
    float strip = exp(-pow((R.y - 0.74) * 4.5, 2.0));
    vec3 env = uSkyAmb * (0.35 + 0.65 * strip) + uBeamColor * horizon * 0.42
             + uGlowAmb * horizon * 0.16;
    col += env * F_Schlick(f0, NoV) * ao * 0.45;

    // A touch of grazing sheen keeps the parkerised edges readable against the
    // dark shaft.
    col += (uBeamColor * 0.55 + uGlowAmb * 0.45) * pow(1.0 - NoV, 4.0) * 0.08
         * (1.0 - rough);

    if (uReflect == 1) {
        // The planar pass writes straight into a colour target that the basin
        // reads back; keep it a little darker than the direct view.
        col *= 0.62;
    }
    fragColor = vec4(max(col, vec3(0.0)), 1.0);
}
