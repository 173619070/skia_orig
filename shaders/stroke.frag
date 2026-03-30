#version 450

layout(push_constant) uniform PushConstants {
    float viewportScaleX;
    float viewportScaleY;
    float maxResolveLevel;
    float _pad0;
    vec4 fillColor;
    vec4 shaderMatrixRow0;
    vec4 shaderMatrixRow1;
    vec4 strokeTessArgs;
} pc;

layout(location = 0) out vec4 outColor;

void main() {
    outColor = pc.fillColor;
}
