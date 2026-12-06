#version 450

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec4 inColor;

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

void main() {
    gl_Position = frame.preTransform * (frame.viewProj * vec4(inPos, 1.0));
    outColor = inColor;
}
