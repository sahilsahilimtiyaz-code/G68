#version 450

layout(location = 0) in vec3 inPos;

struct InstanceData {
    mat4 model;
    uvec4 materialAndFlags;
};

layout(std430, set = 0, binding = 1) readonly buffer InstanceBuffer {
    InstanceData instances[];
} instanceBuf;

layout(push_constant) uniform ShadowPush {
    mat4 lightViewProj;
} pc;

void main() {
    mat4 model = instanceBuf.instances[gl_InstanceIndex].model;
    gl_Position = pc.lightViewProj * model * vec4(inPos, 1.0);
}
