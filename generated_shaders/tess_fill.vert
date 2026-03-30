#version 450

// Simple vertex shader for tessellation executor's triangle fan passes.
// These passes upload only Vec2 position data (8 bytes stride).
layout(location = 0) in vec2 inPos;

layout(push_constant) uniform PushConstants {
    float viewportScaleX;
    float viewportScaleY;
    float maxResolveLevel;
    float _pad0;
    vec4 fillColor;
    vec4 shaderMatrixRow0;
    vec4 shaderMatrixRow1;
} pc;

layout(location = 0) out vec4 outColor;
layout(location = 1) out float outCoverage;

vec2 apply_shader(vec2 p) {
    return vec2(dot(pc.shaderMatrixRow0.xy, p) + pc.shaderMatrixRow0.z,
                dot(pc.shaderMatrixRow1.xy, p) + pc.shaderMatrixRow1.z);
}

void main() {
    vec2 dev = apply_shader(inPos);
    vec2 ndc = vec2(dev.x * pc.viewportScaleX - 1.0,
                    dev.y * pc.viewportScaleY - 1.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
    outColor = pc.fillColor;
    outCoverage = 1.0;
}
