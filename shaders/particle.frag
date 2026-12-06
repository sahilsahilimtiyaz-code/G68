#version 450

layout(location = 0) in vec2 inUv;
layout(location = 1) in vec4 inColor;
layout(location = 2) flat in float inMode;

layout(location = 0) out vec4 outColor;

void main() {
    vec2 p = inUv * 2.0 - 1.0;
    float r = length(p);
    if (r > 1.0) {
        discard;
    }

    if (inMode > 0.5) {
        // Dark bullet-hole crater with scorched outer halo
        float core = 1.0 - smoothstep(0.18, 0.42, r);
        float rim = (1.0 - smoothstep(0.35, 0.92, r)) * 0.52;
        float alpha = max(core * 0.95, rim) * inColor.a;
        vec3 col = mix(vec3(0.14, 0.13, 0.12), vec3(0.02, 0.02, 0.025), core);
        outColor = vec4(col, alpha);
    } else {
        // Soft billowing gunsmoke puff
        float angle = atan(p.y, p.x);
        float wisp = 0.85 + 0.15 * sin(angle * 3.0 + inUv.x * 6.0);
        float falloff = pow(clamp(1.0 - r / wisp, 0.0, 1.0), 1.85);
        outColor = vec4(inColor.rgb, inColor.a * falloff);
    }
}
