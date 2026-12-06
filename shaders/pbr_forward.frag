#version 450

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in vec3 inWorldNormal;
layout(location = 2) in vec2 inUv0;
layout(location = 3) in vec4 inWorldTangent;
layout(location = 4) in vec4 inShadowCoord;
layout(location = 5) in vec2 inUv1;
layout(location = 6) flat in uint inFlags; // bit 0 = useLightmap, bit 1 = isViewmodel
layout(location = 7) in vec3 inObjPos;
layout(location = 8) in vec3 inObjNormal;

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
layout(set = 0, binding = 3) uniform samplerCube envCubemap;

layout(std140, set = 1, binding = 0) uniform MaterialUBO {
    vec4 baseColorFactor;
    vec4 mrEmissive;      // x = metallic, y = roughness, z = emissiveStrength, w = alphaCutoff
    vec4 emissiveFactor;  // rgb = emissive tint, w = occlusionStrength
    vec4 detailParams;    // x = surfaceClass (0=world,1=gunmetal,2=polymer,3=glove/fabric,4=reticle,5=brass), y = detailStrength, z = edgeWear, w = grainScale
} material;

layout(set = 1, binding = 1) uniform sampler2D albedoMap;
layout(set = 1, binding = 2) uniform sampler2D normalMap;
layout(set = 1, binding = 3) uniform sampler2D mrMap;
layout(set = 1, binding = 4) uniform sampler2D occlusionMap;
layout(set = 1, binding = 5) uniform sampler2D emissiveMap;
layout(set = 1, binding = 6) uniform sampler2D lightmapTex;

layout(location = 0) out vec4 outColor;

const float PI = 3.14159265359;
const float MAX_ENV_LOD = 4.0;

// Fast register-resident 2D value noise for mobile TBDR micro-grain (zero extra texture fetches)
float hash21(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

float valueNoise2D(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

// Tri-planar micro-grain height & gradient for gunmetal, brushed steel, stippled polymer, and tactical fabric
void sampleTriplanarMicroGrain(vec3 pos, vec3 objN, float scale, float surfaceClass,
                               out float outGrain, out vec2 outGrad) {
    vec3 w = pow(abs(objN), vec3(4.0));
    w /= max(w.x + w.y + w.z, 1e-4);

    // Anisotropic stretch along barrel axis (Z) for brushed steel/gunmetal
    vec3 sp = pos * scale;
    vec2 uvX = sp.zy;
    vec2 uvY = sp.xz;
    vec2 uvZ = sp.xy;
    if (surfaceClass > 0.5 && surfaceClass < 1.5) {
        // Fine bead-blast + subtle longitudinal brushed grain along Z
        uvX.x *= 0.32;
        uvY.y *= 0.32;
    }

    float nX = valueNoise2D(uvX);
    float nY = valueNoise2D(uvY);
    float nZ = valueNoise2D(uvZ);
    float fine = nX * w.x + nY * w.y + nZ * w.z;

    // Second macro breakup octave for realistic matte anodized variation
    float mX = valueNoise2D(uvX * 0.18 + 11.7);
    float mY = valueNoise2D(uvY * 0.18 + 23.4);
    float mZ = valueNoise2D(uvZ * 0.18 + 37.1);
    float macro = mX * w.x + mY * w.y + mZ * w.z;

    float eps = 0.65;
    float gx = (valueNoise2D(uvX + vec2(eps, 0.0)) - nX) * w.x +
               (valueNoise2D(uvY + vec2(eps, 0.0)) - nY) * w.y +
               (valueNoise2D(uvZ + vec2(eps, 0.0)) - nZ) * w.z;
    float gy = (valueNoise2D(uvX + vec2(0.0, eps)) - nX) * w.x +
               (valueNoise2D(uvY + vec2(0.0, eps)) - nY) * w.y +
               (valueNoise2D(uvZ + vec2(0.0, eps)) - nZ) * w.z;

    if (surfaceClass > 2.5 && surfaceClass < 3.5) {
        // Woven tactical ripstop/leather cross-hatch for gloved hands & sleeves
        float weave = sin(uvX.x * 3.14159) * sin(uvX.y * 3.14159) * w.x +
                      sin(uvY.x * 3.14159) * sin(uvY.y * 3.14159) * w.y +
                      sin(uvZ.x * 3.14159) * sin(uvZ.y * 3.14159) * w.z;
        fine = mix(fine, weave * 0.5 + 0.5, 0.45);
    }

    outGrain = mix(fine, macro, 0.38);
    outGrad = vec2(gx, gy);
}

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

// Physically-based Lazarov/Karis analytical GGX split-sum BRDF LUT (no milky constant offset)
vec2 EnvBRDFApprox(float roughness, float NdotV) {
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4( 1.0,  0.0425,  1.040, -0.040);
    vec4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NdotV)) * r.x + r.y;
    return vec2(-1.04, 1.04) * a004 + r.zw;
}

// 5-tap rotated tent PCF with slope-scaled bias & smooth shadow-frustum edge fade
float SampleShadowPCF(vec4 shadowCoord, float NdotL) {
    vec3 proj = shadowCoord.xyz / max(shadowCoord.w, 1e-5);
    proj.xy = proj.xy * 0.5 + 0.5;
    if (proj.x <= 0.0 || proj.x >= 1.0 || proj.y <= 0.0 || proj.y >= 1.0 || proj.z <= 0.0 || proj.z >= 1.0) {
        return 1.0;
    }

    float edgeDist = max(abs(proj.x - 0.5), abs(proj.y - 0.5)) * 2.0;
    float frustumFade = smoothstep(0.90, 1.0, edgeDist);

    float texel = frame.shadowParams.x;
    float slopeBias = mix(frame.shadowParams.y * 0.5, frame.shadowParams.y * 1.8, clamp(1.0 - NdotL, 0.0, 1.0));
    float refDepth = clamp(proj.z - slopeBias, 0.0, 1.0);

    float sum = texture(shadowMap, vec3(proj.xy, refDepth)) * 0.28;
    sum += texture(shadowMap, vec3(proj.xy + vec2(-0.85, -0.35) * texel, refDepth)) * 0.18;
    sum += texture(shadowMap, vec3(proj.xy + vec2( 0.85,  0.35) * texel, refDepth)) * 0.18;
    sum += texture(shadowMap, vec3(proj.xy + vec2(-0.35,  0.85) * texel, refDepth)) * 0.18;
    sum += texture(shadowMap, vec3(proj.xy + vec2( 0.35, -0.85) * texel, refDepth)) * 0.18;
    return mix(sum, 1.0, frustumFade);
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
    float surfaceClass = material.detailParams.x;

    // Surface class 4: Unlit glowing holographic red-dot reticle (immune to shadows/fog)
    if (surfaceClass > 3.5 && surfaceClass < 4.5) {
        vec3 reticleCol = material.emissiveFactor.rgb * material.mrEmissive.z;
        vec3 mapped = ACESFilm(reticleCol);
        if (frame.shadowParams.w > 0.5) {
            mapped = pow(mapped, vec3(1.0 / 2.2));
        }
        outColor = vec4(mapped, 1.0);
        return;
    }

    vec4 albedoTex = texture(albedoMap, inUv0);
    vec4 baseColor = albedoTex * material.baseColorFactor;
    if (baseColor.a < material.mrEmissive.w) {
        discard;
    }

    // glTF 2.0 spec: G = roughness, B = metallic
    vec4 mrSample = texture(mrMap, inUv0);
    float metallic = clamp(mrSample.b * material.mrEmissive.x, 0.0, 1.0);
    float roughness = clamp(mrSample.g * material.mrEmissive.y, 0.045, 1.0);
    float ao = mix(1.0, texture(occlusionMap, inUv0).r, material.emissiveFactor.w);

    vec3 geomN = normalize(inWorldNormal);
    vec3 N = geomN;
    vec3 T = inWorldTangent.xyz;
    vec3 B = vec3(0.0, 1.0, 0.0);
    if (dot(T, T) > 1e-4) {
        T = normalize(T - dot(T, geomN) * geomN);
        B = cross(geomN, T) * inWorldTangent.w;
        vec3 nSample = texture(normalMap, inUv0).xyz * 2.0 - 1.0;
        N = normalize(T * nSample.x + B * nSample.y + geomN * nSample.z);
    } else {
        vec3 upRef = (abs(geomN.y) < 0.99) ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
        T = normalize(cross(upRef, geomN));
        B = cross(geomN, T);
    }

    bool useLightmap = (inFlags & 1u) != 0u;
    bool isViewmodel = (inFlags & 2u) != 0u;

    // Procedural tri-planar micro-grain detail normal, roughness breakup & edge wear for weapons/hands
    float detailStrength = material.detailParams.y;
    if (detailStrength > 0.01 && surfaceClass > 0.5) {
        float grain = 0.5;
        vec2 grad = vec2(0.0);
        float gScale = max(material.detailParams.w, 16.0);
        sampleTriplanarMicroGrain(inObjPos, normalize(inObjNormal), gScale, surfaceClass, grain, grad);

        // Micro-normal perturbation breaks up flat polygons so receivers never look like wet oil
        float bumpAmp = (surfaceClass < 1.5) ? 0.16 : ((surfaceClass < 2.5) ? 0.24 : 0.30);
        N = normalize(N + (T * grad.x + B * grad.y) * (bumpAmp * detailStrength));

        // Roughness & subtle albedo micro-variation
        float grainDelta = (grain - 0.5);
        if (surfaceClass < 1.5) {
            // Matte anodized aluminum / parkerized gunmetal: keep roughness in realistic 0.38..0.64 band
            roughness = clamp(roughness + grainDelta * 0.18 * detailStrength, 0.32, 0.68);
            baseColor.rgb *= (1.0 + grainDelta * 0.14 * detailStrength);

            // Screen-space curvature edge wear: subtle brushed steel catchlights on receiver bevels & rails
            float edgeWearAmt = material.detailParams.z;
            if (edgeWearAmt > 0.01) {
                float curv = clamp(length(fwidth(geomN)) * 2.6, 0.0, 1.0);
                float wearMask = smoothstep(0.16, 0.72, curv) * edgeWearAmt * (0.65 + 0.35 * grain);
                baseColor.rgb = mix(baseColor.rgb, vec3(0.48, 0.50, 0.54), wearMask * 0.45);
                roughness = mix(roughness, 0.24, wearMask * 0.55);
                metallic = mix(metallic, 0.95, wearMask * 0.5);
            }
        } else if (surfaceClass < 2.5) {
            // Matte stippled tactical polymer
            roughness = clamp(roughness + grainDelta * 0.16 * detailStrength, 0.56, 0.86);
            baseColor.rgb *= (1.0 + grainDelta * 0.10 * detailStrength);
        } else if (surfaceClass < 3.5) {
            // Tactical gloved hand leather & ripstop fabric
            roughness = clamp(roughness + grainDelta * 0.14 * detailStrength, 0.68, 0.92);
            baseColor.rgb *= (1.0 + grainDelta * 0.12 * detailStrength);
        } else if (surfaceClass > 4.5) {
            // Brushed brass casing
            roughness = clamp(roughness + grainDelta * 0.10 * detailStrength, 0.16, 0.36);
        }
    }

    vec3 V = normalize(frame.cameraPos.xyz - inWorldPos);
    vec3 L = normalize(frame.sunDir.xyz);
    vec3 F0 = mix(vec3(0.04), baseColor.rgb, metallic);
    float NdotV = max(dot(N, V), 0.001);
    float NdotL = max(dot(N, L), 0.0);

    // Directional sunlight + 5-tap PCF shadow
    float shadow = SampleShadowPCF(inShadowCoord, NdotL);
    if (isViewmodel) {
        // Soften world shadow transitions on 1P weapon so it darkens smoothly under cover without jagged stripes
        shadow = mix(0.48, 1.0, shadow);
    }
    vec3 sunRadiance = frame.sunColor.rgb * frame.sunDir.w;
    vec3 Lo = EvaluateBRDF(N, V, L, sunRadiance, baseColor.rgb, metallic, roughness, F0) * shadow;

    // Tuned muzzle flash point light: windowed inverse-square falloff (punchy on weapon + nearby walls, no blowout)
    if (frame.muzzleLightColorInt.w > 0.001) {
        vec3 toLight = frame.muzzleLightPosRadius.xyz - inWorldPos;
        float dist = length(toLight);
        float radius = max(frame.muzzleLightPosRadius.w, 0.01);
        if (dist < radius) {
            float ratio = dist / radius;
            float win = clamp(1.0 - ratio * ratio * ratio * ratio, 0.0, 1.0);
            float att = (win * win) / (1.0 + dist * dist * 2.4);
            vec3 pL = toLight / max(dist, 0.001);
            vec3 pRad = frame.muzzleLightColorInt.rgb * (frame.muzzleLightColorInt.w * att);
            Lo += EvaluateBRDF(N, V, pL, pRad, baseColor.rgb, metallic, roughness, F0);
        }
    }

    // World architectural contact darkening (grounded wall bases & subtle concrete crevices)
    if (!isViewmodel) {
        float verticality = 1.0 - abs(geomN.y);
        float baseContact = mix(0.66, 1.0, smoothstep(0.0, 0.95, max(inWorldPos.y, 0.0)));
        ao *= mix(1.0, baseContact, verticality * 0.85);
        // Subtle lower-wall urban grime tint near street level
        float grimeMask = verticality * (1.0 - smoothstep(0.0, 1.2, max(inWorldPos.y, 0.0))) * 0.16;
        baseColor.rgb = mix(baseColor.rgb, baseColor.rgb * vec3(0.68, 0.66, 0.62), grimeMask);
    }

    // Indirect diffuse irradiance: linear baked lightmap (world) or 3-band hemisphere SH (viewmodel/dynamic)
    vec3 envDiffuse;
    if (useLightmap) {
        vec4 lm = texture(lightmapTex, inUv1);
        envDiffuse = lm.rgb * 1.10;
        ao *= lm.a;
    } else {
        float hemi = N.y * 0.5 + 0.5;
        vec3 skyCol = frame.shCoeffs[0].rgb;
        vec3 groundCol = frame.shCoeffs[1].rgb;
        vec3 horizonCol = frame.shCoeffs[2].rgb;
        envDiffuse = (mix(groundCol, skyCol, hemi) + horizonCol * (1.0 - abs(N.y)) * 0.30) * frame.sunColor.a;
    }

    // True prefiltered cubemap IBL + Karis split-sum BRDF LUT (accurate gunmetal sky/ground reflections)
    vec3 F_diff = FresnelSchlick(NdotV, F0);
    vec3 kD_amb = (vec3(1.0) - F_diff) * (1.0 - metallic);
    vec3 R = reflect(-V, N);
    float mipLod = roughness * MAX_ENV_LOD;
    vec3 prefilteredEnv = textureLod(envCubemap, R, mipLod).rgb;
    vec2 envBrdf = EnvBRDFApprox(roughness, NdotV);

    // Specular micro-occlusion for dark cavities
    float specOcc = clamp(pow(NdotV + ao, exp2(-16.0 * roughness - 1.0)) - 1.0 + ao, 0.0, 1.0);
    vec3 envSpec = prefilteredEnv * (F0 * envBrdf.x + envBrdf.y) * specOcc;

    vec3 ambient = kD_amb * baseColor.rgb * envDiffuse * ao + envSpec;

    // Clean subtle weapon rim-light & fabric cloth sheen so the rifle and gloved hands separate cleanly from walls
    if (isViewmodel) {
        float fresnelRim = pow(clamp(1.0 - NdotV, 0.0, 1.0), 3.4);
        float skyFacing = smoothstep(-0.25, 0.65, N.y);
        if (surfaceClass > 2.5 && surfaceClass < 3.5) {
            // Soft grazing fabric sheen on tactical gloves/sleeves
            ambient += baseColor.rgb * frame.shCoeffs[0].rgb * fresnelRim * 0.35;
        } else {
            // Crisp cool sky rim highlight on anodized gunmetal & optic housing
            vec3 rimCol = mix(frame.shCoeffs[2].rgb, frame.shCoeffs[0].rgb, skyFacing);
            ambient += rimCol * fresnelRim * mix(0.14, 0.30, metallic) * (0.55 + 0.45 * shadow);
        }
    }

    vec3 emissiveTex = texture(emissiveMap, inUv0).rgb;
    vec3 emissive = emissiveTex * material.emissiveFactor.rgb * material.mrEmissive.z;

    vec3 color = ambient + Lo + emissive;

    // Atmospheric aerial perspective fog (height-layered + warm sun Mie in-scattering, world only)
    if (!isViewmodel) {
        vec3 toFrag = inWorldPos - frame.cameraPos.xyz;
        float dist = length(toFrag);
        vec3 viewDir = toFrag / max(dist, 1e-4);
        float heightDensity = exp(-max(inWorldPos.y, 0.0) * 0.055);
        float fogDist = max(dist - 8.0, 0.0);
        float fogFactor = (1.0 - exp(-fogDist * (0.0085 + 0.0055 * heightDensity)));
        float sunScatter = pow(max(dot(viewDir, L), 0.0), 5.0);
        vec3 fogColor = mix(frame.shCoeffs[3].rgb, frame.sunColor.rgb * vec3(0.88, 0.72, 0.56), sunScatter * 0.42);
        color = mix(color, fogColor, clamp(fogFactor, 0.0, 0.68));
    }

    color = ACESFilm(color);
    if (frame.shadowParams.w > 0.5) {
        color = pow(color, vec3(1.0 / 2.2));
    }
    outColor = vec4(color, 1.0);
}
