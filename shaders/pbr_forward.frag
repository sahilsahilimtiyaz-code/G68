#version 450

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in vec3 inWorldNormal;
layout(location = 2) in vec2 inUv0;
layout(location = 3) in vec4 inWorldTangent;
layout(location = 4) in vec4 inShadowCoord;
layout(location = 5) in vec2 inUv1;
layout(location = 6) flat in uint inUseLightmap;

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

layout(set = 0, binding = 2) uniform sampler2DShadow shadowMap;

layout(std140, set = 1, binding = 0) uniform MaterialUBO {
    vec4 baseColorFactor;
    vec4 mrEmissive;      // x = metallic, y = roughness, z = emissiveStrength, w = alphaCutoff
    vec4 emissiveFactor;  // rgb = emissive tint, w = occlusionStrength
} material;

layout(set = 1, binding = 1) uniform sampler2D albedoMap;
layout(set = 1, binding = 2) uniform sampler2D normalMap;
layout(set = 1, binding = 3) uniform sampler2D mrMap;
layout(set = 1, binding = 4) uniform sampler2D occlusionMap;
layout(set = 1, binding = 5) uniform sampler2D emissiveMap;
layout(set = 1, binding = 6) uniform sampler2D lightmapTex;

layout(location = 0) out vec4 outColor;

const float PI = 3.14159265359;

float DistributionGGX(vec3 N, vec3 H, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float NdotH = max(dot(N, H), 0.0);
    float NdotH2 = NdotH * NdotH;
    float denom = (NdotH2 * (a2 - 1.0) + 1.0);
    return a2 / max(PI * denom * denom, 1e-6);
}

float GeometrySchlickGGX(float NdotV, float roughness) {
    float r = roughness + 1.0;
    float k = (r * r) / 8.0;
    return NdotV / max(NdotV * (1.0 - k) + k, 1e-5);
}

float GeometrySmith(vec3 N, vec3 V, vec3 L, float roughness) {
    return GeometrySchlickGGX(max(dot(N, V), 0.0), roughness) *
           GeometrySchlickGGX(max(dot(N, L), 0.0), roughness);
}

vec3 FresnelSchlick(float cosTheta, vec3 F0) {
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

float SampleShadowPCF(vec4 shadowCoord) {
    vec3 proj = shadowCoord.xyz / max(shadowCoord.w, 1e-5);
    proj.xy = proj.xy * 0.5 + 0.5;
    if (proj.x < 0.0 || proj.x > 1.0 || proj.y < 0.0 || proj.y > 1.0 || proj.z < 0.0 || proj.z > 1.0) {
        return 1.0;
    }
    float texel = frame.shadowParams.x;
    float refDepth = proj.z - frame.shadowParams.y;
    float sum = 0.0;
    sum += texture(shadowMap, vec3(proj.xy + vec2(-0.5, -0.5) * texel, refDepth));
    sum += texture(shadowMap, vec3(proj.xy + vec2( 0.5, -0.5) * texel, refDepth));
    sum += texture(shadowMap, vec3(proj.xy + vec2(-0.5,  0.5) * texel, refDepth));
    sum += texture(shadowMap, vec3(proj.xy + vec2( 0.5,  0.5) * texel, refDepth));
    return sum * 0.25;
}

vec3 ACESFilm(vec3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

vec3 EvaluateBRDF(vec3 N, vec3 V, vec3 L, vec3 radiance, vec3 baseColor, float metallic, float roughness, vec3 F0) {
    vec3 H = normalize(V + L);
    float NDF = DistributionGGX(N, H, roughness);
    float G = GeometrySmith(N, V, L, roughness);
    vec3 F = FresnelSchlick(max(dot(H, V), 0.0), F0);

    vec3 kS = F;
    vec3 kD = (vec3(1.0) - kS) * (1.0 - metallic);
    float NdotL = max(dot(N, L), 0.0);
    float NdotV = max(dot(N, V), 0.001);
    vec3 spec = (NDF * G * F) / max(4.0 * NdotV * NdotL, 0.001);
    return (kD * baseColor / PI + spec) * radiance * NdotL;
}

void main() {
    vec4 albedoTex = texture(albedoMap, inUv0);
    vec4 baseColor = albedoTex * material.baseColorFactor;
    if (baseColor.a < material.mrEmissive.w) {
        discard;
    }

    vec4 mrSample = texture(mrMap, inUv0);
    float metallic = clamp(mrSample.b * material.mrEmissive.x, 0.0, 1.0);
    float roughness = clamp(mrSample.g * material.mrEmissive.y, 0.045, 1.0);
    float ao = mix(1.0, texture(occlusionMap, inUv0).r, material.emissiveFactor.w);

    vec3 N = normalize(inWorldNormal);
    vec3 T = inWorldTangent.xyz;
    if (dot(T, T) > 1e-4) {
        T = normalize(T - dot(T, N) * N);
        vec3 B = cross(N, T) * inWorldTangent.w;
        vec3 nSample = texture(normalMap, inUv0).xyz * 2.0 - 1.0;
        N = normalize(T * nSample.x + B * nSample.y + N * nSample.z);
    }

    vec3 V = normalize(frame.cameraPos.xyz - inWorldPos);
    vec3 L = normalize(frame.sunDir.xyz);
    vec3 F0 = mix(vec3(0.04), baseColor.rgb, metallic);
    float NdotV = max(dot(N, V), 0.001);

    // Directional sunlight + 2x2 PCF shadow
    float shadow = SampleShadowPCF(inShadowCoord);
    vec3 sunRadiance = frame.sunColor.rgb * frame.sunDir.w;
    vec3 Lo = EvaluateBRDF(N, V, L, sunRadiance, baseColor.rgb, metallic, roughness, F0) * shadow;

    // Muzzle flash point light (briefly illuminates 1P weapon + nearby walls on shot)
    if (frame.muzzleLightColorInt.w > 0.001) {
        vec3 toLight = frame.muzzleLightPosRadius.xyz - inWorldPos;
        float dist = length(toLight);
        float radius = max(frame.muzzleLightPosRadius.w, 0.01);
        if (dist < radius) {
            float att = clamp(1.0 - dist / radius, 0.0, 1.0);
            att = att * att;
            vec3 pL = toLight / max(dist, 0.001);
            vec3 pRad = frame.muzzleLightColorInt.rgb * (frame.muzzleLightColorInt.w * att);
            Lo += EvaluateBRDF(N, V, pL, pRad, baseColor.rgb, metallic, roughness, F0);
        }
    }

    // Ambient indirect lighting: baked lightmap (static map) or SH/hemisphere probe (dynamic/viewmodel)
    vec3 envDiffuse;
    if (inUseLightmap != 0u) {
        vec4 lm = texture(lightmapTex, inUv1);
        envDiffuse = lm.rgb * 1.15;
        ao *= lm.a;
    } else {
        float hemi = N.y * 0.5 + 0.5;
        vec3 skyCol = frame.shCoeffs[0].rgb;
        vec3 groundCol = frame.shCoeffs[1].rgb;
        vec3 horizonCol = frame.shCoeffs[2].rgb;
        envDiffuse = (mix(groundCol, skyCol, hemi) + horizonCol * (1.0 - abs(N.y)) * 0.25) * frame.sunColor.a;
    }

    vec3 kD_amb = (vec3(1.0) - FresnelSchlick(NdotV, F0)) * (1.0 - metallic);
    vec3 R = reflect(-V, N);
    // Roughness-aware Fresnel + fast analytical sky/ground/sun IBL reflection for gunmetal & metals
    vec3 F_ibl = F0 + (max(vec3(1.0 - roughness), F0) - F0) * pow(clamp(1.0 - NdotV, 0.0, 1.0), 5.0);

    vec3 skyZenith = vec3(0.11, 0.19, 0.35);
    vec3 skyMid = vec3(0.30, 0.42, 0.58);
    vec3 skyHorizon = vec3(0.56, 0.52, 0.50);
    vec3 reflGround = vec3(0.10, 0.11, 0.13);

    float sharpness = mix(8.0, 0.75, roughness * roughness);
    float ryBlur = clamp(R.y * mix(1.0, 0.45, roughness), -1.0, 1.0);
    vec3 envSky = mix(skyHorizon, skyMid, smoothstep(0.0, 0.35, max(ryBlur, 0.0)));
    envSky = mix(envSky, skyZenith, smoothstep(0.25, 0.90, max(ryBlur, 0.0)));
    vec3 envRefl = (ryBlur >= 0.0)
        ? envSky
        : mix(skyHorizon * 0.65, reflGround, smoothstep(0.0, -0.40, ryBlur));

    // Crisp sun specular lobe + secondary cool fill lobe so dark gunmetal rails/receivers catch edges
    float rDotSun = max(dot(R, L), 0.0);
    float sunSpecExp = mix(160.0, 6.0, roughness * roughness);
    vec3 sunRefl = frame.sunColor.rgb * pow(rDotSun, sunSpecExp) * mix(1.6, 0.25, roughness);
    vec3 coolFillDir = normalize(vec3(-L.x, 0.55, -L.z));
    float fillSpec = pow(max(dot(R, coolFillDir), 0.0), sharpness * 1.5) * mix(0.65, 0.15, roughness);
    vec3 prefilteredEnv = envRefl * mix(1.25, 0.55, roughness) + sunRefl + vec3(0.42, 0.58, 0.84) * fillSpec;

    // Split-sum BRDF LUT approximation (Karis / Lazarov)
    vec2 envBrdf = vec2(mix(1.0, 0.45, roughness), mix(0.04, 0.18, 1.0 - roughness));
    vec3 envSpec = prefilteredEnv * (F_ibl * envBrdf.x + envBrdf.y);

    vec3 ambient = (kD_amb * baseColor.rgb * envDiffuse + envSpec) * ao;
    vec3 emissiveTex = texture(emissiveMap, inUv0).rgb;
    vec3 emissive = emissiveTex * material.emissiveFactor.rgb * material.mrEmissive.z;

    vec3 color = ambient + Lo + emissive;

    // Tactical distance haze
    float dist = length(frame.cameraPos.xyz - inWorldPos);
    float fogFactor = 1.0 - exp(-max(dist - 14.0, 0.0) * 0.008);
    color = mix(color, frame.shCoeffs[3].rgb, clamp(fogFactor, 0.0, 0.55));

    color = ACESFilm(color);
    if (frame.shadowParams.w > 0.5) {
        color = pow(color, vec3(1.0 / 2.2));
    }
    outColor = vec4(color, 1.0);
}
