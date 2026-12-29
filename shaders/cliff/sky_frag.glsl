#version 330 core

in vec2 vNdc;
out vec4 fragColor;

uniform mat4 uInvViewProj;
uniform vec3 uEyePos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform float uTime;
uniform float uHdrOut;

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

float fbm(vec2 p) {
    float n = 0.0;
    float a = 0.5;
    mat2 rot = mat2(0.80, -0.60, 0.60, 0.80);
    for (int i = 0; i < 5; i++) {
        n += a * vnoise(p);
        p = rot * p * 2.03 + 17.3;
        a *= 0.5;
    }
    return n;
}

vec3 Aces(vec3 x) {
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

void main() {
    vec4 farP = uInvViewProj * vec4(vNdc, 1.0, 1.0);
    vec3 dir = normalize(farP.xyz / farP.w - uEyePos);
    float h = max(dir.y, 0.0);

    // Heavy overcast snow sky: dark steel-blue zenith, pale cold horizon.
    vec3 zenith = vec3(0.040, 0.068, 0.130);
    vec3 horizon = vec3(0.36, 0.45, 0.57);
    vec3 sky = mix(horizon, zenith, pow(h, 0.48));

    // Low winter sun glowing through the cloud deck.
    float sd = max(dot(dir, uSunDir), 0.0);
    vec3 sun = uSunColor;
    sky += sun * (pow(sd, 1400.0) * 16.0 + pow(sd, 38.0) * 0.85 + pow(sd, 5.0) * 0.16);
    // Warm band of light on the sun side of the horizon.
    float lowSun = pow(sd, 2.5) * exp(-h * 4.0);
    sky += sun * lowSun * 0.10 * vec3(1.0, 0.72, 0.48);

    // Broken cloud deck projected on a high plane, drifting with the wind.
    if (dir.y > 0.015) {
        vec2 cp = dir.xz / (dir.y + 0.16) * 1.55;
        cp += vec2(uTime * 0.012, uTime * 0.004);
        float n = fbm(cp);
        float detail = fbm(cp * 2.8 + 9.7);
        float cover = smoothstep(0.32, 0.78, n * 0.72 + detail * 0.38);
        float thick = smoothstep(0.42, 0.90, n);
        vec3 cloudLit = vec3(0.45, 0.50, 0.59) + uSunColor * (pow(sd, 5.0) * 0.38 + 0.07);
        vec3 cloudDark = vec3(0.090, 0.120, 0.170);
        vec3 cloud = mix(cloudLit, cloudDark, thick * 0.78);
        // Thin backlit rims near the sun.
        cloud += uSunColor * pow(sd, 9.0) * (1.0 - thick) * 0.60;
        float horizonFade = smoothstep(0.015, 0.20, dir.y);
        sky = mix(sky, cloud, cover * horizonFade * 0.88);
    }

    // Snow haze sits low against the mountains.
    float haze = exp(-h * 11.0);
    sky = mix(sky, vec3(0.36, 0.44, 0.55) + sun * pow(sd, 3.0) * 0.26, haze * 0.45);
    if (dir.y < 0.0) {
        sky = mix(vec3(0.34, 0.41, 0.50), vec3(0.22, 0.26, 0.32), clamp(-dir.y * 3.0, 0.0, 1.0));
    }

    vec3 col = sky;
    if (uHdrOut < 0.5) {
        col = Aces(col * 0.75);
        col = pow(col, vec3(1.0 / 2.2));
    }
    fragColor = vec4(col, 1.0);
}
