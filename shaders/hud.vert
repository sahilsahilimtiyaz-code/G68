#version 450

layout(location = 0) in vec2 inPosPx;
layout(location = 1) in vec2 inUv;
layout(location = 2) in vec4 inColor;

layout(push_constant) uniform HudPush {
    mat4 preTransform;
    vec4 screenSize; // x = width, y = height, z = useTexture, w = unused
} pc;

layout(location = 0) out vec2 outUv;
layout(location = 1) out vec4 outColor;

void main() {
    // Explicit orthographic projection mapping [0..screenSize.x] x [0..screenSize.y] to Vulkan NDC
    mat4 ortho = mat4(
        vec4(2.0 / pc.screenSize.x, 0.0, 0.0, 0.0),
        vec4(0.0, 2.0 / pc.screenSize.y, 0.0, 0.0),
        vec4(0.0, 0.0, 1.0, 0.0),
        vec4(-1.0, -1.0, 0.0, 1.0)
    );
    vec4 clipPos = ortho * vec4(inPosPx, 0.0, 1.0);
    gl_Position = pc.preTransform * clipPos;
    outUv = inUv;
    outColor = inColor;
}
