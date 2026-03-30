#version 450

layout(location = 0) in float inEdgeID;
layout(location = 1) in vec4 inP01;
layout(location = 2) in vec4 inP23;
layout(location = 3) in vec2 inArgs;
layout(location = 4) in float inCurveType;

layout(push_constant) uniform PushConstants {
    float viewportScaleX;
    float viewportScaleY;
    float maxResolveLevel;
    float _pad0;
    vec4 fillColor;
    vec4 shaderMatrixRow0;
    vec4 shaderMatrixRow1;
    vec4 strokeTessArgs; // [numRadialSegmentsPerRadian, joinType, strokeRadius, flags]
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

const uint PAYLOAD_LOCAL = 1u << 0;
const uint PAYLOAD_DEVICE = 1u << 1;
const uint PAYLOAD_RESOLVE_LEVEL = 1u << 2;
const uint PAYLOAD_EDGE_ID = 1u << 3;
const uint PAYLOAD_CURVE_TYPE = 1u << 4;
const uint PAYLOAD_TANGENT = 1u << 5;
const uint PAYLOAD_NORMAL = 1u << 6;
const uint PAYLOAD_STROKE_OUTSET = 1u << 7;
const uint PAYLOAD_MITER_EXTENT = 1u << 8;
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

const float PI = 3.141592653589793238;
const float PRECISION = 4.0;
const float MAX_EDGES_WITH_VERTEX_ID = 16383.0;
const float MAX_EDGES_WITHOUT_VERTEX_ID = 1024.0;
const float CUBIC_CURVE_TYPE = 0.0;
const float CONIC_CURVE_TYPE = 1.0;
const float TRIANGULAR_CONIC_CURVE_TYPE = 2.0;

vec2 robust_normalize_diff(vec2 a, vec2 b) {
    vec2 diff = a - b;
    if (diff == vec2(0.0)) {
        return vec2(0.0);
    }
    float invMag = 1.0 / max(abs(diff.x), abs(diff.y));
    return normalize(invMag * diff);
}

float cosine_between_unit_vectors(vec2 a, vec2 b) {
    return clamp(dot(a, b), -1.0, 1.0);
}

float miter_extent(float cosTheta, float miterLimit) {
    float x = fma(cosTheta, 0.5, 0.5);
    return (x * miterLimit * miterLimit >= 1.0) ? inversesqrt(x) : sqrt(x);
}

float unchecked_mix(float a, float b, float t) {
    return fma(b - a, t, a);
}

vec2 unchecked_mix(vec2 a, vec2 b, float t) {
    return fma(b - a, vec2(t), a);
}

float wangs_formula_max_fdiff_p2(vec2 p0, vec2 p1, vec2 p2, vec2 p3, mat2 m) {
    vec2 d0 = m * (fma(vec2(-2.0), p1, p2) + p0);
    vec2 d1 = m * (fma(vec2(-2.0), p2, p3) + p1);
    return max(dot(d0, d0), dot(d1, d1));
}

float wangs_formula_cubic_segments(vec2 p0, vec2 p1, vec2 p2, vec2 p3, mat2 m) {
    float maxDiff = wangs_formula_max_fdiff_p2(p0, p1, p2, p3, m);
    float resolveLevel = ceil(log2(max(0.5625 * PRECISION * PRECISION * maxDiff, 1.0)) * 0.25);
    return clamp(exp2(resolveLevel), 1.0, exp2(pc.maxResolveLevel));
}

float wangs_formula_conic_p2(vec2 p0, vec2 p1, vec2 p2, float w) {
    vec2 c = (min(min(p0, p1), p2) + max(max(p0, p1), p2)) * 0.5;
    p0 -= c;
    p1 -= c;
    p2 -= c;

    float m = sqrt(max(max(dot(p0, p0), dot(p1, p1)), dot(p2, p2)));
    vec2 dp = fma(vec2(-2.0 * w), p1, p0) + p2;
    float dw = abs(fma(-2.0, w, 2.0));
    float rp_minus_1 = max(0.0, fma(m, PRECISION, -1.0));
    float numer = length(dp) * PRECISION + rp_minus_1 * dw;
    float denom = max(4.0 * min(w, 1.0), 1e-5);
    return numer / denom;
}

float wangs_formula_conic_segments(vec2 p0, vec2 p1, vec2 p2, float w, mat2 m) {
    vec2 mp0 = m * p0;
    vec2 mp1 = m * p1;
    vec2 mp2 = m * p2;
    float n2 = wangs_formula_conic_p2(mp0, mp1, mp2, w);
    float resolveLevel = ceil(log2(max(n2, 1.0)) * 0.5);
    return clamp(exp2(resolveLevel), 1.0, exp2(pc.maxResolveLevel));
}

mat2 affine_matrix() {
    return mat2(pc.shaderMatrixRow0.x,
                pc.shaderMatrixRow1.x,
                pc.shaderMatrixRow0.y,
                pc.shaderMatrixRow1.y);
}

vec2 translate_vector() {
    return vec2(pc.shaderMatrixRow0.z, pc.shaderMatrixRow1.z);
}

vec2 apply_shader(vec2 p) {
    return affine_matrix() * p + translate_vector();
}

float resolve_edge_id(bool usesVertexID) {
    if (!usesVertexID) {
        return inEdgeID;
    }
    float edgeID = float(gl_VertexIndex >> 1);
    if ((gl_VertexIndex & 1) != 0) {
        edgeID = -edgeID;
    }
    return edgeID;
}

void main() {
    int strokeFlags = int(pc.strokeTessArgs.w + 0.5);
    bool usesVertexID = (strokeFlags & 1) != 0;
    bool hasExplicitCurveType = (strokeFlags & 2) != 0;
    bool hairline = (strokeFlags & 4) != 0;

    float edgeID = resolve_edge_id(usesVertexID);
    float NUM_TOTAL_EDGES = usesVertexID ? MAX_EDGES_WITH_VERTEX_ID : MAX_EDGES_WITHOUT_VERTEX_ID;
    float NUM_RADIAL_SEGMENTS_PER_RADIAN = pc.strokeTessArgs.x;
    float JOIN_TYPE = pc.strokeTessArgs.y;
    float STROKE_RADIUS = pc.strokeTessArgs.z;
    float probeResolveLevel = 0.0;
    float probeParametricT = 0.0;
    float probeMiterExtent = 1.0;

    mat2 AFFINE_MATRIX = affine_matrix();
    vec2 TRANSLATE = translate_vector();

    vec2 p0 = inP01.xy;
    vec2 p1 = inP01.zw;
    vec2 p2 = inP23.xy;
    vec2 p3 = inP23.zw;
    vec2 lastControlPoint = inArgs.xy;

    float curveType = hasExplicitCurveType
            ? inCurveType
            : (isinf(inP23.w) ? CONIC_CURVE_TYPE : CUBIC_CURVE_TYPE);
    float w = -1.0;
    if (curveType != CUBIC_CURVE_TYPE) {
        w = p3.x;
        p3 = p2;
    }

    float numParametricSegments;
    if (w < 0.0) {
        if (p0 == p1 && p2 == p3) {
            numParametricSegments = 1.0;
        } else {
            numParametricSegments = wangs_formula_cubic_segments(p0, p1, p2, p3, AFFINE_MATRIX);
        }
    } else {
        numParametricSegments = wangs_formula_conic_segments(p0, p1, p2, w, AFFINE_MATRIX);
    }

    if (hairline) {
        p0 = AFFINE_MATRIX * p0;
        p1 = AFFINE_MATRIX * p1;
        p2 = AFFINE_MATRIX * p2;
        p3 = AFFINE_MATRIX * p3;
        lastControlPoint = AFFINE_MATRIX * lastControlPoint;
    }

    vec2 tan0 = robust_normalize_diff((p0 == p1) ? ((p1 == p2) ? p3 : p2) : p1, p0);
    vec2 tan1 = robust_normalize_diff(p3, (p3 == p2) ? ((p2 == p1) ? p0 : p1) : p2);
    if (tan0 == vec2(0.0)) {
        tan0 = vec2(1.0, 0.0);
        tan1 = vec2(-1.0, 0.0);
    }

    float numEdgesInJoin;
    if (JOIN_TYPE < 0.0) {
        vec2 prevTan = robust_normalize_diff(p0, lastControlPoint);
        float joinRads = acos(cosine_between_unit_vectors(prevTan, tan0));
        float numRadialSegmentsInJoin =
                max(ceil(joinRads * max(NUM_RADIAL_SEGMENTS_PER_RADIAN, 1e-5)), 1.0);
        numEdgesInJoin = min(numRadialSegmentsInJoin + 2.0, max(NUM_TOTAL_EDGES - 2.0, 1.0));
    } else {
        numEdgesInJoin = (JOIN_TYPE > 0.0) ? 4.0 : 3.0;
    }

    float turn = (p2.x - p0.x) * (p3.y - p1.y) - (p2.y - p0.y) * (p3.x - p1.x);
    float combinedEdgeID = abs(edgeID) - numEdgesInJoin;
    if (combinedEdgeID < 0.0) {
        tan1 = tan0;
        if (lastControlPoint != p0) {
            tan0 = robust_normalize_diff(p0, lastControlPoint);
        }
        turn = tan0.x * tan1.y - tan0.y * tan1.x;
    }

    float cosTheta = cosine_between_unit_vectors(tan0, tan1);
    float rotation = acos(cosTheta);
    if (turn < 0.0) {
        rotation = -rotation;
    }

    float numRadialSegments;
    float strokeOutset = sign(edgeID);
    if (combinedEdgeID < 0.0) {
        numRadialSegments = numEdgesInJoin - 2.0;
        numParametricSegments = 1.0;
        p3 = p2 = p1 = p0;
        combinedEdgeID += numRadialSegments + 1.0;
        float sinEpsilon = 1e-2;
        bool tangentsNearlyParallel =
                (abs(turn) * inversesqrt(max(dot(tan0, tan0) * dot(tan1, tan1), 1e-7))) < sinEpsilon;
        if (!tangentsNearlyParallel || dot(tan0, tan1) < 0.0) {
            if (combinedEdgeID >= 0.0) {
                strokeOutset = (turn < 0.0) ? min(strokeOutset, 0.0) : max(strokeOutset, 0.0);
            }
        }
        combinedEdgeID = max(combinedEdgeID, 0.0);
    } else {
        float maxCombinedSegments = NUM_TOTAL_EDGES - numEdgesInJoin - 1.0;
        numRadialSegments = max(ceil(abs(rotation) * max(NUM_RADIAL_SEGMENTS_PER_RADIAN, 1e-5)), 1.0);
        numRadialSegments = min(numRadialSegments, maxCombinedSegments);
        numParametricSegments =
                min(numParametricSegments, maxCombinedSegments - numRadialSegments + 1.0);
    }
    probeResolveLevel = log2(max(numParametricSegments, 1.0));

    float radsPerSegment = rotation / max(numRadialSegments, 1.0);
    float numCombinedSegments = numParametricSegments + numRadialSegments - 1.0;
    bool isFinalEdge = (combinedEdgeID >= numCombinedSegments);
    if (combinedEdgeID > numCombinedSegments) {
        strokeOutset = 0.0;
    }

    if (JOIN_TYPE > 0.0 && abs(edgeID) == 2.0) {
        probeMiterExtent = miter_extent(cosTheta, JOIN_TYPE);
        strokeOutset *= probeMiterExtent;
    }

    vec2 tangent;
    vec2 strokeCoord;
    if (combinedEdgeID != 0.0 && !isFinalEdge) {
        vec2 A;
        vec2 B;
        vec2 C = p1 - p0;
        vec2 D = p3 - p0;
        if (w >= 0.0) {
            C *= w;
            B = 0.5 * D - C;
            A = (w - 1.0) * D;
            p1 *= w;
        } else {
            vec2 E = p2 - p1;
            B = E - C;
            A = fma(vec2(-3.0), E, D);
        }

        vec2 B_ = B * (numParametricSegments * 2.0);
        vec2 C_ = C * (numParametricSegments * numParametricSegments);

        float lastParametricEdgeID = 0.0;
        float maxParametricEdgeID = min(numParametricSegments - 1.0, combinedEdgeID);
        float negAbsRadsPerSegment = -abs(radsPerSegment);
        float maxRotation0 = (1.0 + combinedEdgeID) * abs(radsPerSegment);
        for (int exp = 4; exp >= 0; --exp) {
            float testParametricID = lastParametricEdgeID + exp2(float(exp));
            if (testParametricID <= maxParametricEdgeID) {
                vec2 testTan = fma(vec2(testParametricID), A, B_);
                testTan = fma(vec2(testParametricID), testTan, C_);
                float cosRotation = dot(normalize(testTan), tan0);
                float maxRotation = fma(testParametricID, negAbsRadsPerSegment, maxRotation0);
                maxRotation = min(maxRotation, PI);
                if (cosRotation >= cos(maxRotation)) {
                    lastParametricEdgeID = testParametricID;
                }
            }
        }

        float parametricT = lastParametricEdgeID / max(numParametricSegments, 1.0);
        float lastRadialEdgeID = combinedEdgeID - lastParametricEdgeID;
        float angle0 = acos(clamp(tan0.x, -1.0, 1.0));
        angle0 = tan0.y >= 0.0 ? angle0 : -angle0;
        float radialAngle = fma(lastRadialEdgeID, radsPerSegment, angle0);
        tangent = vec2(cos(radialAngle), sin(radialAngle));
        vec2 norm = vec2(-tangent.y, tangent.x);

        float a = dot(norm, A);
        float b_over_2 = dot(norm, B);
        float c = dot(norm, C);
        float discr_over_4 = max(b_over_2 * b_over_2 - a * c, 0.0);
        float q = sqrt(discr_over_4);
        if (b_over_2 > 0.0) {
            q = -q;
        }
        q -= b_over_2;
        float _5qa = -0.5 * q * a;
        vec2 root = (abs(fma(q, q, _5qa)) < abs(fma(a, c, _5qa))) ? vec2(q, a) : vec2(c, q);
        float radialT = (root.y != 0.0) ? root.x / root.y : 0.0;
        radialT = clamp(radialT, 0.0, 1.0);
        if (lastRadialEdgeID == 0.0) {
            radialT = 0.0;
        }

        float T = max(parametricT, radialT);
        probeParametricT = T;
        vec2 ab = unchecked_mix(p0, p1, T);
        vec2 bc = unchecked_mix(p1, p2, T);
        vec2 cd = unchecked_mix(p2, p3, T);
        vec2 abc = unchecked_mix(ab, bc, T);
        vec2 bcd = unchecked_mix(bc, cd, T);
        vec2 abcd = unchecked_mix(abc, bcd, T);

        float u = unchecked_mix(1.0, w, T);
        float v = w + 1.0 - u;
        float uv = unchecked_mix(u, v, T);

        if (T != radialT) {
            tangent = (w >= 0.0) ? robust_normalize_diff(bc * u, ab * v)
                                 : robust_normalize_diff(bcd, abc);
        }
        strokeCoord = (w >= 0.0) ? abc / max(uv, 1e-6) : abcd;
    } else {
        tangent = (combinedEdgeID == 0.0) ? tan0 : tan1;
        strokeCoord = (combinedEdgeID == 0.0) ? p0 : p3;
        probeParametricT = (combinedEdgeID == 0.0) ? 0.0 : 1.0;
    }

    vec2 ortho = vec2(tangent.y, -tangent.x);
    strokeCoord += ortho * (STROKE_RADIUS * strokeOutset);

    vec2 devCoord = hairline ? (strokeCoord + TRANSLATE) : (AFFINE_MATRIX * strokeCoord + TRANSLATE);
    vec2 ndc = vec2(devCoord.x * pc.viewportScaleX - 1.0,
                    devCoord.y * pc.viewportScaleY - 1.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
    write_probe(gl_Position,
                PAYLOAD_LOCAL | PAYLOAD_DEVICE | PAYLOAD_RESOLVE_LEVEL | PAYLOAD_EDGE_ID |
                        PAYLOAD_CURVE_TYPE | PAYLOAD_TANGENT | PAYLOAD_NORMAL |
                        PAYLOAD_STROKE_OUTSET | PAYLOAD_MITER_EXTENT | PAYLOAD_PARAMETRIC_T,
                strokeCoord,
                devCoord,
                tangent,
                ortho,
                probeResolveLevel,
                edgeID,
                curveType,
                strokeOutset,
                probeMiterExtent,
                probeParametricT);
}
