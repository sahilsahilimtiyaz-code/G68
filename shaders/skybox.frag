#version 450

layout(location = 0) in vec3 inWorldDir;

layout(std140, set = 0, binding = 0) uniform FrameUBO {
    mat4 viewProj;
    mat4 preTransform;
    mat4 lightViewProj;
    vec4 cameraPos;             // xyz = pos, w = time
    vec4 sunDir;                // xyz = normalized dir toward sun, w = intensity
    vec4 sunColor;              // rgb = sun color, a = ambient strength
    vec4 shCoeffs[4];           // 0: skyColor, 1: groundColor, 2: horizonColor, 3: fogColor
    vec4 shadowParams;          // x = invShadowRes, y = bias, z = normalBias, w = outputSrgbEncode
    vec4 muzzleLightPosRadius;  // xyz = world pos, w = radius
    vec4 muzzleLightColorInt;   // rgb = color, w = intensity
    mat4 viewmodelViewProj;
    mat4 invViewProj;
} frame;

layout(location = 0) out vec4 outColor;

vec3 ACESFilm(vec3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

void main() {
    vec3 V = normalize(inWorldDir);
    vec3 sunDir = normalize(frame.sunDir.xyz);
    float up = V.y;
    float mu = max(dot(V, sunDir), 0.0);

    // Dusk/overcast tactical sky gradient
    vec3 zenithCol = vec3(0.09, 0.16, 0.30);
    vec3 midSkyCol = vec3(0.24, 0.35, 0.50);
    vec3 horizonCool = vec3(0.42, 0.48, 0.56);
    vec3 horizonWarm = vec3(0.76, 0.54, 0.38);
    vec3 groundCol = vec3(0.11, 0.12, 0.14);

    float upperFactor = clamp(up, 0.0, 1.0);
    vec3 sky = mix(horizonCool, midSkyCol, smoothstep(0.0, 0.28, upperFactor));
    sky = mix(sky, zenithCol, smoothstep(0.20, 0.85, upperFactor));

    // Warm horizon Mie scatter toward the sun
    float horizonBand = exp(-abs(up) * 7.5);
    sky += horizonWarm * pow(mu, 3.0) * horizonBand * 0.75;

    // Subtle procedural high-altitude overcast cloud wisps
    if (up > 0.02) {
        vec2 cloudUv = V.xz / (up + 0.18) * 1.4;
        float n1 = sin(cloudUv.x * 2.1 + 0.7) * cos(cloudUv.y * 1.7 - 0.4);
        float n2 = sin(cloudUv.x * 4.7 - cloudUv.y * 3.1) * 0.5;
        float wisp = clamp((n1 + n2) * 0.35 + 0.42, 0.0, 1.0) * smoothstep(0.02, 0.25, up);
        vec3 cloudCol = mix(vec3(0.45, 0.50, 0.58), vec3(0.95, 0.78, 0.62), pow(mu, 4.0));
        sky = mix(sky, cloudCol, wisp * 0.28);
    }

    // Ground hemisphere blend below horizon
    if (up < 0.0) {
        sky = mix(horizonCool * 0.75, groundCol, smoothstep(0.0, -0.35, up));
    }

    // Crisp sun disc + soft solar corona
    float corona = pow(mu, 18.0) * 0.55 + pow(mu, 96.0) * 1.25;
    float sunDisc = smoothstep(0.99935, 0.99975, dot(V, sunDir)) * 12.0;
    vec3 sunTint = frame.sunColor.rgb * vec3(1.15, 0.96, 0.80);
    sky += sunTint * (corona + sunDisc);

    vec3 color = ACESFilm(sky);
    if (frame.shadowParams.w > 0.5) {
        color = pow(color, vec3(1.0 / 2.2));
    }
    outColor = vec4(color, 1.0);
}
