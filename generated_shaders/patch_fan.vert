#version 450

layout(location = 0) in vec2 inResolveLevelAndIdx;
layout(location = 1) in vec4 inP01;
layout(location = 2) in vec4 inP23;
layout(location = 3) in vec2 inFanPoint;
layout(location = 4) in float inCurveType;

layout(push_constant) uniform PushConstants {
    float viewportScaleX;
    float viewportScaleY;
    float maxResolveLevel;
    float _pad0;
    vec4 fillColor;
    vec4 shaderMatrixRow0;
    vec4 shaderMatrixRow1;
} pc;

const float PRECISION = 4.0;
const float MAX_FIXED_RESOLVE_LEVEL = 5.0;
const float MAX_FIXED_SEGMENTS = 32.0;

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
    float resolveLevel = inResolveLevelAndIdx.x;
    float idxInResolveLevel = inResolveLevelAndIdx.y;

    float curveType = inCurveType;
    bool isConic = curveType > 0.5;
    bool isTriangularConic = curveType > 1.5;

    vec2 p0 = apply_shader(inP01.xy);
    vec2 p1 = apply_shader(inP01.zw);
    vec2 p2 = apply_shader(inP23.xy);
    vec2 p3 = inP23.zw;
    if (!isConic) {
        p3 = apply_shader(p3);
    }
    vec2 fanPoint = apply_shader(inFanPoint);

    mat2 wangsMatrix = mat2(1.0, 0.0,
                            0.0, 1.0);

    vec2 localcoord;
    if (resolveLevel < 0.0) {
        localcoord = fanPoint;
    } else if (isTriangularConic) {
        localcoord = (resolveLevel != 0.0) ? p1 : ((idxInResolveLevel != 0.0) ? p2 : p0);
    } else {
        float w = -1.0;
        float maxResolveLevel = 0.0;
        if (isConic) {
            w = p3.x;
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

        float fixedVertexID = floor(0.5 + ldexp_portable(idxInResolveLevel,
                                                         MAX_FIXED_RESOLVE_LEVEL - resolveLevel));
        if (fixedVertexID > 0.0 && fixedVertexID < MAX_FIXED_SEGMENTS) {
            float t = fixedVertexID * (1.0 / MAX_FIXED_SEGMENTS);

            vec2 ab = mix(p0, p1, t);
            vec2 bc = mix(p1, p2, t);
            vec2 cd = mix(p2, p3, t);
            vec2 abc = mix(ab, bc, t);
            vec2 bcd = mix(bc, cd, t);
            vec2 abcd = mix(abc, bcd, t);

            if (isConic) {
                float u = mix(1.0, w, t);
                float v = w + 1.0 - u;
                float uv = mix(u, v, t);
                localcoord = abc / uv;
            } else {
                localcoord = abcd;
            }
        } else {
            localcoord = (fixedVertexID == 0.0) ? p0 : p3;
        }
    }

    vec2 ndc = vec2(localcoord.x * pc.viewportScaleX - 1.0,
                    localcoord.y * pc.viewportScaleY - 1.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
}
