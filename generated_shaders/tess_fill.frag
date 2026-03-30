#version 450

layout(location = 0) in vec4 inColor;
layout(location = 1) in float inCoverage;

layout(location = 0) out vec4 outFragColor;

void main() {
    float coverage = clamp(inCoverage, 0.0, 1.0);
    outFragColor = vec4(inColor.rgb, inColor.a * coverage);
}
