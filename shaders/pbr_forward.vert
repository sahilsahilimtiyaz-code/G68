#version 450

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv0;
layout(location = 3) in vec4 inTangent;
layout(location = 4) in vec2 inUv1;

struct InstanceData {
    mat4 model;
    uvec4 materialAndFlags; // x = materialIndex, y = useLightmap (0/1), z = isViewmodel (0/1)
};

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

layout(std430, set = 0, binding = 1) readonly buffer InstanceBuffer {
    InstanceData instances[];
} instanceBuf;

layout(location = 0) out vec3 outWorldPos;
layout(location = 1) out vec3 outWorldNormal;
layout(location = 2) out vec2 outUv0;
layout(location = 3) out vec4 outWorldTangent;
layout(location = 4) out vec4 outShadowCoord;
layout(location = 5) out vec2 outUv1;
layout(location = 6) flat out uint outFlags; // bit 0 = useLightmap, bit 1 = isViewmodel
layout(location = 7) out vec3 outObjPos;
layout(location = 8) out vec3 outObjNormal;

void main() {
    InstanceData inst = instanceBuf.instances[gl_InstanceIndex];
    mat4 model = inst.model;
    vec4 worldPos = model * vec4(inPos, 1.0);
    mat3 normalMat = transpose(inverse(mat3(model)));

    vec3 N = normalize(normalMat * inNormal);
    vec3 T = normalize(normalMat * inTangent.xyz);

    // Metric-consistent object-space position for seam-free tri-planar weapon micro-grain
    float sx = length(model[0].xyz);
    float sy = length(model[1].xyz);
    float sz = length(model[2].xyz);
    outObjPos = inPos * vec3(sx, sy, sz);
    outObjNormal = normalize(inNormal);

    outWorldPos = worldPos.xyz;
    outWorldNormal = N;
    outUv0 = inUv0;
    outWorldTangent = vec4(T, inTangent.w);

    // Receiver normal-offset bias scaled by surface slope relative to sun direction
    vec3 sunL = normalize(frame.sunDir.xyz);
    float slopeScale = clamp(1.0 - max(dot(N, sunL), 0.0), 0.0, 1.0);
    float nBias = frame.shadowParams.z * (0.45 + 1.15 * slopeScale);
    outShadowCoord = frame.lightViewProj * vec4(worldPos.xyz + N * nBias, 1.0);

    outUv1 = inUv1;
    uint isVm = (inst.materialAndFlags.z != 0u) ? 2u : 0u;
    uint useLm = (inst.materialAndFlags.y != 0u) ? 1u : 0u;
    outFlags = useLm | isVm;

    mat4 activeViewProj = (inst.materialAndFlags.z != 0u) ? frame.viewmodelViewProj : frame.viewProj;
    gl_Position = frame.preTransform * (activeViewProj * worldPos);
}
