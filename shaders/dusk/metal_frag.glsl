#version 330 core

// Polished metal spheres for the dusk-ocean scene.
//
// The surface is treated as a near-perfect mirror. The reflected ray is traced
// against the scene at the pixel level:
//   * the analytic wave field of the sea (the same 16 components the sea pass
//     uses), solved by fixed-point iteration, so the spheres show real waves;
//   * the other spheres, by analytic ray-sphere intersection, shaded with their
//     own metal colour and traced one bounce further;
//   * the sky cubemap, which the scene renders from the same sky shader.
// A polished metal keeps almost all of its colour in the reflection. The sea
// and the ball's own body cut the light just above the waterline, which is what
// makes a drop read as wet where it meets the waves.

in vec3 vWorld;
in vec3 vNormal;
flat in vec3 vTint;
flat in int  vSelf;

uniform vec3  uEyePos;
uniform vec3  uSunDir;
uniform float uTime;
uniform float uHdrOut;
uniform samplerCube uSkyEnvTex;
uniform int   uSphereCount;
uniform vec4  uSpheres[32]; // xyz = centre, w = radius (0 = hidden)
uniform vec3  uSphereTint[32];

#define WAVE_COUNT 16
uniform vec2  uWaveDir[WAVE_COUNT];
uniform float uWaveK[WAVE_COUNT];
uniform float uWaveAmp[WAVE_COUNT];
uniform float uWaveOmega[WAVE_COUNT];
uniform float uWavePhase[WAVE_COUNT];

out vec4 fragColor;

// Same spectral field as sea_vert.glsl / sea_frag.glsl: height, no distance
// band limit because a reflection ray can strike the water anywhere.
float waveHeight(vec2 p, float t) {
    float h = 0.0;
    for (int i = 0; i < WAVE_COUNT; i++) {
        float phase = dot(p, uWaveDir[i]) * uWaveK[i] + t * uWaveOmega[i] + uWavePhase[i];
        float s = sin(phase);
        h += uWaveAmp[i] * (s + 0.20 * s * abs(s));
    }
    return h;
}

// Solve the reflected ray against the displaced water surface by bracketing
// and bisection. A plain fixed-point iteration oscillates on grazing rays
// (waves several metres tall against a near-horizontal ray), which stamped
// contour rings and dotted bands onto the lower half of every ball.
bool traceSea(vec3 ro, vec3 rd, float t, out vec3 hit, out vec3 n) {
    hit = vec3(0.0);
    n = vec3(0.0, 1.0, 0.0);
    if (rd.y > -1e-4) return false;
    // A ray that starts under the water sees no surface in front of it.
    if (ro.y < waveHeight(ro.xz, t)) return false;

    // f(tp) = ray height - water height. It is positive at the start and
    // negative once the ray has dropped below the surface. Start the bracket
    // at the mean-plane hit, so the interval stays short and the bisection
    // lands within centimetres; a far bracket left quantisation contours on
    // grazing reflections.
    float tLo = 0.0;
    float fLo = ro.y - waveHeight(ro.xz, t);
    if (fLo <= 0.0) return false;
    float tHi = -ro.y / rd.y * 1.10;
    if (tHi > 4000.0) tHi = 4000.0;
    vec3 pHi = ro + rd * tHi;
    float fHi = pHi.y - waveHeight(pHi.xz, t);
    for (int i = 0; i < 8 && fHi > 0.0; i++) {
        tHi *= 1.25;
        if (tHi > 6000.0) return false;
        pHi = ro + rd * tHi;
        fHi = pHi.y - waveHeight(pHi.xz, t);
    }
    if (fHi > 0.0) return false;
    float tp = tHi;
    for (int i = 0; i < 13; i++) {
        tp = 0.5 * (tLo + tHi);
        vec3 p = ro + rd * tp;
        float f = p.y - waveHeight(p.xz, t);
        if (f > 0.0) tLo = tp; else tHi = tp;
    }
    if (tp > 4000.0) return false;
    hit = ro + rd * tp;

    const float e = 0.45;
    float hx = waveHeight(hit.xz + vec2(e, 0.0), t) - waveHeight(hit.xz - vec2(e, 0.0), t);
    float hz = waveHeight(hit.xz + vec2(0.0, e), t) - waveHeight(hit.xz - vec2(0.0, e), t);
    n = normalize(vec3(-hx / (2.0 * e), 1.0, -hz / (2.0 * e)));
    return true;
}

// Water as the mirror sees it: body colour, a Fresnel-weighted sky reflection
// at the wave normal, and the sun's glint. The sky stays sharp here because
// this lookup is what fills the bottom half of a chrome ball, where the sea
// meets the sphere: blurring it turned every ball muddy.
vec3 shadeWater(vec3 p, vec3 n, vec3 rd) {
    vec3 V = -rd;
    vec3 L = normalize(uSunDir);
    float NoV = max(dot(n, V), 0.02);
    vec3 R = reflect(rd, n);
    R.y = max(R.y, 0.002);
    // The wave facets a ball mirrors are far smaller than the swell the trace
    // resolves, so the reflection is smeared: a wider mip and a flatter
    // Fresnel keep the lower half reading as water rather than craters.
    vec3 sky = textureLod(uSkyEnvTex, R, 2.4).rgb * vec3(0.80, 0.90, 1.00);
    float fres = 0.10 + 0.90 * pow(1.0 - NoV, 5.0);
    vec3 deep = vec3(0.040, 0.072, 0.120);
    vec3 col = mix(deep, sky, clamp(fres * 0.75 + 0.42, 0.0, 0.95));
    // Warm sky bounce so the troughs inside a reflected wave never go black.
    col += vec3(0.10, 0.085, 0.080) * (0.35 + 0.65 * max(dot(n, L), 0.0));
    vec3 H = normalize(L + V);
    float NoH = max(dot(n, H), 0.0);
    float spec = pow(NoH, 320.0) * 1.6 + pow(NoH, 48.0) * 0.35;
    col += vec3(1.0, 0.78, 0.58) * spec * clamp(L.y * 4.0, 0.0, 1.0);
    return col;
}

// Chrome: a high base reflectance that rises to a full mirror at grazing angles.
float metalFresnel(float NoV) {
    return 0.90 + 0.10 * pow(clamp(1.0 - NoV, 0.0, 1.0), 5.0);
}

// Nearest ball along the ray, skipping two indices (the ball we are shading and
// the one a second bounce just left).
bool traceSpheres(vec3 ro, vec3 rd, int skipA, int skipB,
                  out float bestT, out vec3 bestN, out int bestIdx) {
    bestT = 1e9;
    bestN = vec3(0.0, 1.0, 0.0);
    bestIdx = -1;
    for (int i = 0; i < 24; i++) {
        if (i >= uSphereCount || i == skipA || i == skipB) continue;
        vec4 s = uSpheres[i];
        if (s.w <= 0.0) continue;
        vec3 oc = ro - s.xyz;
        float b = dot(oc, rd);
        float c = dot(oc, oc) - s.w * s.w;
        // A ray that starts inside this ball cannot strike it from outside.
        // Without this, a big ball close to a neighbour shows a bright disc
        // in the sky where no ball is.
        if (c < 0.0) continue;
        float disc = b * b - c;
        if (disc < 0.0) continue;
        float th = sqrt(disc);
        float tt = -b - th;
        if (tt < 1e-3) tt = -b + th;
        if (tt < 1e-3 || tt >= bestT) continue;
        bestT = tt;
        bestN = normalize(ro + rd * tt - s.xyz);
        bestIdx = i;
    }
    return bestIdx >= 0;
}

// One mirror reflection: the nearest of sky, another ball or the sea. A ball
// hit is shaded as metal and traced one bounce further, so the balls carry
// each other, the waves and the sky inside their own reflection.
vec3 traceScene(vec3 ro, vec3 rd, float t, int skip) {
    float ts;
    vec3 ns;
    int idx;
    bool hitBall = traceSpheres(ro, rd, skip, -1, ts, ns, idx);

    vec3 sp, sn;
    bool hitSea = traceSea(ro, rd, t, sp, sn);
    float tSea = hitSea ? length(sp - ro) : 1e9;

    if (hitBall && ts < tSea) {
        vec3 R = reflect(rd, ns);
        if (R.y < 0.002) R.y = 0.002;
        vec3 tint = uSphereTint[idx];
        float NoV = clamp(dot(-rd, ns), 0.0, 1.0);

        vec3 o2 = ro + rd * ts + ns * 0.02;
        float ts2;
        vec3 ns2;
        int idx2;
        bool hitBall2 = traceSpheres(o2, R, skip, idx, ts2, ns2, idx2);

        vec3 sp2, sn2;
        bool hitSea2 = traceSea(o2, R, t, sp2, sn2);
        float tSea2 = hitSea2 ? length(sp2 - o2) : 1e9;

        vec3 back;
        if (hitBall2 && ts2 < tSea2) {
            vec3 R2 = reflect(R, ns2);
            if (R2.y < 0.002) R2.y = 0.002;
            back = uSphereTint[idx2]
                 * metalFresnel(clamp(dot(-R, ns2), 0.0, 1.0))
                 * (textureLod(uSkyEnvTex, R2, 0.4).rgb + vec3(0.07, 0.055, 0.065));
        } else if (hitSea2) {
            back = shadeWater(sp2, sn2, R);
        } else {
            back = textureLod(uSkyEnvTex, R, 0.0).rgb;
        }

        // No painted highlight: the sun is already in the sky cubemap that the
        // mirror samples, so adding one would put a second sun on the ball.
        return back * tint * metalFresnel(NoV);
    }
    if (hitSea) return shadeWater(sp, sn, rd);
    return textureLod(uSkyEnvTex, rd, 0.0).rgb;
}

void main() {
    vec3 N = normalize(vNormal);
    vec3 V = normalize(uEyePos - vWorld);
    vec3 L = normalize(uSunDir);

    // A polished ball is not optically perfect: gentle large-scale waviness in
    // the skin breaks the reflection into slightly different patches, so the
    // sphere reads as real polished metal instead of a ray-traced diagram.
    vec3 bump = vec3(sin(vWorld.y * 2.7 + vWorld.z * 1.9),
                     sin(vWorld.z * 2.3 + vWorld.x * 2.1),
                     sin(vWorld.x * 2.9 + vWorld.y * 1.7));
    N = normalize(N + bump * 0.006);

    vec3 R = reflect(-V, N);
    vec3 refl = traceScene(vWorld + N * 0.05, R, uTime, vSelf);

    float NoV = clamp(dot(N, V), 0.0, 1.0);
    vec3 col = refl * vTint * metalFresnel(NoV) * 1.20;
    col += vTint * 0.012; // faint ambient floor so the silhouette never goes black
    // Cool sky rim: the thin bright edge a mirror ball picks up at grazing angle.
    col += textureLod(uSkyEnvTex, R, 1.6).rgb * vec3(0.42, 0.50, 0.66)
         * pow(1.0 - NoV, 4.0) * 0.40;
    // Polished steel picks up more of the bright low sky than the dark zenith:
    // a soft overall lift keeps the spheres from reading as black balls.
    col *= 1.18;

    // No painted sun highlight here either. A mirror shows the sun only where
    // the reflected ray meets it, which the cubemap lookup above already does.
    // A separate 42x lobe clipped to white and bloomed into a glowing orb that
    // read as a sun falling through the sky.

    // Wet contact: the sea and the ball's own underside cut the light just
    // above the waterline, so the drop sits in the water instead of on it.
    float gap = max(vWorld.y - waveHeight(vWorld.xz, uTime), 0.0);
    col *= mix(0.50, 1.0, smoothstep(0.0, 1.2, gap));

    col = min(col, vec3(30.0));

    if (uHdrOut > 0.5) {
        fragColor = vec4(max(col, vec3(0.0)), 1.0);
        return;
    }
    col = col / (col + vec3(1.0));
    fragColor = vec4(pow(max(col, vec3(0.0)), vec3(1.0 / 2.2)), 1.0);
}
