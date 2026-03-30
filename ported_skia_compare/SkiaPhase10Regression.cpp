#include "SkiaPathMeshPort.h"
#include "SkiaPlanDumpIO.h"

#include "ported_skia/include/core/SkMatrix.h"
#include "ported_skia/include/core/SkPath.h"
#include "ported_skia/include/core/SkPathBuilder.h"
#include "ported_skia/src/gpu/tessellate/Tessellation.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

using skia_port::AAMode;
using skia_port::Mat3;
using skia_port::PatchPrepareOptions;
using skia_port::PathDrawOptions;
using skia_port::StrokeCap;
using skia_port::StrokeJoin;
using skia_port::StrokeOptions;
using skia_port::TessCapturePlan;
using skia_port::TessLayoutKind;
using skia_port::TessPassPlan;
using skia_port::TessPlanPassKind;
using skia_port::TessStencilOpKind;
using skia_port::TessStencilTestKind;

struct TestResult {
    std::string name;
    bool passed = false;
    std::string detail;
};

static TestResult make_result(std::string name, bool passed, std::string detail) {
    TestResult result;
    result.name = std::move(name);
    result.passed = passed;
    result.detail = std::move(detail);
    return result;
}

static void set_matrix(Mat3* out, float sx, float sy, float tx, float ty) {
    if (!out) {
        return;
    }
    *out = {};
    out->v[0] = sx;
    out->v[4] = sy;
    out->v[2] = tx;
    out->v[5] = ty;
}

static PatchPrepareOptions make_patch_options(float sx,
                                              float sy,
                                              float tx,
                                              float ty,
                                              bool infinitySupport,
                                              bool vertexIDSupport,
                                              bool hasStencilClip = false) {
    PatchPrepareOptions options;
    set_matrix(&options.viewMatrix, sx, sy, tx, ty);
    set_matrix(&options.shaderMatrix, sx, sy, tx, ty);
    set_matrix(&options.pathMatrix, sx, sy, tx, ty);
    options.infinitySupport = infinitySupport;
    options.vertexIDSupport = vertexIDSupport;
    options.preChopCurvesIfNecessary = true;
    options.hasClipConservativeBounds = true;
    options.clipConservativeBounds = {0.0f, 0.0f, 256.0f, 192.0f};
    options.hasStencilClip = hasStencilClip;
    return options;
}

static PathDrawOptions make_fill_draw_options(const PatchPrepareOptions& patchOptions) {
    PathDrawOptions options;
    options.patchOptions = patchOptions;
    options.aaType = AAMode::kNone;
    return options;
}

static PathDrawOptions make_stroke_draw_options(const StrokeOptions& strokeOptions,
                                                const PatchPrepareOptions& patchOptions) {
    PathDrawOptions options;
    options.isStroke = true;
    options.strokeOptions = strokeOptions;
    options.patchOptions = patchOptions;
    options.aaType = AAMode::kNone;
    return options;
}

static bool nearly_equal(float a, float b, float eps = 1e-4f) {
    return std::fabs(a - b) <= eps;
}

static bool rect_equal(const skia_port::RectF& a,
                       const skia_port::RectF& b,
                       float eps = 1e-4f) {
    return nearly_equal(a.left, b.left, eps) &&
           nearly_equal(a.top, b.top, eps) &&
           nearly_equal(a.right, b.right, eps) &&
           nearly_equal(a.bottom, b.bottom, eps);
}

static bool vec2_equal(const skia_port::Vec2& a,
                       const skia_port::Vec2& b,
                       float eps = 1e-4f) {
    return nearly_equal(a.x, b.x, eps) && nearly_equal(a.y, b.y, eps);
}

static bool mat3_equal(const skia_port::Mat3& a,
                       const skia_port::Mat3& b,
                       float eps = 1e-4f) {
    for (int i = 0; i < 9; ++i) {
        if (!nearly_equal(a.v[i], b.v[i], eps)) {
            return false;
        }
    }
    return true;
}

static const TessPassPlan* find_first_pass(const TessCapturePlan& plan, TessPlanPassKind kind) {
    for (const TessPassPlan& pass : plan.passes) {
        if (pass.kind == kind) {
            return &pass;
        }
    }
    return nullptr;
}

static SkPath make_nonconvex_fill_path() {
    SkPathBuilder builder;
    builder.moveTo(0.0f, 0.0f)
           .lineTo(180.0f, 0.0f)
           .lineTo(180.0f, 60.0f)
           .cubicTo(110.0f, 30.0f, 110.0f, 150.0f, 180.0f, 120.0f)
           .lineTo(180.0f, 180.0f)
           .lineTo(0.0f, 180.0f)
           .lineTo(60.0f, 90.0f)
           .close();
    return builder.detach();
}

static SkPath make_stroke_path() {
    SkPathBuilder builder;
    builder.moveTo(8.0f, 10.0f)
           .cubicTo(64.0f, -24.0f, 96.0f, 92.0f, 152.0f, 28.0f)
           .quadTo(180.0f, 48.0f, 132.0f, 96.0f)
           .lineTo(44.0f, 66.0f);
    return builder.detach();
}

static StrokeOptions make_round_stroke() {
    StrokeOptions stroke;
    stroke.width = 12.0f;
    stroke.miterLimit = 6.0f;
    stroke.cap = StrokeCap::kRound;
    stroke.join = StrokeJoin::kRound;
    return stroke;
}

static StrokeOptions make_miter_stroke() {
    StrokeOptions stroke;
    stroke.width = 10.0f;
    stroke.miterLimit = 5.0f;
    stroke.cap = StrokeCap::kButt;
    stroke.join = StrokeJoin::kMiter;
    return stroke;
}

static TestResult test_stroke_layout_vertexid_fallback_capture() {
    const SkPath path = make_stroke_path();
    const StrokeOptions stroke = make_round_stroke();
    const PatchPrepareOptions patchOptions = make_patch_options(1.0f, 1.0f, 0.0f, 0.0f,
                                                                false, false);

    TessCapturePlan plan;
    std::string error;
    if (!skia_port::CapturePathDrawPlanOriginalSkia(path,
                                                    make_stroke_draw_options(stroke, patchOptions),
                                                    &plan,
                                                    &error)) {
        return make_result("stroke_layout_vertexid_fallback_capture",
                           false,
                           "capture failed: " + error);
    }

    const TessPassPlan* pass = find_first_pass(plan, TessPlanPassKind::kStrokePatches);
    if (!pass) {
        return make_result("stroke_layout_vertexid_fallback_capture", false, "no stroke pass");
    }

    const bool hasExplicitCurveType =
            (pass->programInfo.patchAttribMask &
             static_cast<uint32_t>(skgpu::tess::PatchAttribs::kExplicitCurveType)) != 0;
    const bool ok = pass->programInfo.layout.kind == TessLayoutKind::kStroke &&
                    !pass->programInfo.usesVertexID &&
                    pass->programInfo.layout.vertexStrideBytes == sizeof(float) &&
                    pass->programInfo.layout.instanceStrideBytes ==
                            pass->patchBuffer.patchStrideBytes &&
                    pass->programInfo.layout.vertexAttributeCount == 1 &&
                    pass->programInfo.layout.hasVertexAttributes &&
                    pass->programInfo.layout.hasInstanceAttributes &&
                    hasExplicitCurveType;
    std::ostringstream oss;
    oss << "layoutKind=" << static_cast<int>(pass->programInfo.layout.kind)
        << " vertexStride=" << pass->programInfo.layout.vertexStrideBytes
        << " instanceStride=" << pass->programInfo.layout.instanceStrideBytes
        << " patchStride=" << pass->patchBuffer.patchStrideBytes
        << " usesVertexID=" << pass->programInfo.usesVertexID
        << " patchAttribMask=" << pass->programInfo.patchAttribMask;
    return make_result("stroke_layout_vertexid_fallback_capture", ok, oss.str());
}

static TestResult test_stroke_shader_args_match_capture() {
    const SkPath path = make_stroke_path();
    const StrokeOptions stroke = make_miter_stroke();
    const PatchPrepareOptions patchOptions = make_patch_options(1.5f, 1.25f, 4.0f, -3.0f,
                                                                true, true);

    TessCapturePlan plan;
    std::string error;
    if (!skia_port::CapturePathDrawPlanOriginalSkia(path,
                                                    make_stroke_draw_options(stroke, patchOptions),
                                                    &plan,
                                                    &error)) {
        return make_result("stroke_shader_args_match_capture",
                           false,
                           "capture failed: " + error);
    }

    const TessPassPlan* pass = find_first_pass(plan, TessPlanPassKind::kStrokePatches);
    if (!pass) {
        return make_result("stroke_shader_args_match_capture", false, "no stroke pass");
    }

    const auto& strokeInfo = pass->programInfo.stroke;
    const bool ok = strokeInfo.enabled &&
                    !strokeInfo.hasDynamicStroke &&
                    !strokeInfo.hairline &&
                    nearly_equal(strokeInfo.strokeRadius, stroke.width * 0.5f) &&
                    nearly_equal(strokeInfo.joinType, stroke.miterLimit) &&
                    strokeInfo.numRadialSegmentsPerRadian > 0.0f;
    std::ostringstream oss;
    oss << "enabled=" << strokeInfo.enabled
        << " dynamic=" << strokeInfo.hasDynamicStroke
        << " hairline=" << strokeInfo.hairline
        << " radius=" << strokeInfo.strokeRadius
        << " joinType=" << strokeInfo.joinType
        << " radialSegs=" << strokeInfo.numRadialSegmentsPerRadian;
    return make_result("stroke_shader_args_match_capture", ok, oss.str());
}

static TestResult test_stencil_face_capture_for_clip_fill() {
    const SkPath path = make_nonconvex_fill_path();
    PatchPrepareOptions patchOptions = make_patch_options(4.0f, 4.0f, 0.0f, 0.0f,
                                                          false, true, true);
    patchOptions.clipConservativeBounds = {0.0f, 0.0f, 1024.0f, 1024.0f};

    TessCapturePlan plan;
    std::string error;
    if (!skia_port::CapturePathDrawPlanOriginalSkia(path,
                                                    make_fill_draw_options(patchOptions),
                                                    &plan,
                                                    &error)) {
        return make_result("stencil_face_capture_for_clip_fill",
                           false,
                           "capture failed: " + error);
    }

    const TessPassPlan* pass = find_first_pass(plan, TessPlanPassKind::kFillFanTriangles);
    if (!pass) {
        return make_result("stencil_face_capture_for_clip_fill",
                           false,
                           "fill fan pass not found");
    }

    const auto& stencil = pass->programInfo.stencilSettings;
    const bool ok = stencil.usesStencil &&
                    stencil.usesClipBit &&
                    !stencil.twoSided &&
                    stencil.front.test == TessStencilTestKind::kEqualIfInClip &&
                    stencil.front.passOp == TessStencilOpKind::kKeep &&
                    stencil.front.failOp == TessStencilOpKind::kKeep;
    std::ostringstream oss;
    oss << "kind=" << static_cast<int>(stencil.kind)
        << " usesClipBit=" << stencil.usesClipBit
        << " twoSided=" << stencil.twoSided
        << " frontTest=" << static_cast<int>(stencil.front.test)
        << " frontPass=" << static_cast<int>(stencil.front.passOp)
        << " frontFail=" << static_cast<int>(stencil.front.failOp);
    return make_result("stencil_face_capture_for_clip_fill", ok, oss.str());
}

static TestResult test_plan_dump_roundtrip_preserves_phase10_fields() {
    const SkPath path = make_stroke_path();
    const StrokeOptions stroke = make_round_stroke();
    const PatchPrepareOptions patchOptions = make_patch_options(1.0f, 1.0f, 0.0f, 0.0f,
                                                                false, false);

    TessCapturePlan plan;
    std::string error;
    if (!skia_port::CapturePathDrawPlanOriginalSkia(path,
                                                    make_stroke_draw_options(stroke, patchOptions),
                                                    &plan,
                                                    &error)) {
        return make_result("plan_dump_roundtrip_preserves_phase10_fields",
                           false,
                           "capture failed: " + error);
    }

    const std::string dumpPath = "E:\\skia\\example\\build\\phase10_regression\\Debug\\phase10_roundtrip.dump";
    std::vector<TessCapturePlan> writtenPlans = {plan};
    if (!skia_port::WritePlanDumpFile(dumpPath, writtenPlans, &error)) {
        return make_result("plan_dump_roundtrip_preserves_phase10_fields",
                           false,
                           "write failed: " + error);
    }

    std::vector<TessCapturePlan> readPlans;
    if (!skia_port::ReadPlanDumpFile(dumpPath, &readPlans, &error)) {
        return make_result("plan_dump_roundtrip_preserves_phase10_fields",
                           false,
                           "read failed: " + error);
    }

    if (readPlans.size() != 1 || readPlans[0].passes.empty() || plan.passes.empty()) {
        return make_result("plan_dump_roundtrip_preserves_phase10_fields",
                           false,
                           "unexpected roundtrip plan size");
    }

    plan.node.nodeTag = "path";
    plan.node.nodeId = "phase10_roundtrip";
    plan.node.nodeIndex = 7;
    plan.node.contourIndex = 1;
    plan.inputPath.fillType = 2;
    plan.inputPath.inverseFill = true;
    plan.inputPath.isFinite = true;
    plan.inputPath.isVolatile = true;
    plan.inputPath.isLastContourClosed = true;
    plan.inputPath.isLine = true;
    plan.inputPath.isRect = true;
    plan.inputPath.rectClosed = true;
    plan.inputPath.rectDirection = 1;
    plan.inputPath.isOval = true;
    plan.inputPath.isRRect = true;
    plan.inputPath.rrectType = 4;
    plan.inputPath.segmentMask = 0x0000000Bu;
    plan.inputPath.verbCount = 7;
    plan.inputPath.pointCount = 12;
    plan.inputPath.conicWeightCount = 4;
    plan.inputPath.bounds = {1.0f, 2.0f, 3.0f, 4.0f};
    plan.inputPath.tightBounds = {5.0f, 6.0f, 7.0f, 8.0f};
    plan.inputPath.rectBounds = {9.0f, 10.0f, 11.0f, 12.0f};
    plan.inputPath.ovalBounds = {13.0f, 14.0f, 15.0f, 16.0f};
    plan.inputPath.rrectBounds = {17.0f, 18.0f, 19.0f, 20.0f};
    plan.inputPath.linePoints[0] = {21.0f, 22.0f};
    plan.inputPath.linePoints[1] = {23.0f, 24.0f};
    plan.inputPath.rrectRadii[0] = {1.0f, 1.5f};
    plan.inputPath.rrectRadii[1] = {2.0f, 2.5f};
    plan.inputPath.rrectRadii[2] = {3.0f, 3.5f};
    plan.inputPath.rrectRadii[3] = {4.0f, 4.5f};
    plan.nodeStyle.fillRule = skia_port::FillRule::kEvenOdd;
    plan.nodeStyle.strokeWidth = 9.0f;
    plan.nodeStyle.strokeMiterLimit = 11.0f;
    plan.nodeStyle.strokeCap = skia_port::StrokeCap::kRound;
    plan.nodeStyle.strokeJoin = skia_port::StrokeJoin::kBevel;
    plan.nodeStyle.dashOffset = 2.25f;
    plan.nodeStyle.dashArray = {3.0f, 1.0f, 5.0f};
    plan.nodePaint.nodeTransform.v[0] = 2.0f;
    plan.nodePaint.nodeTransform.v[1] = 0.25f;
    plan.nodePaint.nodeTransform.v[2] = 10.0f;
    plan.nodePaint.nodeTransform.v[3] = -0.5f;
    plan.nodePaint.nodeTransform.v[4] = 3.0f;
    plan.nodePaint.nodeTransform.v[5] = -6.0f;
    plan.nodePaint.nodeTransform.v[6] = 0.0f;
    plan.nodePaint.nodeTransform.v[7] = 0.0f;
    plan.nodePaint.nodeTransform.v[8] = 1.0f;
    plan.nodePaint.currentColor[0] = 0.125f;
    plan.nodePaint.currentColor[1] = 0.25f;
    plan.nodePaint.currentColor[2] = 0.5f;
    plan.nodePaint.currentColor[3] = 1.0f;
    plan.nodePaint.resolvedColor[0] = 0.75f;
    plan.nodePaint.resolvedColor[1] = 0.625f;
    plan.nodePaint.resolvedColor[2] = 0.5f;
    plan.nodePaint.resolvedColor[3] = 0.375f;
    plan.nodePaint.opacity = 0.8f;
    plan.nodePaint.fillOpacity = 0.6f;
    plan.nodePaint.strokeOpacity = 0.4f;
    plan.passes.front().debugName = "phase10.roundtrip.stroke";

    writtenPlans[0] = plan;
    if (!skia_port::WritePlanDumpFile(dumpPath, writtenPlans, &error)) {
        return make_result("plan_dump_roundtrip_preserves_phase10_fields",
                           false,
                           "rewrite failed: " + error);
    }

    readPlans.clear();
    if (!skia_port::ReadPlanDumpFile(dumpPath, &readPlans, &error)) {
        return make_result("plan_dump_roundtrip_preserves_phase10_fields",
                           false,
                           "reread failed: " + error);
    }
    if (readPlans.size() != 1 || readPlans[0].passes.empty()) {
        return make_result("plan_dump_roundtrip_preserves_phase10_fields",
                           false,
                           "unexpected roundtrip plan size after rewrite");
    }

    const auto& lhs = plan.passes.front().programInfo;
    const auto& rhs = readPlans[0].passes.front().programInfo;
    const auto& lhsPath = plan.inputPath;
    const auto& rhsPath = readPlans[0].inputPath;
    const auto& lhsStyle = plan.nodeStyle;
    const auto& rhsStyle = readPlans[0].nodeStyle;
    const auto& lhsPaint = plan.nodePaint;
    const auto& rhsPaint = readPlans[0].nodePaint;
    const bool ok = lhs.numSamples == rhs.numSamples &&
                    readPlans[0].node.nodeTag == plan.node.nodeTag &&
                    readPlans[0].node.nodeId == plan.node.nodeId &&
                    readPlans[0].node.nodeIndex == plan.node.nodeIndex &&
                    readPlans[0].node.contourIndex == plan.node.contourIndex &&
                    lhsPath.fillType == rhsPath.fillType &&
                    lhsPath.inverseFill == rhsPath.inverseFill &&
                    lhsPath.isFinite == rhsPath.isFinite &&
                    lhsPath.isVolatile == rhsPath.isVolatile &&
                    lhsPath.isLastContourClosed == rhsPath.isLastContourClosed &&
                    lhsPath.isLine == rhsPath.isLine &&
                    lhsPath.isRect == rhsPath.isRect &&
                    lhsPath.rectClosed == rhsPath.rectClosed &&
                    lhsPath.rectDirection == rhsPath.rectDirection &&
                    lhsPath.isOval == rhsPath.isOval &&
                    lhsPath.isRRect == rhsPath.isRRect &&
                    lhsPath.rrectType == rhsPath.rrectType &&
                    lhsPath.segmentMask == rhsPath.segmentMask &&
                    lhsPath.verbCount == rhsPath.verbCount &&
                    lhsPath.pointCount == rhsPath.pointCount &&
                    lhsPath.conicWeightCount == rhsPath.conicWeightCount &&
                    rect_equal(lhsPath.bounds, rhsPath.bounds) &&
                    rect_equal(lhsPath.tightBounds, rhsPath.tightBounds) &&
                    rect_equal(lhsPath.rectBounds, rhsPath.rectBounds) &&
                    rect_equal(lhsPath.ovalBounds, rhsPath.ovalBounds) &&
                    rect_equal(lhsPath.rrectBounds, rhsPath.rrectBounds) &&
                    vec2_equal(lhsPath.linePoints[0], rhsPath.linePoints[0]) &&
                    vec2_equal(lhsPath.linePoints[1], rhsPath.linePoints[1]) &&
                    vec2_equal(lhsPath.rrectRadii[0], rhsPath.rrectRadii[0]) &&
                    vec2_equal(lhsPath.rrectRadii[1], rhsPath.rrectRadii[1]) &&
                    vec2_equal(lhsPath.rrectRadii[2], rhsPath.rrectRadii[2]) &&
                    vec2_equal(lhsPath.rrectRadii[3], rhsPath.rrectRadii[3]) &&
                    lhsStyle.fillRule == rhsStyle.fillRule &&
                    nearly_equal(lhsStyle.strokeWidth, rhsStyle.strokeWidth) &&
                    nearly_equal(lhsStyle.strokeMiterLimit, rhsStyle.strokeMiterLimit) &&
                    lhsStyle.strokeCap == rhsStyle.strokeCap &&
                    lhsStyle.strokeJoin == rhsStyle.strokeJoin &&
                    nearly_equal(lhsStyle.dashOffset, rhsStyle.dashOffset) &&
                    lhsStyle.dashArray == rhsStyle.dashArray &&
                    mat3_equal(lhsPaint.nodeTransform, rhsPaint.nodeTransform) &&
                    nearly_equal(lhsPaint.currentColor[0], rhsPaint.currentColor[0]) &&
                    nearly_equal(lhsPaint.currentColor[1], rhsPaint.currentColor[1]) &&
                    nearly_equal(lhsPaint.currentColor[2], rhsPaint.currentColor[2]) &&
                    nearly_equal(lhsPaint.currentColor[3], rhsPaint.currentColor[3]) &&
                    nearly_equal(lhsPaint.resolvedColor[0], rhsPaint.resolvedColor[0]) &&
                    nearly_equal(lhsPaint.resolvedColor[1], rhsPaint.resolvedColor[1]) &&
                    nearly_equal(lhsPaint.resolvedColor[2], rhsPaint.resolvedColor[2]) &&
                    nearly_equal(lhsPaint.resolvedColor[3], rhsPaint.resolvedColor[3]) &&
                    nearly_equal(lhsPaint.opacity, rhsPaint.opacity) &&
                    nearly_equal(lhsPaint.fillOpacity, rhsPaint.fillOpacity) &&
                    nearly_equal(lhsPaint.strokeOpacity, rhsPaint.strokeOpacity) &&
                    readPlans[0].passes.front().debugName == plan.passes.front().debugName &&
                    lhs.layout.kind == rhs.layout.kind &&
                    lhs.stencilSettings.front.test == rhs.stencilSettings.front.test &&
                    lhs.stencilSettings.front.passOp == rhs.stencilSettings.front.passOp &&
                    lhs.stroke.enabled == rhs.stroke.enabled &&
                    nearly_equal(lhs.stroke.strokeRadius, rhs.stroke.strokeRadius) &&
                    nearly_equal(lhs.stroke.joinType, rhs.stroke.joinType) &&
                    nearly_equal(lhs.stroke.numRadialSegmentsPerRadian,
                                 rhs.stroke.numRadialSegmentsPerRadian);
    std::ostringstream oss;
    oss << "numSamples=" << rhs.numSamples
        << " nodeTag=" << readPlans[0].node.nodeTag
        << " nodeId=" << readPlans[0].node.nodeId
        << " nodeIndex=" << readPlans[0].node.nodeIndex
        << " contourIndex=" << readPlans[0].node.contourIndex
        << " fillType=" << rhsPath.fillType
        << " fillRule=" << static_cast<int>(rhsStyle.fillRule)
        << " strokeWidth=" << rhsStyle.strokeWidth
        << " strokeMiter=" << rhsStyle.strokeMiterLimit
        << " strokeCap=" << static_cast<int>(rhsStyle.strokeCap)
        << " strokeJoin=" << static_cast<int>(rhsStyle.strokeJoin)
        << " dashCount=" << rhsStyle.dashArray.size()
        << " opacity=" << rhsPaint.opacity
        << " fillOpacity=" << rhsPaint.fillOpacity
        << " strokeOpacity=" << rhsPaint.strokeOpacity
        << " tx=" << rhsPaint.nodeTransform.v[2]
        << " ty=" << rhsPaint.nodeTransform.v[5]
        << " rect=" << rhsPath.isRect
        << " oval=" << rhsPath.isOval
        << " rrect=" << rhsPath.isRRect
        << " line=" << rhsPath.isLine
        << " debugName=" << readPlans[0].passes.front().debugName
        << " layout=" << static_cast<int>(rhs.layout.kind)
        << " frontTest=" << static_cast<int>(rhs.stencilSettings.front.test)
        << " frontPass=" << static_cast<int>(rhs.stencilSettings.front.passOp)
        << " strokeRadius=" << rhs.stroke.strokeRadius
        << " joinType=" << rhs.stroke.joinType
        << " radialSegs=" << rhs.stroke.numRadialSegmentsPerRadian;
    return make_result("plan_dump_roundtrip_preserves_phase10_fields", ok, oss.str());
}

static bool write_summary(const std::string& path, const std::vector<TestResult>& results) {
    std::ofstream out(path, std::ios::out | std::ios::trunc);
    if (!out.is_open()) {
        return false;
    }

    size_t passed = 0;
    for (const TestResult& result : results) {
        if (result.passed) {
            ++passed;
        }
    }

    out << "# Phase 10 Regression Summary\n\n";
    out << "- Cases: " << results.size() << "\n";
    out << "- Passed: " << passed << "\n";
    out << "- Failed: " << (results.size() - passed) << "\n\n";
    out << "| Case | Status | Detail |\n";
    out << "| --- | --- | --- |\n";
    for (const TestResult& result : results) {
        out << "| " << result.name
            << " | " << (result.passed ? "PASS" : "FAIL")
            << " | " << result.detail << " |\n";
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: %s <summary-path>\n", argc > 0 ? argv[0] : "SkiaPhase10Regression");
        return 2;
    }

    const std::vector<TestResult> results = {
        test_stroke_layout_vertexid_fallback_capture(),
        test_stroke_shader_args_match_capture(),
        test_stencil_face_capture_for_clip_fill(),
        test_plan_dump_roundtrip_preserves_phase10_fields(),
    };

    if (!write_summary(argv[1], results)) {
        std::fprintf(stderr, "failed to write summary: %s\n", argv[1]);
        return 3;
    }

    for (const TestResult& result : results) {
        if (!result.passed) {
            return 1;
        }
    }
    return 0;
}
