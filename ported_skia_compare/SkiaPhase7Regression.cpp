#include "SkiaCpuMeshDrawTarget.h"
#include "SkiaPathMeshPort.h"

#include "ported_skia/include/core/SkMatrix.h"
#include "ported_skia/include/core/SkPath.h"
#include "ported_skia/include/core/SkPathBuilder.h"

#include "ported_skia/src/gpu/tessellate/FixedCountBufferUtils.h"
#include "ported_skia/src/gpu/tessellate/Tessellation.h"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

using skia_port::AAMode;
using skia_port::Mat3;
using skia_port::PatchBufferData;
using skia_port::PatchPrepareOptions;
using skia_port::PathDrawOptions;
using skia_port::StrokeCap;
using skia_port::StrokeJoin;
using skia_port::StrokeOptions;
using skia_port::TessCapturePlan;
using skia_port::TessDrawCommand;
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
                                              bool infinitySupport) {
    PatchPrepareOptions options;
    set_matrix(&options.viewMatrix, sx, sy, tx, ty);
    set_matrix(&options.shaderMatrix, sx, sy, tx, ty);
    set_matrix(&options.pathMatrix, sx, sy, tx, ty);
    options.infinitySupport = infinitySupport;
    options.vertexIDSupport = true;
    options.preChopCurvesIfNecessary = true;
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

static bool patch_buffer_core_equal(const PatchBufferData& a, const PatchBufferData& b) {
    return a.data == b.data &&
           a.chunks.size() == b.chunks.size() &&
           std::equal(a.chunks.begin(), a.chunks.end(), b.chunks.begin(), patch_chunk_equal) &&
           a.patchStrideBytes == b.patchStrideBytes &&
           a.patchCount == b.patchCount &&
           a.attribMask == b.attribMask &&
           a.requiredResolveLevel == b.requiredResolveLevel &&
           a.maxFixedCountVertexCount == b.maxFixedCountVertexCount &&
           a.fixedVertexBufferTemplate == b.fixedVertexBufferTemplate &&
           a.fixedIndexBufferTemplate == b.fixedIndexBufferTemplate &&
           a.fixedVertexStrideBytes == b.fixedVertexStrideBytes &&
           a.fixedVertexCount == b.fixedVertexCount &&
           a.fixedIndexCount == b.fixedIndexCount;
}

static bool draw_command_list_equal(const std::vector<TessDrawCommand>& a,
                                    const std::vector<TessDrawCommand>& b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), draw_command_equal);
}

static std::string patch_core_summary(const PatchBufferData& patch) {
    std::ostringstream oss;
    oss << "patches=" << patch.patchCount
        << " stride=" << patch.patchStrideBytes
        << " attribMask=" << patch.attribMask
        << " chunks=" << patch.chunks.size()
        << " draws.maxVertices=" << patch.maxFixedCountVertexCount
        << " fixedV=" << patch.fixedVertexBufferTemplate.size()
        << " fixedI=" << patch.fixedIndexBufferTemplate.size();
    return oss.str();
}

static bool extract_reference_stroke_export(const TessCapturePlan& plan,
                                            PatchBufferData* outPatch,
                                            std::vector<TessDrawCommand>* outDraws,
                                            std::string* detail) {
    if (plan.opKind != TessPlanOpKind::kStrokeTessellateOp) {
        if (detail) {
            *detail = "unexpected opKind";
        }
        return false;
    }

    const TessPassPlan* reference = nullptr;
    for (const TessPassPlan& pass : plan.passes) {
        if (pass.kind != TessPlanPassKind::kStrokePatches) {
            continue;
        }
        if (!reference) {
            reference = &pass;
            continue;
        }
        if (!patch_buffer_core_equal(reference->patchBuffer, pass.patchBuffer) ||
            !draw_command_list_equal(reference->drawCommands, pass.drawCommands)) {
            if (detail) {
                *detail = "stroke passes disagreed on patch/draw export";
            }
            return false;
        }
    }

    if (!reference) {
        if (detail) {
            *detail = "no stroke pass found";
        }
        return false;
    }

    if (outPatch) {
        *outPatch = reference->patchBuffer;
    }
    if (outDraws) {
        *outDraws = reference->drawCommands;
    }
    return true;
}

static SkPath make_line_path() {
    SkPathBuilder builder;
    builder.moveTo(4.0f, 8.0f).lineTo(64.0f, 28.0f);
    return builder.detach();
}

static SkPath make_cubic_path() {
    SkPathBuilder builder;
    builder.moveTo(0.0f, 0.0f)
           .cubicTo(40.0f, -20.0f, 80.0f, 60.0f, 120.0f, 12.0f)
           .quadTo(140.0f, 48.0f, 88.0f, 84.0f)
           .lineTo(30.0f, 40.0f);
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

static StrokeOptions make_bevel_stroke() {
    StrokeOptions stroke;
    stroke.width = 9.0f;
    stroke.miterLimit = 5.0f;
    stroke.cap = StrokeCap::kSquare;
    stroke.join = StrokeJoin::kBevel;
    return stroke;
}

static TestResult compare_stroke_prepare_with_runtime_plan(std::string name,
                                                           const SkPath& path,
                                                           const StrokeOptions& strokeOptions,
                                                           const PatchPrepareOptions& patchOptions) {
    PatchBufferData helperPatch;
    std::vector<TessDrawCommand> helperDraws;
    std::string helperError;
    if (!skia_port::CaptureStrokeTessellatorPrepareOriginalSkia(path,
                                                                strokeOptions,
                                                                to_sk_matrix(patchOptions.shaderMatrix),
                                                                to_sk_matrix(patchOptions.pathMatrix),
                                                                patchOptions.infinitySupport,
                                                                &helperPatch,
                                                                &helperDraws,
                                                                &helperError)) {
        return make_result(std::move(name), false, "helper capture failed: " + helperError);
    }

    TessCapturePlan plan;
    std::string planError;
    if (!skia_port::CapturePathDrawPlanOriginalSkia(path,
                                                    make_stroke_draw_options(strokeOptions,
                                                                             patchOptions),
                                                    &plan,
                                                    &planError)) {
        return make_result(std::move(name), false, "runtime plan capture failed: " + planError);
    }

    PatchBufferData referencePatch;
    std::vector<TessDrawCommand> referenceDraws;
    std::string detail;
    if (!extract_reference_stroke_export(plan, &referencePatch, &referenceDraws, &detail)) {
        return make_result(std::move(name), false, detail);
    }

    const bool ok = patch_buffer_core_equal(helperPatch, referencePatch) &&
                    draw_command_list_equal(helperDraws, referenceDraws);
    return make_result(std::move(name),
                       ok,
                       ok ? patch_core_summary(helperPatch)
                          : "helper export drifted from runtime plan");
}

static TestResult test_line_stroke_prepare_matches_runtime_plan() {
    return compare_stroke_prepare_with_runtime_plan(
            "line_stroke_prepare_matches_runtime_plan",
            make_line_path(),
            make_round_stroke(),
            make_patch_options(1.0f, 1.0f, 0.0f, 0.0f, true));
}

static TestResult test_cubic_stroke_prepare_matches_runtime_plan() {
    return compare_stroke_prepare_with_runtime_plan(
            "cubic_stroke_prepare_matches_runtime_plan",
            make_cubic_path(),
            make_bevel_stroke(),
            make_patch_options(2.0f, 2.0f, 6.0f, 4.0f, false));
}

static TestResult test_stroke_layout_uses_real_patch_attribs() {
    PatchBufferData patch;
    std::vector<TessDrawCommand> draws;
    std::string error;
    const PatchPrepareOptions patchOptions = make_patch_options(1.0f, 1.0f, 0.0f, 0.0f, false);
    if (!skia_port::CaptureStrokeTessellatorPrepareOriginalSkia(make_cubic_path(),
                                                                make_round_stroke(),
                                                                to_sk_matrix(patchOptions.shaderMatrix),
                                                                to_sk_matrix(patchOptions.pathMatrix),
                                                                patchOptions.infinitySupport,
                                                                &patch,
                                                                &draws,
                                                                &error)) {
        return make_result("stroke_layout_uses_real_patch_attribs",
                           false,
                           "helper capture failed: " + error);
    }

    const uint32_t expectedAttribMask =
            static_cast<uint32_t>(skgpu::tess::PatchAttribs::kJoinControlPoint |
                                  skgpu::tess::PatchAttribs::kExplicitCurveType);
    const uint32_t expectedStride =
            static_cast<uint32_t>(skgpu::tess::PatchStride(
                    skgpu::tess::PatchAttribs::kJoinControlPoint |
                    skgpu::tess::PatchAttribs::kExplicitCurveType));
    const bool ok = patch.attribMask == expectedAttribMask &&
                    patch.patchStrideBytes == expectedStride &&
                    patch.fixedIndexBufferTemplate.empty() &&
                    patch.fixedIndexCount == 0;
    return make_result("stroke_layout_uses_real_patch_attribs",
                       ok,
                       ok ? patch_core_summary(patch)
                          : "attribMask/stride/index-template did not match upstream stroke layout");
}

static TestResult test_stroke_prealloc_matches_fixed_count_heuristic() {
    PatchBufferData patch;
    std::vector<TessDrawCommand> draws;
    std::string error;
    const SkPath path = make_cubic_path();
    const PatchPrepareOptions patchOptions = make_patch_options(1.0f, 1.0f, 0.0f, 0.0f, true);
    if (!skia_port::CaptureStrokeTessellatorPrepareOriginalSkia(path,
                                                                make_round_stroke(),
                                                                to_sk_matrix(patchOptions.shaderMatrix),
                                                                to_sk_matrix(patchOptions.pathMatrix),
                                                                patchOptions.infinitySupport,
                                                                &patch,
                                                                &draws,
                                                                &error)) {
        return make_result("stroke_prealloc_matches_fixed_count_heuristic",
                           false,
                           "helper capture failed: " + error);
    }

    const uint32_t expected =
            static_cast<uint32_t>(skgpu::tess::FixedCountStrokes::PreallocCount(path.countVerbs()));
    const bool ok = patch.preallocPatchCount == expected;
    return make_result("stroke_prealloc_matches_fixed_count_heuristic",
                       ok,
                       ok ? "prealloc=" + std::to_string(patch.preallocPatchCount)
                          : "expected prealloc=" + std::to_string(expected) +
                                    " got=" + std::to_string(patch.preallocPatchCount));
}

static std::string render_summary(const std::vector<TestResult>& results) {
    size_t passCount = 0;
    for (const TestResult& result : results) {
        if (result.passed) {
            ++passCount;
        }
    }

    std::ostringstream oss;
    oss << "# Phase 7 Regression Summary\n\n";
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
    results.push_back(test_line_stroke_prepare_matches_runtime_plan());
    results.push_back(test_cubic_stroke_prepare_matches_runtime_plan());
    results.push_back(test_stroke_layout_uses_real_patch_attribs());
    results.push_back(test_stroke_prealloc_matches_fixed_count_heuristic());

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
