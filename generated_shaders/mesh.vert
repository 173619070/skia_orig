#version 450
layout(location = 0) in vec2 inPos;
layout(location = 1) in vec4 inColor;
layout(location = 2) in float inCoverage;
layout(location = 0) out vec4 outColor;
layout(location = 1) out float outCoverage;
void main() {
    gl_Position = vec4(inPos, 0.0, 1.0);
    outColor = inColor;
    outCoverage = inCoverage;
}
