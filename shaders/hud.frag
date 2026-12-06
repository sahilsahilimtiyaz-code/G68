#version 450

layout(location = 0) in vec2 inUv;
layout(location = 1) in vec4 inColor;

layout(set = 0, binding = 0) uniform sampler2D fontAtlas;

layout(location = 0) out vec4 outColor;

void main() {
    // UV < 0 signals solid untextured quad
    float alpha = (inUv.x < 0.0) ? 1.0 : texture(fontAtlas, inUv).r;
    outColor = vec4(inColor.rgb, inColor.a * alpha);
}
