#version 450

layout(quads, equal_spacing, ccw) in;

layout(location = 5) patch in vec2 patchP0;
layout(location = 6) patch in vec2 patchP1;
layout(location = 7) patch in vec2 patchP2;
layout(location = 8) patch in vec2 patchP3;
layout(location = 9) patch in float patchCurveType;

layout(push_constant) uniform PatchPush {
    float viewportScaleX;
    float viewportScaleY;
    float maxResolveLevel;
    float _pad0;
    vec4 fillColor;
} pc;

layout(location = 0) out vec4 outColor;

vec2 evalCubic(float t, vec2 p0, vec2 p1, vec2 p2, vec2 p3) {
    float it = 1.0 - t;
    float b0 = it * it * it;
    float b1 = 3.0 * it * it * t;
    float b2 = 3.0 * it * t * t;
    float b3 = t * t * t;
    return p0 * b0 + p1 * b1 + p2 * b2 + p3 * b3;
}

vec2 evalConic(float t, vec2 p0, vec2 p1, vec2 p2, float w) {
    float it = 1.0 - t;
    float q0 = it * it;
    float q1 = 2.0 * it * t * w;
    float q2 = t * t;
    float denom = max(q0 + q1 + q2, 1e-6);
    return (p0 * q0 + p1 * q1 + p2 * q2) / denom;
}

void main() {
    float t = clamp(gl_TessCoord.x, 0.0, 1.0);
    float s = clamp(gl_TessCoord.y, 0.0, 1.0);

    vec2 p0 = patchP0;
    vec2 p1 = patchP1;
    vec2 p2 = patchP2;
    vec2 p3 = patchP3;

    float curveType = patchCurveType;
    vec2 pos;

    if (curveType < 0.5) {
        vec2 curvePt = evalCubic(t, p0, p1, p2, p3);
        vec2 edgePt = mix(p0, p3, t);
        pos = mix(edgePt, curvePt, s);
    } else if (curveType < 1.5) {
        float w = p3.x;
        vec2 curvePt = evalConic(t, p0, p1, p2, w);
        vec2 edgePt = mix(p0, p2, t);
        pos = mix(edgePt, curvePt, s);
    } else {
        float u = t;
        float v = s * (1.0 - u);
        float w0 = 1.0 - u - v;
        pos = p0 * w0 + p1 * u + p2 * v;
    }

    gl_Position = vec4(pos, 0.0, 1.0);
    outColor = pc.fillColor;
}
