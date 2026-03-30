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
    vec4 strokeTessArgs;
    uint probeShapeIndex;
    uint probePassIndex;
    uint probeVertexBase;
    uint probeVertexCount;
    uint probeInstanceBase;
    uint probeInstanceCount;
    uint probeRecordBase;
    uint probeFlags;
} pc;

struct ProbeRecord {
    uint valid;
    uint shapeIndex;
    uint passIndex;
    uint payloadFlags;
    uint vertexIndex;
    uint instanceIndex;
    uint reserved0;
    uint reserved1;
    vec4 glPosition;
    vec2 localCoord;
    vec2 deviceCoord;
    vec2 tangent;
    vec2 normal;
    float resolveLevel;
    float edgeID;
    float curveType;
    float strokeOutset;
    float miterExtent;
    float parametricT;
    float reserved2;
    float reserved3;
};

layout(set = 0, binding = 0, std430) buffer ProbeBuffer {
    ProbeRecord records[];
} probeBuf;

layout(location = 0) out vec4 outColor;
layout(location = 1) out float outCoverage;

const uint PAYLOAD_LOCAL = 1u << 0;
const uint PAYLOAD_DEVICE = 1u << 1;

void write_probe(vec4 position,
                 uint payloadFlags,
                 vec2 localCoord,
                 vec2 deviceCoord,
                 vec2 tangent,
                 vec2 normal,
                 float resolveLevel,
                 float edgeID,
                 float curveType,
                 float strokeOutset,
                 float miterExtent,
                 float parametricT) {
    if ((pc.probeFlags & 1u) == 0u) {
        return;
    }
    uint vertexIndex = uint(gl_VertexIndex);
    uint instanceIndex = uint(gl_InstanceIndex);
    if (vertexIndex < pc.probeVertexBase || instanceIndex < pc.probeInstanceBase) {
        return;
    }
    uint localVertex = vertexIndex - pc.probeVertexBase;
    uint localInstance = instanceIndex - pc.probeInstanceBase;
    if (localVertex >= pc.probeVertexCount || localInstance >= pc.probeInstanceCount) {
        return;
    }
    uint recordIndex = pc.probeRecordBase + localInstance * pc.probeVertexCount + localVertex;
    probeBuf.records[recordIndex].valid = 1u;
    probeBuf.records[recordIndex].shapeIndex = pc.probeShapeIndex;
    probeBuf.records[recordIndex].passIndex = pc.probePassIndex;
    probeBuf.records[recordIndex].payloadFlags = payloadFlags;
    probeBuf.records[recordIndex].vertexIndex = vertexIndex;
    probeBuf.records[recordIndex].instanceIndex = instanceIndex;
    probeBuf.records[recordIndex].glPosition = position;
    probeBuf.records[recordIndex].localCoord = localCoord;
    probeBuf.records[recordIndex].deviceCoord = deviceCoord;
    probeBuf.records[recordIndex].tangent = tangent;
    probeBuf.records[recordIndex].normal = normal;
    probeBuf.records[recordIndex].resolveLevel = resolveLevel;
    probeBuf.records[recordIndex].edgeID = edgeID;
    probeBuf.records[recordIndex].curveType = curveType;
    probeBuf.records[recordIndex].strokeOutset = strokeOutset;
    probeBuf.records[recordIndex].miterExtent = miterExtent;
    probeBuf.records[recordIndex].parametricT = parametricT;
}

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
    write_probe(gl_Position,
                PAYLOAD_LOCAL | PAYLOAD_DEVICE,
                localcoord,
                vertexpos,
                vec2(0.0),
                vec2(0.0),
                0.0,
                0.0,
                0.0,
                0.0,
                0.0,
                0.0);
}
