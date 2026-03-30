#version 450

layout(vertices = 4) out;

layout(location = 0) in vec2 inP0[];
layout(location = 1) in vec2 inP1[];
layout(location = 2) in vec2 inP2[];
layout(location = 3) in vec2 inP3[];
layout(location = 4) in float inCurveType[];

layout(location = 0) out vec2 outP0[];
layout(location = 1) out vec2 outP1[];
layout(location = 2) out vec2 outP2[];
layout(location = 3) out vec2 outP3[];
layout(location = 4) out float outCurveType[];

layout(push_constant) uniform PatchPush {
    float viewportScaleX;
    float viewportScaleY;
    float maxResolveLevel;
    float _pad0;
    vec4 fillColor;
} pc;

layout(location = 5) patch out vec2 patchP0;
layout(location = 6) patch out vec2 patchP1;
layout(location = 7) patch out vec2 patchP2;
layout(location = 8) patch out vec2 patchP3;
layout(location = 9) patch out float patchCurveType;

const float PRECISION = 4.0;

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

void main() {
    gl_out[gl_InvocationID].gl_Position = gl_in[gl_InvocationID].gl_Position;

    outP0[gl_InvocationID] = inP0[gl_InvocationID];
    outP1[gl_InvocationID] = inP1[gl_InvocationID];
    outP2[gl_InvocationID] = inP2[gl_InvocationID];
    outP3[gl_InvocationID] = inP3[gl_InvocationID];
    outCurveType[gl_InvocationID] = inCurveType[gl_InvocationID];

    if (gl_InvocationID == 0) {
        vec2 p0 = inP0[0];
        vec2 p1 = inP1[0];
        vec2 p2 = inP2[0];
        vec2 p3 = inP3[0];
        float curveType = inCurveType[0];

        mat2 devMatrix = mat2(pc.viewportScaleX, 0.0,
                              0.0, pc.viewportScaleY);

        float patchResolveLevel = 0.0;
        if (curveType < 0.5) {
            patchResolveLevel = wangs_formula_cubic_log2(PRECISION, p0, p1, p2, p3, devMatrix);
        } else if (curveType < 1.5) {
            float w = p3.x;
            patchResolveLevel = wangs_formula_conic_log2(
                PRECISION,
                devMatrix * p0,
                devMatrix * p1,
                devMatrix * p2,
                w);
        }

        float resolveLevel = clamp(patchResolveLevel, 0.0, max(pc.maxResolveLevel, 0.0));
        float seg = clamp(exp2(resolveLevel), 1.0, 1024.0);

        gl_TessLevelOuter[0] = 1.0;
        gl_TessLevelOuter[1] = seg;
        gl_TessLevelOuter[2] = 1.0;
        gl_TessLevelOuter[3] = seg;

        gl_TessLevelInner[0] = seg;
        gl_TessLevelInner[1] = 1.0;

        patchP0 = p0;
        patchP1 = p1;
        patchP2 = p2;
        patchP3 = p3;
        patchCurveType = curveType;
    }
}
