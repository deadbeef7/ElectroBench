#version 330 core

// ElectroBench scene 4 — sky fill.
//
// The expensive storm sky (ray-marched cloud deck, ranges, haze) is rendered
// once per frame into a display-sized texture by sky_frag.glsl. Every
// supersampled scene pixel then reads that texture and adds what needs full
// resolution: the sun disc, softened by the cloud transmittance stored in the
// texture's alpha.

in vec2 vNdc;
out vec4 fragColor;

uniform sampler2D uSkyTex;
uniform mat4 uInvViewProj;
uniform vec3 uEyePos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform float uSunVis;
uniform float uHdrOut;

const float PI = 3.14159265359;

vec3 Aces(vec3 x) {
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

void main() {
    vec2 uv = vNdc * 0.5 + 0.5;
    vec4 sky = texture(uSkyTex, uv);

    vec4 farP = uInvViewProj * vec4(vNdc, 1.0, 1.0);
    vec3 dir = normalize(farP.xyz / farP.w - uEyePos);
    float sd = dot(dir, uSunDir);

    // The sun is 0.53 degrees across; its limb is slightly darker than its
    // centre (limb darkening), and the deck decides how much of it shows.
    float cosr = cos(0.265 * PI / 180.0);
    float disc = smoothstep(cosr - 0.00025, cosr + 0.00008, sd);
    float limb = 0.72 + 0.28 * smoothstep(cosr, cosr + 0.0002, sd);
    float vis = uSunVis * sky.a * sky.a;
    vec3 col = sky.rgb + uSunColor * (disc * limb * 16.0 * vis);

    // A tight aureole right around the disc, the first of the glare.
    col += uSunColor * pow(max(sd, 0.0), 900.0) * 0.45 * vis;

    if (uHdrOut < 0.5) {
        col = Aces(col * 0.75);
        col = pow(col, vec3(1.0 / 2.2));
    }
    fragColor = vec4(col, 1.0);
}
