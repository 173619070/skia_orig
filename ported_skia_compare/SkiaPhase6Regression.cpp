#include "SkiaPathMeshPort.h"

#include "ported_skia/include/core/SkPath.h"
#include "ported_skia/include/core/SkPathBuilder.h"
#include "ported_skia/include/core/SkRect.h"

#include <fstream>
#include <iomanip>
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
using skia_port::TessDrawCommand;
using skia_port::TessPassPlan;
using skia_port::TessPrimitiveProcessorLayout;
using skia_port::TessProgramInfo;
using skia_port::TessStencilSettingsInfo;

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
                                              const skia_port::RectF& clip,
                                              bool hasStencilClip,
                                              bool preChopCurvesIfNecessary) {
    PatchPrepareOptions options;
    set_matrix(&options.viewMatrix, sx, sy, tx, ty);
    set_matrix(&options.shaderMatrix, sx, sy, tx, ty);
    set_matrix(&options.pathMatrix, sx, sy, tx, ty);
    options.clipConservativeBounds = clip;
    options.hasClipConservativeBounds = true;
    options.infinitySupport = false;
    options.vertexIDSupport = true;
    options.hasStencilClip = hasStencilClip;
    options.preChopCurvesIfNecessary = preChopCurvesIfNecessary;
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

static void append_matrix(std::ostringstream* oss, const Mat3& matrix) {
    *oss << "[";
    for (int i = 0; i < 9; ++i) {
        if (i > 0) {
            *oss << ",";
        }
        *oss << matrix.v[i];
    }
    *oss << "]";
}

static void append_stencil_settings(std::ostringstream* oss, const TessStencilSettingsInfo& info) {
    auto append_face = [&](const skia_port::TessStencilFaceInfo& face) {
        *oss << "{"
             << face.ref << ","
             << static_cast<int>(face.test) << ","
             << face.testMask << ","
             << static_cast<int>(face.passOp) << ","
             << static_cast<int>(face.failOp) << ","
             << face.writeMask << "}";
    };
    *oss << static_cast<int>(info.kind) << ","
         << info.usesStencil << ","
         << info.testsStencil << ","
         << info.writesStencil << ","
         << info.resetsStencil << ","
         << info.usesClipBit << ","
         << info.twoSided;
    append_face(info.front);
    append_face(info.back);
}

static void append_layout(std::ostringstream* oss, const TessPrimitiveProcessorLayout& layout) {
    *oss << static_cast<int>(layout.kind) << ","
         << layout.vertexStrideBytes << ","
         << layout.instanceStrideBytes << ","
         << layout.vertexAttributeCount << ","
         << layout.instanceAttributeCount << ","
         << layout.hasVertexAttributes << ","
         << layout.hasInstanceAttributes << ","
         << layout.usesVertexID;
}

static void append_program_info(std::ostringstream* oss, const TessProgramInfo& info) {
    *oss << static_cast<int>(info.kind) << ","
         << static_cast<int>(info.primitiveType) << ","
         << info.patchAttribMask << ","
         << info.usesVertexID << ","
         << info.hasStencilClip << ","
         << info.wireframe << ","
         << info.stencilOnly << "|";
    append_stencil_settings(oss, info.stencilSettings);
    *oss << "|";
    append_layout(oss, info.layout);
    *oss << "|stroke="
         << info.stroke.enabled << ","
         << info.stroke.hasDynamicStroke << ","
         << info.stroke.hairline << ","
         << info.stroke.numRadialSegmentsPerRadian << ","
         << info.stroke.joinType << ","
         << info.stroke.strokeRadius;
}

static void append_draw_command(std::ostringstream* oss, const TessDrawCommand& command) {
    *oss << static_cast<int>(command.kind) << ","
         << command.elementCount << ","
         << command.baseIndex << ","
         << command.instanceCount << ","
         << command.baseInstance << ","
         << command.baseVertex << ","
         << command.boundIndexBufferBytes << ","
         << command.boundInstanceBufferBytes << ","
         << command.boundVertexBufferBytes;
}

static std::string phase6_signature(const TessCapturePlan& plan) {
    std::ostringstream oss;
    oss << std::setprecision(9);
    oss << "op=" << static_cast<int>(plan.opKind)
        << ";orig=" << plan.usedOriginalSkiaCore
        << ";complete=" << plan.complete
        << ";passes=" << plan.passes.size();
    for (const TessPassPlan& pass : plan.passes) {
        oss << "\npass:" << static_cast<int>(pass.kind) << ";program=";
        append_program_info(&oss, pass.programInfo);
        oss << ";shader=";
        append_matrix(&oss, pass.shaderMatrix);
        oss << ";draws=" << pass.drawCommands.size();
        for (const TessDrawCommand& command : pass.drawCommands) {
            oss << "\ncmd:";
            append_draw_command(&oss, command);
        }
    }
    return oss.str();
}

static std::string first_diff_detail(const std::string& lhs, const std::string& rhs) {
    size_t index = 0;
    const size_t limit = std::min(lhs.size(), rhs.size());
    while (index < limit && lhs[index] == rhs[index]) {
        ++index;
    }
    std::ostringstream oss;
    oss << "first diff at " << index
        << ", legacy size=" << lhs.size()
        << ", draw-plan size=" << rhs.size();
    return oss.str();
}

static TestResult compare_fill_capture(std::string name,
                                       const SkPath& path,
                                       const PatchPrepareOptions& patchOptions) {
    TessCapturePlan legacyPlan;
    TessCapturePlan drawPlan;
    std::string legacyError;
    std::string drawError;
    if (!skia_port::CapturePathTessellationPlanOriginalSkia(path,
                                                            patchOptions,
                                                            &legacyPlan,
                                                            &legacyError)) {
        return make_result(std::move(name), false, "legacy capture failed: " + legacyError);
    }
    if (!skia_port::CapturePathDrawPlanOriginalSkia(path,
                                                    make_fill_draw_options(patchOptions),
                                                    &drawPlan,
                                                    &drawError)) {
        return make_result(std::move(name), false, "draw-plan capture failed: " + drawError);
    }

    const std::string legacySignature = phase6_signature(legacyPlan);
    const std::string drawSignature = phase6_signature(drawPlan);
    const bool ok = legacySignature == drawSignature;
    return make_result(std::move(name),
                       ok,
                       ok ? "passes=" + std::to_string(legacyPlan.passes.size()) +
                                    " opKind=" + std::to_string(static_cast<int>(legacyPlan.opKind))
                          : first_diff_detail(legacySignature, drawSignature));
}

static TestResult compare_stroke_capture(std::string name,
                                         const SkPath& path,
                                         const StrokeOptions& strokeOptions,
                                         const PatchPrepareOptions& patchOptions) {
    TessCapturePlan legacyPlan;
    TessCapturePlan drawPlan;
    std::string legacyError;
    std::string drawError;
    if (!skia_port::CaptureStrokeTessellationPlanOriginalSkia(path,
                                                              strokeOptions,
                                                              patchOptions,
                                                              &legacyPlan,
                                                              &legacyError)) {
        return make_result(std::move(name), false, "legacy stroke capture failed: " + legacyError);
    }
    if (!skia_port::CapturePathDrawPlanOriginalSkia(path,
                                                    make_stroke_draw_options(strokeOptions,
                                                                             patchOptions),
                                                    &drawPlan,
                                                    &drawError)) {
        return make_result(std::move(name), false, "draw-plan stroke capture failed: " + drawError);
    }

    const std::string legacySignature = phase6_signature(legacyPlan);
    const std::string drawSignature = phase6_signature(drawPlan);
    const bool ok = legacySignature == drawSignature;
    return make_result(std::move(name),
                       ok,
                       ok ? "passes=" + std::to_string(legacyPlan.passes.size()) +
                                    " opKind=" + std::to_string(static_cast<int>(legacyPlan.opKind))
                          : first_diff_detail(legacySignature, drawSignature));
}

static SkPath make_star_path() {
    SkPathBuilder builder;
    builder.moveTo(32.0f, 4.0f)
           .lineTo(40.0f, 24.0f)
           .lineTo(60.0f, 24.0f)
           .lineTo(44.0f, 36.0f)
           .lineTo(50.0f, 58.0f)
           .lineTo(32.0f, 44.0f)
           .lineTo(14.0f, 58.0f)
           .lineTo(20.0f, 36.0f)
           .lineTo(4.0f, 24.0f)
           .lineTo(24.0f, 24.0f)
           .close();
    return builder.detach();
}

static SkPath make_large_cubic_path() {
    SkPathBuilder builder;
    builder.moveTo(0.0f, 0.0f)
           .cubicTo(120.0f, -180.0f, 280.0f, 260.0f, 420.0f, 40.0f)
           .lineTo(420.0f, 260.0f)
           .cubicTo(300.0f, 420.0f, 120.0f, 360.0f, 0.0f, 220.0f)
           .close();
    return builder.detach();
}

static SkPath make_stroke_curve_path() {
    SkPathBuilder builder;
    builder.moveTo(8.0f, 16.0f)
           .quadTo(48.0f, -12.0f, 84.0f, 20.0f)
           .cubicTo(110.0f, 44.0f, 92.0f, 88.0f, 48.0f, 84.0f)
           .lineTo(18.0f, 60.0f);
    return builder.detach();
}

static TestResult test_convex_fill_legacy_matches_draw_plan() {
    PatchPrepareOptions patchOptions = make_patch_options(
            1.0f, 1.0f, 0.0f, 0.0f, skia_port::RectF{0.0f, 0.0f, 96.0f, 96.0f}, false, true);
    const SkPath path = SkPath::Rect(SkRect::MakeLTRB(8.0f, 10.0f, 52.0f, 48.0f));
    return compare_fill_capture("convex_fill_legacy_matches_draw_plan", path, patchOptions);
}

static TestResult test_nonconvex_fill_legacy_matches_draw_plan() {
    PatchPrepareOptions patchOptions = make_patch_options(
            1.0f, 1.0f, 0.0f, 0.0f, skia_port::RectF{0.0f, 0.0f, 96.0f, 96.0f}, true, true);
    return compare_fill_capture("nonconvex_fill_legacy_matches_draw_plan",
                                make_star_path(),
                                patchOptions);
}

static TestResult test_transformed_fill_legacy_matches_draw_plan() {
    PatchPrepareOptions patchOptions = make_patch_options(
            6.0f, 5.0f, 12.0f, 18.0f, skia_port::RectF{0.0f, 0.0f, 4096.0f, 4096.0f}, false, true);
    return compare_fill_capture("transformed_fill_legacy_matches_draw_plan",
                                make_large_cubic_path(),
                                patchOptions);
}

static TestResult test_stroke_legacy_matches_draw_plan() {
    PatchPrepareOptions patchOptions = make_patch_options(
            3.0f, 3.0f, 6.0f, 4.0f, skia_port::RectF{-32.0f, -32.0f, 256.0f, 256.0f}, false, true);
    StrokeOptions strokeOptions;
    strokeOptions.width = 14.0f;
    strokeOptions.miterLimit = 6.0f;
    strokeOptions.cap = StrokeCap::kRound;
    strokeOptions.join = StrokeJoin::kBevel;
    return compare_stroke_capture("stroke_legacy_matches_draw_plan",
                                  make_stroke_curve_path(),
                                  strokeOptions,
                                  patchOptions);
}

static std::string render_summary(const std::vector<TestResult>& results) {
    size_t passCount = 0;
    for (const TestResult& result : results) {
        if (result.passed) {
            ++passCount;
        }
    }

    std::ostringstream oss;
    oss << "# Phase 6 Regression Summary\n\n";
    oss << "- Cases: " << results.size() << "\n";
    oss << "- Passed: " << passCount << "\n";
    oss << "- Failed: " << (results.size() - passCount) << "\n\n";
    oss << "| Case | Status | Detail |\n";
    oss << "| --- | --- | --- |\n";
    for (const TestResult& result : results) {
        oss << "| " << result.name << " | "
            << (result.passed ? "PASS" : "FAIL") << " | "
            << result.detail << " |\n";
    }
    return oss.str();
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<TestResult> results;
    results.push_back(test_convex_fill_legacy_matches_draw_plan());
    results.push_back(test_nonconvex_fill_legacy_matches_draw_plan());
    results.push_back(test_transformed_fill_legacy_matches_draw_plan());
    results.push_back(test_stroke_legacy_matches_draw_plan());

    const std::string summary = render_summary(results);

    if (argc >= 2 && argv[1] && argv[1][0] != '\0') {
        std::ofstream out(argv[1], std::ios::binary);
        out << summary;
    }

    bool allPassed = true;
    for (const TestResult& result : results) {
        if (!result.passed) {
            allPassed = false;
            break;
        }
    }
    return allPassed ? 0 : 1;
}
