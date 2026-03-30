#version 450

// This probe shader handles both:
// 1. simple triangle/fan passes, where location 0 is a position
// 2. middle-out patch triangle passes, where location 0 is resolveLevel/idx
layout(location = 0) in vec2 inPos;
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

const float PRECISION = 4.0;
const float MAX_FIXED_RESOLVE_LEVEL = 5.0;
const float MAX_FIXED_SEGMENTS = 32.0;

const uint PAYLOAD_LOCAL = 1u << 0;
const uint PAYLOAD_DEVICE = 1u << 1;
const uint PAYLOAD_RESOLVE_LEVEL = 1u << 2;
const uint PAYLOAD_CURVE_TYPE = 1u << 4;
const uint PAYLOAD_PARAMETRIC_T = 1u << 9;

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

float wangs_formula_max_fdiff_p2(vec2 p0, vec2 p1, vec2 p2, vec2 p3, mat2 matrix2x2) {
    vec2 d0 = matrix2x2 * (fma(vec2(-2.0), p1, p2) + p0);
    vec2 d1 = matrix2x2 * (fma(vec2(-2.0), p2, p3) + p1);
    return max(dot(d0, d0), dot(d1, d1));
}

float wangs_formula_cubic_log2(float prec, vec2 p0, vec2 p1, vec2 p2, vec2 p3, mat2 matrix2x2) {
    float m = wangs_formula_max_fdiff_p2(p0, p1, p2, p3, matrix2x2);
    return ceil(log2(max(0.5625 * prec * prec * m, 1.0)) * 0.25);
}

float wangs_formula_conic_p2(float prec, vec2 p0, vec2 p1, vec2 p2, float w) {
    vec2 c = (min(min(p0, p1), p2) + max(max(p0, p1), p2)) * 0.5;
    p0 -= c;
    p1 -= c;
    p2 -= c;

    float m = sqrt(max(max(dot(p0, p0), dot(p1, p1)), dot(p2, p2)));
    vec2 dp = fma(vec2(-2.0 * w), p1, p0) + p2;
    float dw = abs(fma(-2.0, w, 2.0));
    float rp_minus_1 = max(0.0, fma(m, prec, -1.0));
    float numer = length(dp) * prec + rp_minus_1 * dw;
    float denom = max(4.0 * min(w, 1.0), 1e-5);
    return numer / denom;
}

float wangs_formula_conic_log2(float prec, vec2 p0, vec2 p1, vec2 p2, float w) {
    float n2 = wangs_formula_conic_p2(prec, p0, p1, p2, w);
    return ceil(log2(max(n2, 1.0)) * 0.5);
}

float ldexp_portable(float x, float p) {
    return x * exp2(p);
}

vec2 apply_shader(vec2 p) {
    return vec2(dot(pc.shaderMatrixRow0.xy, p) + pc.shaderMatrixRow0.z,
                dot(pc.shaderMatrixRow1.xy, p) + pc.shaderMatrixRow1.z);
}

void main() {
    vec2 localcoord = inPos;
    vec2 dev = apply_shader(localcoord);
    float probeResolveLevel = 0.0;
    float probeCurveType = 0.0;
    float parametricT = 0.0;
    uint payloadFlags = PAYLOAD_LOCAL | PAYLOAD_DEVICE;

    if ((pc.probeFlags & 2u) != 0u) {
        float resolveLevel = inPos.x;
        float idxInResolveLevel = inPos.y;
        probeResolveLevel = resolveLevel;

        probeCurveType = inCurveType;
        bool isConic = probeCurveType > 0.5;
        bool isTriangularConic = probeCurveType > 1.5;

        vec2 q0 = inP01.xy;
        vec2 q1 = inP01.zw;
        vec2 q2 = inP23.xy;
        vec2 q3 = inP23.zw;

        vec2 p0 = apply_shader(q0);
        vec2 p1 = apply_shader(q1);
        vec2 p2 = apply_shader(q2);
        vec2 p3 = q3;
        if (!isConic) {
            p3 = apply_shader(q3);
        }

        mat2 wangsMatrix = mat2(1.0, 0.0,
                                0.0, 1.0);

        if (isTriangularConic) {
            localcoord = (resolveLevel != 0.0) ? q1 : ((idxInResolveLevel != 0.0) ? q2 : q0);
            dev = apply_shader(localcoord);
        } else {
            float w = -1.0;
            float maxResolveLevel = 0.0;
            if (isConic) {
                w = q3.x;
                maxResolveLevel = wangs_formula_conic_log2(PRECISION, p0, p1, p2, w);
                p1 *= w;
                p3 = p2;
            } else {
                maxResolveLevel = wangs_formula_cubic_log2(PRECISION, p0, p1, p2, p3, wangsMatrix);
            }

            if (resolveLevel > maxResolveLevel) {
                idxInResolveLevel = floor(ldexp_portable(idxInResolveLevel,
                                                         maxResolveLevel - resolveLevel));
                resolveLevel = maxResolveLevel;
            }
            probeResolveLevel = resolveLevel;

            float fixedVertexID = floor(0.5 + ldexp_portable(idxInResolveLevel,
                                                             MAX_FIXED_RESOLVE_LEVEL - resolveLevel));
            if (fixedVertexID > 0.0 && fixedVertexID < MAX_FIXED_SEGMENTS) {
                parametricT = fixedVertexID * (1.0 / MAX_FIXED_SEGMENTS);
                vec2 qab = mix(q0, q1, parametricT);
                vec2 qbc = mix(q1, q2, parametricT);
                vec2 qcd = mix(q2, isConic ? q2 : q3, parametricT);
                vec2 qabc = mix(qab, qbc, parametricT);
                vec2 qbcd = mix(qbc, qcd, parametricT);
                vec2 qabcd = mix(qabc, qbcd, parametricT);

                if (isConic) {
                    float u = mix(1.0, w, parametricT);
                    float v = w + 1.0 - u;
                    float uv = mix(u, v, parametricT);
                    localcoord = qabc / uv;
                } else {
                    localcoord = qabcd;
                }
            } else {
                localcoord = (fixedVertexID == 0.0) ? q0 : (isConic ? q2 : q3);
            }
            dev = apply_shader(localcoord);
        }

        payloadFlags |= PAYLOAD_RESOLVE_LEVEL | PAYLOAD_CURVE_TYPE | PAYLOAD_PARAMETRIC_T;
    }

    vec2 ndc = vec2(dev.x * pc.viewportScaleX - 1.0,
                    dev.y * pc.viewportScaleY - 1.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
    outColor = pc.fillColor;
    outCoverage = 1.0;
    write_probe(gl_Position,
                payloadFlags,
                localcoord,
                dev,
                vec2(0.0),
                vec2(0.0),
                probeResolveLevel,
                0.0,
                probeCurveType,
                0.0,
                0.0,
                parametricT);
}
