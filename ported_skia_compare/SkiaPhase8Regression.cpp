#include "SkiaCpuMeshDrawTarget.h"
#include "SkiaPathMeshPort.h"
#include "SkiaPlanDumpIO.h"

#include "ported_skia/include/core/SkMatrix.h"
#include "ported_skia/include/core/SkPath.h"
#include "ported_skia/include/core/SkPathBuilder.h"
#include "ported_skia/include/core/SkRect.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

using skia_port::Mat3;
using skia_port::PatchBufferData;
using skia_port::PatchPrepareOptions;
using skia_port::RectF;
using skia_port::StrokeCap;
using skia_port::StrokeJoin;
using skia_port::StrokeOptions;
using skia_port::TessCapturePlan;
using skia_port::TessDrawCommand;
using skia_port::TessInstanceBufferData;
using skia_port::TessPassPlan;
using skia_port::TessPlanOpKind;
using skia_port::TessPlanPassKind;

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

static void set_scale_translate(Mat3* out, float sx, float sy, float tx, float ty) {
    if (!out) {
        return;
    }
    *out = {};
    out->v[0] = sx;
    out->v[4] = sy;
    out->v[2] = tx;
    out->v[5] = ty;
}

static SkMatrix to_sk_matrix(const Mat3& m) {
    SkScalar values[9] = {
        m.v[0], m.v[1], m.v[2],
        m.v[3], m.v[4], m.v[5],
        m.v[6], m.v[7], m.v[8],
    };
    SkMatrix out;
    out.set9(values);
    return out;
}

static PatchPrepareOptions make_patch_options(float sx,
                                              float sy,
                                              float tx,
                                              float ty,
                                              bool infinitySupport,
                                              bool vertexIDSupport) {
    PatchPrepareOptions options;
    set_scale_translate(&options.viewMatrix, sx, sy, tx, ty);
    set_scale_translate(&options.shaderMatrix, sx, sy, tx, ty);
    set_scale_translate(&options.pathMatrix, sx, sy, tx, ty);
    options.infinitySupport = infinitySupport;
    options.vertexIDSupport = vertexIDSupport;
    options.preChopCurvesIfNecessary = true;
    return options;
}

static bool draw_command_equal(const TessDrawCommand& a, const TessDrawCommand& b) {
    return a.kind == b.kind &&
           a.elementCount == b.elementCount &&
           a.baseIndex == b.baseIndex &&
           a.instanceCount == b.instanceCount &&
           a.baseInstance == b.baseInstance &&
           a.baseVertex == b.baseVertex &&
           a.boundIndexBufferBytes == b.boundIndexBufferBytes &&
           a.boundInstanceBufferBytes == b.boundInstanceBufferBytes &&
           a.boundVertexBufferBytes == b.boundVertexBufferBytes;
}

static bool patch_chunk_equal(const PatchBufferData::Chunk& a, const PatchBufferData::Chunk& b) {
    return a.basePatch == b.basePatch &&
           a.patchCount == b.patchCount &&
           a.byteOffset == b.byteOffset &&
           a.byteSize == b.byteSize;
}

static bool patch_buffer_equal(const PatchBufferData& a, const PatchBufferData& b) {
    return a.data == b.data &&
           a.chunks.size() == b.chunks.size() &&
           std::equal(a.chunks.begin(), a.chunks.end(), b.chunks.begin(), patch_chunk_equal) &&
           a.patchStrideBytes == b.patchStrideBytes &&
           a.patchCount == b.patchCount &&
           a.attribMask == b.attribMask &&
           a.preallocPatchCount == b.preallocPatchCount &&
           a.requiredResolveLevel == b.requiredResolveLevel &&
           a.maxFixedCountVertexCount == b.maxFixedCountVertexCount &&
           a.fixedVertexBufferTemplate == b.fixedVertexBufferTemplate &&
           a.fixedIndexBufferTemplate == b.fixedIndexBufferTemplate &&
           a.fixedVertexStrideBytes == b.fixedVertexStrideBytes &&
           a.fixedVertexCount == b.fixedVertexCount &&
           a.fixedIndexCount == b.fixedIndexCount;
}

static bool instance_buffer_equal(const TessInstanceBufferData& a, const TessInstanceBufferData& b) {
    return a.data == b.data &&
           a.strideBytes == b.strideBytes &&
           a.instanceCount == b.instanceCount;
}

static bool draw_command_list_equal(const std::vector<TessDrawCommand>& a,
                                    const std::vector<TessDrawCommand>& b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), draw_command_equal);
}

static bool pass_payload_equal(const TessPassPlan& a, const TessPassPlan& b) {
    return patch_buffer_equal(a.patchBuffer, b.patchBuffer) &&
           instance_buffer_equal(a.instanceBuffer, b.instanceBuffer) &&
           draw_command_list_equal(a.drawCommands, b.drawCommands);
}

static const TessPassPlan* find_consistent_pass(const TessCapturePlan& plan,
                                                TessPlanPassKind kind,
                                                std::string* detail) {
    const TessPassPlan* found = nullptr;
    for (const TessPassPlan& pass : plan.passes) {
        if (pass.kind != kind) {
            continue;
        }
        if (found) {
            if (!pass_payload_equal(*found, pass)) {
                if (detail) {
                    *detail = "multiple passes found";
                }
                return nullptr;
            }
            continue;
        }
        found = &pass;
    }
    if (!found && detail) {
        *detail = "pass not found";
    }
    return found;
}

static std::string patch_summary(const PatchBufferData& patch) {
    std::ostringstream oss;
    oss << "patches=" << patch.patchCount
        << " stride=" << patch.patchStrideBytes
        << " prealloc=" << patch.preallocPatchCount
        << " maxFixed=" << patch.maxFixedCountVertexCount
        << " fixedV=" << patch.fixedVertexBufferTemplate.size()
        << " fixedStride=" << patch.fixedVertexStrideBytes
        << " fixedCount=" << patch.fixedVertexCount;
    return oss.str();
}

static SkPath make_inverse_rect_path() {
    SkPath path = SkPath::Rect(SkRect::MakeLTRB(16.0f, 24.0f, 72.0f, 88.0f));
    path.toggleInverseFillType();
    return path;
}

static SkPath make_non_convex_curve_fill_path() {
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
    stroke.width = 11.0f;
    stroke.miterLimit = 5.0f;
    stroke.cap = StrokeCap::kRound;
    stroke.join = StrokeJoin::kRound;
    return stroke;
}

static TestResult test_bbox_fallback_matches_runtime_plan() {
    PatchPrepareOptions options = make_patch_options(1.0f, 1.0f, 0.0f, 0.0f, true, false);
    options.hasClipConservativeBounds = true;
    options.clipConservativeBounds = RectF{0.0f, 0.0f, 256.0f, 192.0f};
    const SkPath path = make_inverse_rect_path();

    TessCapturePlan helperPlan;
    std::string helperError;
    if (!skia_port::CapturePreparedPathStencilCoverOpOriginalSkia(path,
                                                                  options,
                                                                  &helperPlan,
                                                                  &helperError)) {
        return make_result("bbox_fallback_matches_runtime_plan",
                           false,
                           "helper capture failed: " + helperError);
    }

    TessCapturePlan runtimePlan;
    std::string runtimeError;
    if (!skia_port::CapturePathTessellationPlanOriginalSkia(path,
                                                            options,
                                                            &runtimePlan,
                                                            &runtimeError)) {
        return make_result("bbox_fallback_matches_runtime_plan",
                           false,
                           "runtime capture failed: " + runtimeError);
    }

    std::string detail;
    const TessPassPlan* helperPass =
            find_consistent_pass(helperPlan, TessPlanPassKind::kCoverBoundingBoxes, &detail);
    if (!helperPass) {
        return make_result("bbox_fallback_matches_runtime_plan", false, "helper " + detail);
    }
    const TessPassPlan* runtimePass =
            find_consistent_pass(runtimePlan, TessPlanPassKind::kCoverBoundingBoxes, &detail);
    if (!runtimePass) {
        return make_result("bbox_fallback_matches_runtime_plan", false, "runtime " + detail);
    }

    const bool ok = patch_buffer_equal(helperPass->patchBuffer, runtimePass->patchBuffer) &&
                    instance_buffer_equal(helperPass->instanceBuffer, runtimePass->instanceBuffer) &&
                    draw_command_list_equal(helperPass->drawCommands, runtimePass->drawCommands);
    return make_result("bbox_fallback_matches_runtime_plan",
                       ok,
                       ok ? patch_summary(helperPass->patchBuffer)
                          : "bbox fallback export drifted from runtime plan");
}

static TestResult test_hull_fallback_matches_runtime_plan() {
    PatchPrepareOptions options = make_patch_options(6.0f, 6.0f, 0.0f, 0.0f, false, false);
    options.hasClipConservativeBounds = true;
    options.clipConservativeBounds = RectF{0.0f, 0.0f, 2048.0f, 2048.0f};
    const SkPath path = make_non_convex_curve_fill_path();

    TessCapturePlan helperPlan;
    std::string helperError;
    if (!skia_port::CapturePreparedPathInnerTriangulateOpOriginalSkia(path,
                                                                      options,
                                                                      &helperPlan,
                                                                      &helperError)) {
        return make_result("hull_fallback_matches_runtime_plan",
                           false,
                           "helper capture failed: " + helperError);
    }

    TessCapturePlan runtimePlan;
    std::string runtimeError;
    if (!skia_port::CapturePathTessellationPlanOriginalSkia(path,
                                                            options,
                                                            &runtimePlan,
                                                            &runtimeError)) {
        return make_result("hull_fallback_matches_runtime_plan",
                           false,
                           "runtime capture failed: " + runtimeError);
    }
    if (runtimePlan.opKind != TessPlanOpKind::kPathInnerTriangulateOp) {
        return make_result("hull_fallback_matches_runtime_plan",
                           false,
                           "runtime opKind did not route to PathInnerTriangulateOp");
    }

    std::string detail;
    const TessPassPlan* helperPass =
            find_consistent_pass(helperPlan, TessPlanPassKind::kCoverHulls, &detail);
    if (!helperPass) {
        return make_result("hull_fallback_matches_runtime_plan", false, "helper " + detail);
    }
    const TessPassPlan* runtimePass =
            find_consistent_pass(runtimePlan, TessPlanPassKind::kCoverHulls, &detail);
    if (!runtimePass) {
        return make_result("hull_fallback_matches_runtime_plan", false, "runtime " + detail);
    }

    const bool ok = patch_buffer_equal(helperPass->patchBuffer, runtimePass->patchBuffer) &&
                    draw_command_list_equal(helperPass->drawCommands, runtimePass->drawCommands);
    return make_result("hull_fallback_matches_runtime_plan",
                       ok,
                       ok ? patch_summary(helperPass->patchBuffer)
                          : "hull fallback export drifted from runtime plan");
}

static TestResult test_stroke_fallback_matches_runtime_plan() {
    const SkPath path = make_stroke_path();
    const StrokeOptions stroke = make_round_stroke();
    const PatchPrepareOptions options = make_patch_options(2.0f, 2.0f, 4.0f, 3.0f, false, false);

    PatchBufferData helperPatch;
    std::vector<TessDrawCommand> helperDraws;
    std::string helperError;
    if (!skia_port::CaptureStrokeTessellatorPrepareOriginalSkia(path,
                                                                stroke,
                                                                to_sk_matrix(options.shaderMatrix),
                                                                to_sk_matrix(options.pathMatrix),
                                                                options.infinitySupport,
                                                                options.vertexIDSupport,
                                                                &helperPatch,
                                                                &helperDraws,
                                                                &helperError)) {
        return make_result("stroke_fallback_matches_runtime_plan",
                           false,
                           "helper capture failed: " + helperError);
    }

    TessCapturePlan runtimePlan;
    std::string runtimeError;
    if (!skia_port::CaptureStrokeTessellationPlanOriginalSkia(path,
                                                              stroke,
                                                              options,
                                                              &runtimePlan,
                                                              &runtimeError)) {
        return make_result("stroke_fallback_matches_runtime_plan",
                           false,
                           "runtime capture failed: " + runtimeError);
    }

    std::string detail;
    const TessPassPlan* runtimePass =
            find_consistent_pass(runtimePlan, TessPlanPassKind::kStrokePatches, &detail);
    if (!runtimePass) {
        return make_result("stroke_fallback_matches_runtime_plan", false, "runtime " + detail);
    }

    const bool ok = patch_buffer_equal(helperPatch, runtimePass->patchBuffer) &&
                    draw_command_list_equal(helperDraws, runtimePass->drawCommands);
    return make_result("stroke_fallback_matches_runtime_plan",
                       ok,
                       ok ? patch_summary(helperPatch)
                          : "helper(" + patch_summary(helperPatch) + "), runtime(" +
                                    patch_summary(runtimePass->patchBuffer) + ")");
}

static TestResult test_fallback_buffers_survive_dump_roundtrip() {
    std::vector<TessCapturePlan> plans;

    PatchPrepareOptions bboxOptions = make_patch_options(1.0f, 1.0f, 0.0f, 0.0f, true, false);
    bboxOptions.hasClipConservativeBounds = true;
    bboxOptions.clipConservativeBounds = RectF{0.0f, 0.0f, 256.0f, 192.0f};
    TessCapturePlan bboxPlan;
    std::string error;
    if (!skia_port::CapturePathTessellationPlanOriginalSkia(make_inverse_rect_path(),
                                                            bboxOptions,
                                                            &bboxPlan,
                                                            &error)) {
        return make_result("fallback_buffers_survive_dump_roundtrip",
                           false,
                           "bbox plan capture failed: " + error);
    }
    plans.push_back(bboxPlan);

    PatchPrepareOptions hullOptions = make_patch_options(6.0f, 6.0f, 0.0f, 0.0f, false, false);
    hullOptions.hasClipConservativeBounds = true;
    hullOptions.clipConservativeBounds = RectF{0.0f, 0.0f, 2048.0f, 2048.0f};
    TessCapturePlan hullPlan;
    error.clear();
    if (!skia_port::CapturePathTessellationPlanOriginalSkia(make_non_convex_curve_fill_path(),
                                                            hullOptions,
                                                            &hullPlan,
                                                            &error)) {
        return make_result("fallback_buffers_survive_dump_roundtrip",
                           false,
                           "hull plan capture failed: " + error);
    }
    plans.push_back(hullPlan);

    const StrokeOptions stroke = make_round_stroke();
    const PatchPrepareOptions strokeOptions = make_patch_options(2.0f, 2.0f, 4.0f, 3.0f, false, false);
    TessCapturePlan strokePlan;
    error.clear();
    if (!skia_port::CaptureStrokeTessellationPlanOriginalSkia(make_stroke_path(),
                                                              stroke,
                                                              strokeOptions,
                                                              &strokePlan,
                                                              &error)) {
        return make_result("fallback_buffers_survive_dump_roundtrip",
                           false,
                           "stroke plan capture failed: " + error);
    }
    plans.push_back(strokePlan);

    const std::string dumpPath = "phase8_roundtrip.planbin";
    error.clear();
    if (!skia_port::WritePlanDumpFile(dumpPath, plans, &error)) {
        return make_result("fallback_buffers_survive_dump_roundtrip",
                           false,
                           "write dump failed: " + error);
    }

    std::vector<TessCapturePlan> roundTripPlans;
    error.clear();
    if (!skia_port::ReadPlanDumpFile(dumpPath, &roundTripPlans, &error)) {
        std::remove(dumpPath.c_str());
        return make_result("fallback_buffers_survive_dump_roundtrip",
                           false,
                           "read dump failed: " + error);
    }
    std::remove(dumpPath.c_str());

    if (roundTripPlans.size() != plans.size()) {
        return make_result("fallback_buffers_survive_dump_roundtrip",
                           false,
                           "roundtrip plan count changed");
    }

    const TessPassPlan* bboxOriginal =
            find_consistent_pass(plans[0], TessPlanPassKind::kCoverBoundingBoxes, nullptr);
    const TessPassPlan* bboxRoundTrip =
            find_consistent_pass(roundTripPlans[0], TessPlanPassKind::kCoverBoundingBoxes, nullptr);
    const TessPassPlan* hullOriginal =
            find_consistent_pass(plans[1], TessPlanPassKind::kCoverHulls, nullptr);
    const TessPassPlan* hullRoundTrip =
            find_consistent_pass(roundTripPlans[1], TessPlanPassKind::kCoverHulls, nullptr);
    const TessPassPlan* strokeOriginal =
            find_consistent_pass(plans[2], TessPlanPassKind::kStrokePatches, nullptr);
    const TessPassPlan* strokeRoundTrip =
            find_consistent_pass(roundTripPlans[2], TessPlanPassKind::kStrokePatches, nullptr);

    const bool ok = bboxOriginal && bboxRoundTrip &&
                    hullOriginal && hullRoundTrip &&
                    strokeOriginal && strokeRoundTrip &&
                    patch_buffer_equal(bboxOriginal->patchBuffer, bboxRoundTrip->patchBuffer) &&
                    patch_buffer_equal(hullOriginal->patchBuffer, hullRoundTrip->patchBuffer) &&
                    patch_buffer_equal(strokeOriginal->patchBuffer, strokeRoundTrip->patchBuffer);
    return make_result("fallback_buffers_survive_dump_roundtrip",
                       ok,
                       ok ? "bbox/hull/stroke fallback bytes survived roundtrip"
                          : "fallback bytes changed across dump roundtrip");
}

static std::string render_summary(const std::vector<TestResult>& results) {
    size_t passCount = 0;
    for (const TestResult& result : results) {
        if (result.passed) {
            ++passCount;
        }
    }

    std::ostringstream oss;
    oss << "# Phase 8 Regression Summary\n\n";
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
    results.push_back(test_bbox_fallback_matches_runtime_plan());
    results.push_back(test_hull_fallback_matches_runtime_plan());
    results.push_back(test_stroke_fallback_matches_runtime_plan());
    results.push_back(test_fallback_buffers_survive_dump_roundtrip());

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
