#version 450

layout(location = 0) in vec2 inUv;
layout(location = 1) in vec4 inColor;
layout(location = 2) flat in float inMode;
layout(location = 3) in vec3 inWorldPos;

layout(std140, set = 0, binding = 0) uniform FrameUBO {
    mat4 viewProj;
    mat4 preTransform;
    mat4 lightViewProj;
    vec4 cameraPos;
    vec4 sunDir;
    vec4 sunColor;
    vec4 shCoeffs[4];
    vec4 shadowParams;
    vec4 muzzleLightPosRadius;
    vec4 muzzleLightColorInt;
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
    vec2 p = inUv * 2.0 - 1.0;
    float r = length(p);
    if (r > 1.0) {
        discard;
    }

    if (inMode > 0.5) {
        // Bullet-hole crater: deep chipped core + pale concrete dust collar + subtle scorch halo
        float ang = atan(p.y, p.x);
        float jag = 0.08 * sin(ang * 5.0) + 0.05 * cos(ang * 9.0 + 1.2);
        float jr = r + jag;

        float core = 1.0 - smoothstep(0.18, 0.38, jr);
        float chipRing = smoothstep(0.24, 0.42, jr) * (1.0 - smoothstep(0.46, 0.72, jr));
        float scorch = (1.0 - smoothstep(0.38, 0.96, r)) * 0.42;

        float alpha = clamp(max(core * 0.96, max(chipRing * 0.72, scorch)), 0.0, 1.0) * inColor.a;
        vec3 dustCol = vec3(0.24, 0.23, 0.21);
        vec3 scorchCol = vec3(0.055, 0.052, 0.050);
        vec3 coreCol = vec3(0.008, 0.008, 0.010);
        vec3 col = mix(scorchCol, dustCol, chipRing);
        col = mix(col, coreCol, core);
        if (frame.shadowParams.w > 0.5) {
            col = pow(col, vec3(1.0 / 2.2));
        }
        outColor = vec4(col, alpha);
    } else {
        // Soft alpha-feathered gunsmoke wisp: warm lit by muzzle flash + ambient sky/sun (never dark soot)
        float angle = atan(p.y, p.x);
        float wisp = 0.78 + 0.14 * sin(angle * 3.0 + inWorldPos.x * 7.0)
                          + 0.08 * cos(angle * 5.0 - inWorldPos.z * 9.0);
        float radial = clamp(1.0 - r / max(wisp, 0.25), 0.0, 1.0);
        float feather = radial * radial * (3.0 - 2.0 * radial);

        // Soft ambient + directional sunlight scatter across smoke puff
        vec3 skyAmb = mix(frame.shCoeffs[1].rgb, frame.shCoeffs[0].rgb, 0.65) * 0.95;
        vec3 sunLit = frame.sunColor.rgb * 0.55;
        vec3 smokeLit = inColor.rgb * (skyAmb + sunLit);

        // Warm golden-orange forward scatter from active muzzle flash
        if (frame.muzzleLightColorInt.w > 0.001) {
            float mDist = length(frame.muzzleLightPosRadius.xyz - inWorldPos);
            float mAtt = 1.0 / (1.0 + mDist * mDist * 6.0);
            smokeLit += frame.muzzleLightColorInt.rgb * (frame.muzzleLightColorInt.w * mAtt * 0.42);
        }

        vec3 col = ACESFilm(smokeLit);
        if (frame.shadowParams.w > 0.5) {
            col = pow(col, vec3(1.0 / 2.2));
        }
        outColor = vec4(col, inColor.a * feather);
    }
}
