#version 450

layout(push_constant) uniform ResolvePush {
    mat4 preTransform;
    vec4 params; // x = encodeSrgb
} pc;

layout(location = 0) out vec2 outUv;

const vec2 POS[3] = vec2[](
    vec2(-1.0, -1.0),
    vec2( 3.0, -1.0),
    vec2(-1.0,  3.0)
);

const vec2 UV[3] = vec2[](
    vec2(0.0, 0.0),
    vec2(2.0, 0.0),
    vec2(0.0, 2.0)
);

void main() {
    outUv = UV[gl_VertexIndex];
    gl_Position = pc.preTransform * vec4(POS[gl_VertexIndex], 0.0, 1.0);
}
