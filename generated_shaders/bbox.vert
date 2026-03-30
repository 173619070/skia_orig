#version 450

layout(location = 1) in vec4 inMatrix2d;
layout(location = 2) in vec2 inTranslate;
layout(location = 3) in vec4 inPathBounds;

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

void main() {
    vec2 unitCoord = vec2(float(gl_VertexIndex & 1), float(gl_VertexIndex >> 1));

    mat2 M = mat2(inMatrix2d.xy, inMatrix2d.zw);
    mat2 invM = inverse(M);
    vec2 bloat = (abs(invM[0]) + abs(invM[1])) * 0.25;

    vec2 localcoord = mix(inPathBounds.xy - bloat, inPathBounds.zw + bloat, unitCoord);
    vec2 vertexpos = M * localcoord + inTranslate;

    vec2 ndc = vec2(vertexpos.x * pc.viewportScaleX - 1.0,
                    vertexpos.y * pc.viewportScaleY - 1.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
    outColor = pc.fillColor;
    outCoverage = 1.0;
}
