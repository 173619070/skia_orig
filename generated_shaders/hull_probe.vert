#version 450

layout(location = 1) in vec4 inP01;
layout(location = 2) in vec4 inP23;
layout(location = 3) in float inCurveType;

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

const float CUBIC_CURVE_TYPE = 0.0;
const float CONIC_CURVE_TYPE = 1.0;
const float TRIANGULAR_CONIC_CURVE_TYPE = 2.0;

const uint PAYLOAD_LOCAL = 1u << 0;
const uint PAYLOAD_DEVICE = 1u << 1;
const uint PAYLOAD_CURVE_TYPE = 1u << 4;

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

float cross_length_2d(vec2 a, vec2 b) {
    return a.x * b.y - a.y * b.x;
}

vec2 apply_shader(vec2 p) {
    return vec2(dot(pc.shaderMatrixRow0.xy, p) + pc.shaderMatrixRow0.z,
                dot(pc.shaderMatrixRow1.xy, p) + pc.shaderMatrixRow1.z);
}

bool is_conic_curve() {
    return inCurveType != CUBIC_CURVE_TYPE;
}

bool is_non_triangular_conic_curve() {
    return inCurveType == CONIC_CURVE_TYPE;
}

void main() {
    vec2 p0 = inP01.xy;
    vec2 p1 = inP01.zw;
    vec2 p2 = inP23.xy;
    vec2 p3 = inP23.zw;

    if (is_conic_curve()) {
        float w = p3.x;
        p3 = p2;
        if (is_non_triangular_conic_curve()) {
            vec2 p1w = p1 * w;
            float T = 0.51;
            vec2 c1 = mix(p0, p1w, T);
            vec2 c2 = mix(p2, p1w, T);
            float iw = 1.0 / mix(1.0, w, T);
            p2 = c2 * iw;
            p1 = c1 * iw;
        }
    }

    vec2 v1 = p1 - p0;
    vec2 v2 = p2 - p0;
    vec2 v3 = p3 - p0;

    if (sign(cross_length_2d(v2, v1)) == sign(cross_length_2d(v2, v3))) {
        vec2 tmp = p2;
        if (sign(cross_length_2d(v1, v2)) != sign(cross_length_2d(v1, v3))) {
            p2 = p1;
            p1 = tmp;
        } else {
            p2 = p3;
            p3 = tmp;
        }
    }

    int vertexidx = gl_VertexIndex;
    vertexidx ^= (vertexidx >> 1);

    float vertexdir = 0.0;
    float netdir = 0.0;
    vec2 prev;
    vec2 next;
    float dir;
    vec2 localcoord = p0;
    vec2 nextcoord = p1;

    for (int i = 0; i < 4; ++i) {
        vec2 pi = (i == 0) ? p0 : (i == 1) ? p1 : (i == 2) ? p2 : p3;
        vec2 pim1 = (i == 0) ? p3 : (i == 1) ? p0 : (i == 2) ? p1 : p2;
        vec2 pip1 = (i == 0) ? p1 : (i == 1) ? p2 : (i == 2) ? p3 : p0;
        prev = pi - pim1;
        next = pip1 - pi;
        dir = sign(cross_length_2d(prev, next));
        if (vertexidx == i) {
            vertexdir = dir;
            localcoord = pi;
            nextcoord = pip1;
        }
        netdir += dir;
    }

    if (vertexdir != sign(netdir)) {
        localcoord = nextcoord;
    }

    vec2 vertexpos = apply_shader(localcoord);
    vec2 ndc = vec2(vertexpos.x * pc.viewportScaleX - 1.0,
                    vertexpos.y * pc.viewportScaleY - 1.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
    outColor = pc.fillColor;
    outCoverage = 1.0;
    write_probe(gl_Position,
                PAYLOAD_LOCAL | PAYLOAD_DEVICE | PAYLOAD_CURVE_TYPE,
                localcoord,
                vertexpos,
                vec2(0.0),
                vec2(0.0),
                0.0,
                0.0,
                inCurveType,
                0.0,
                0.0,
                0.0);
}
