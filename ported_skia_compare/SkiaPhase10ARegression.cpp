#include "SkiaGpuOracle.h"
#include "SkiaSvgPathLoader.h"

#include "ported_skia/include/core/SkPath.h"
#include "ported_skia/include/core/SkPathBuilder.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

using skia_port::AAMode;
using skia_port::GpuInputDump;
using skia_port::GpuProbeDump;
using skia_port::GpuProbePassDump;
using skia_port::GpuProbeRecord;
using skia_port::Mat3;
using skia_port::PatchPrepareOptions;
using skia_port::PathDrawOptions;
using skia_port::StrokeCap;
using skia_port::StrokeJoin;
using skia_port::StrokeOptions;
using skia_port::TessCapturePlan;
using skia_port::TessPlanPassKind;

struct TestResult {
    std::string name;
    bool passed = false;
    std::string detail;
};

static TestResult make_result(std::string name, bool passed, std::string detail) {
    return TestResult{std::move(name), passed, std::move(detail)};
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

static PatchPrepareOptions make_patch_options(float width, float height) {
    PatchPrepareOptions options;
    set_matrix(&options.viewMatrix, 1.0f, 1.0f, 0.0f, 0.0f);
    set_matrix(&options.shaderMatrix, 1.0f, 1.0f, 0.0f, 0.0f);
    set_matrix(&options.pathMatrix, 1.0f, 1.0f, 0.0f, 0.0f);
    options.hasClipConservativeBounds = true;
    options.clipConservativeBounds = {0.0f, 0.0f, width, height};
    options.vertexIDSupport = false;
    options.infinitySupport = false;
    return options;
}

static SkPath make_fill_path() {
    SkPathBuilder builder;
    builder.moveTo(0.0f, 0.0f)
           .lineTo(220.0f, 0.0f)
           .cubicTo(120.0f, 20.0f, 110.0f, 220.0f, 220.0f, 180.0f)
           .lineTo(0.0f, 180.0f)
           .close();
    return builder.detach();
}

static SkPath make_stroke_path() {
    SkPathBuilder builder;
    builder.moveTo(12.0f, 16.0f)
           .cubicTo(84.0f, -20.0f, 112.0f, 120.0f, 170.0f, 28.0f)
           .quadTo(220.0f, 50.0f, 140.0f, 120.0f)
           .lineTo(48.0f, 80.0f);
    return builder.detach();
}

static StrokeOptions make_stroke_options() {
    StrokeOptions stroke;
    stroke.width = 12.0f;
    stroke.miterLimit = 4.0f;
    stroke.cap = StrokeCap::kRound;
    stroke.join = StrokeJoin::kMiter;
    return stroke;
}

static StrokeOptions make_dashed_stroke_options() {
    StrokeOptions stroke = make_stroke_options();
    stroke.dashArray = {18.0f, 9.0f, 6.0f, 9.0f};
    stroke.dashOffset = 4.0f;
    return stroke;
}

static std::filesystem::path example_source_dir() {
#ifdef SKIA_EXAMPLE_ROOT
    const std::filesystem::path configuredRoot(SKIA_EXAMPLE_ROOT);
    if (std::filesystem::exists(configuredRoot / "spaces.svg")) {
        return configuredRoot;
    }
#endif

    const std::filesystem::path filePath(__FILE__);
    const std::filesystem::path sourceDir = filePath.parent_path();
    if (!sourceDir.empty() && std::filesystem::exists(sourceDir / "spaces.svg")) {
        return sourceDir;
    }

    const std::filesystem::path exampleDir = sourceDir.parent_path();
    if (!exampleDir.empty() && std::filesystem::exists(exampleDir / "spaces.svg")) {
        return exampleDir;
    }

    const std::filesystem::path cwd = std::filesystem::current_path();
    if (std::filesystem::exists(cwd / "example" / "spaces.svg")) {
        return cwd / "example";
    }
    if (std::filesystem::exists(cwd / "spaces.svg")) {
        return cwd;
    }

    return exampleDir.empty() ? sourceDir : exampleDir;
}

static std::filesystem::path compare_source_dir() {
#ifdef SKIA_COMPARE_ROOT
    const std::filesystem::path configuredRoot(SKIA_COMPARE_ROOT);
    if (std::filesystem::exists(configuredRoot / "phase1_cases")) {
        return configuredRoot;
    }
#endif

    const std::filesystem::path filePath(__FILE__);
    const std::filesystem::path sourceDir = filePath.parent_path();
    if (!sourceDir.empty() && std::filesystem::exists(sourceDir / "phase1_cases")) {
        return sourceDir;
    }
    const std::filesystem::path exampleDir = example_source_dir();
    if (!exampleDir.empty() &&
        std::filesystem::exists(exampleDir / "ported_skia_compare" / "phase1_cases")) {
        return exampleDir / "ported_skia_compare";
    }
    return sourceDir;
}

static std::string spaces_svg_path() {
    return (example_source_dir() / "spaces.svg").string();
}

static std::string phase1_case_path(const char* fileName) {
    return (compare_source_dir() / "phase1_cases" / fileName).string();
}

static std::string primitive_marker_style_combo_svg_path() {
    return phase1_case_path("primitive_marker_style_combo.svg");
}

static std::string primitive_marker_transform_combo_svg_path() {
    return phase1_case_path("primitive_marker_transform_combo.svg");
}

static std::string primitive_marker_dash_combo_svg_path() {
    return phase1_case_path("primitive_marker_dash_combo.svg");
}

static bool compute_svg_bounds(const std::vector<skia_port::SvgFillShape>& fillShapes,
                               const std::vector<skia_port::SvgStrokePath>& strokePaths,
                               float* minX,
                               float* minY,
                               float* maxX,
                               float* maxY) {
    if (!minX || !minY || !maxX || !maxY) {
        return false;
    }
    *minX = std::numeric_limits<float>::max();
    *minY = std::numeric_limits<float>::max();
    *maxX = -std::numeric_limits<float>::max();
    *maxY = -std::numeric_limits<float>::max();
    bool hasAny = false;

    for (const auto& shape : fillShapes) {
        const SkRect bounds = shape.skPath.getBounds();
        if (bounds.isEmpty()) {
            continue;
        }
        *minX = std::min(*minX, bounds.left());
        *minY = std::min(*minY, bounds.top());
        *maxX = std::max(*maxX, bounds.right());
        *maxY = std::max(*maxY, bounds.bottom());
        hasAny = true;
    }
    for (const auto& stroke : strokePaths) {
        const SkRect bounds = stroke.skPath.getBounds();
        if (bounds.isEmpty()) {
            continue;
        }
        *minX = std::min(*minX, bounds.left());
        *minY = std::min(*minY, bounds.top());
        *maxX = std::max(*maxX, bounds.right());
        *maxY = std::max(*maxY, bounds.bottom());
        hasAny = true;
    }
    return hasAny;
}

static skia_port::StrokeCap to_stroke_cap(skia_port::SvgLineCap cap) {
    switch (cap) {
        case skia_port::SvgLineCap::kRound:
            return skia_port::StrokeCap::kRound;
        case skia_port::SvgLineCap::kSquare:
            return skia_port::StrokeCap::kSquare;
        case skia_port::SvgLineCap::kButt:
        default:
            return skia_port::StrokeCap::kButt;
    }
}

static skia_port::StrokeJoin to_stroke_join(skia_port::SvgLineJoin join) {
    switch (join) {
        case skia_port::SvgLineJoin::kRound:
            return skia_port::StrokeJoin::kRound;
        case skia_port::SvgLineJoin::kBevel:
            return skia_port::StrokeJoin::kBevel;
        case skia_port::SvgLineJoin::kMiter:
        default:
            return skia_port::StrokeJoin::kMiter;
    }
}

static bool capture_spaces_svg_plans(std::vector<TessCapturePlan>* outPlans, std::string* error) {
    if (!outPlans) {
        if (error) {
            *error = "spaces capture output is null";
        }
        return false;
    }
    outPlans->clear();

    std::vector<skia_port::SvgFillShape> fillShapes;
    std::vector<skia_port::SvgStrokePath> strokePaths;
    const std::string svgPath = spaces_svg_path();
    if (!skia_port::LoadSvgFileToFillShapes(svgPath, &fillShapes, error) ||
        !skia_port::LoadSvgFileToStrokePaths(svgPath, &strokePaths, error)) {
        return false;
    }

    float minX = 0.0f;
    float minY = 0.0f;
    float maxX = 0.0f;
    float maxY = 0.0f;
    if (!compute_svg_bounds(fillShapes, strokePaths, &minX, &minY, &maxX, &maxY)) {
        if (error) {
            *error = "spaces.svg produced no source bounds";
        }
        return false;
    }

    constexpr float kViewportWidth = 1024.0f;
    constexpr float kViewportHeight = 768.0f;
    const float width = std::max(maxX - minX, 1e-6f);
    const float height = std::max(maxY - minY, 1e-6f);
    const float scale = 1.6f / std::max(width, height);
    const float aspectScaleX = kViewportHeight / kViewportWidth;
    const float cx = (minX + maxX) * 0.5f;
    const float cy = (minY + maxY) * 0.5f;
    const float sxNdc = scale * aspectScaleX;
    const float syNdc = scale;
    const float txNdc = -cx * sxNdc;
    const float tyNdc = -cy * syNdc;
    const float sxDev = sxNdc * (0.5f * kViewportWidth);
    const float syDev = syNdc * (0.5f * kViewportHeight);
    const float txDev = (txNdc + 1.0f) * (0.5f * kViewportWidth);
    const float tyDev = (tyNdc + 1.0f) * (0.5f * kViewportHeight);

    PathDrawOptions fillOptions;
    set_matrix(&fillOptions.patchOptions.viewMatrix, sxDev, syDev, txDev, tyDev);
    set_matrix(&fillOptions.patchOptions.shaderMatrix, sxDev, syDev, txDev, tyDev);
    set_matrix(&fillOptions.patchOptions.pathMatrix, sxDev, syDev, txDev, tyDev);
    fillOptions.patchOptions.hasClipConservativeBounds = true;
    fillOptions.patchOptions.clipConservativeBounds = {0.0f, 0.0f, kViewportWidth, kViewportHeight};
    fillOptions.patchOptions.infinitySupport = false;
    fillOptions.patchOptions.vertexIDSupport = true;
    fillOptions.patchOptions.preChopCurvesIfNecessary = true;
    fillOptions.aaType = AAMode::kNone;

    outPlans->reserve(fillShapes.size() + strokePaths.size());
    for (const auto& shape : fillShapes) {
        TessCapturePlan plan;
        if (!skia_port::CapturePathDrawPlanOriginalSkia(shape.skPath, fillOptions, &plan, error)) {
            return false;
        }
        plan.color[0] = shape.r;
        plan.color[1] = shape.g;
        plan.color[2] = shape.b;
        plan.color[3] = shape.a;
        outPlans->push_back(std::move(plan));
    }
    for (const auto& stroke : strokePaths) {
        PathDrawOptions strokeOptions = fillOptions;
        strokeOptions.isStroke = true;
        strokeOptions.strokeOptions.width = stroke.width;
        strokeOptions.strokeOptions.miterLimit = stroke.miterLimit;
        strokeOptions.strokeOptions.cap = to_stroke_cap(stroke.lineCap);
        strokeOptions.strokeOptions.join = to_stroke_join(stroke.lineJoin);
        strokeOptions.strokeOptions.dashArray = stroke.dashArray;
        strokeOptions.strokeOptions.dashOffset = stroke.dashOffset;

        TessCapturePlan plan;
        if (!skia_port::CapturePathDrawPlanOriginalSkia(
                    stroke.skPath, strokeOptions, &plan, error)) {
            return false;
        }
        plan.color[0] = stroke.r;
        plan.color[1] = stroke.g;
        plan.color[2] = stroke.b;
        plan.color[3] = stroke.a;
        outPlans->push_back(std::move(plan));
    }
    return true;
}

static bool capture_svg_plans(const std::string& svgPath,
                              uint32_t viewportWidth,
                              uint32_t viewportHeight,
                              std::vector<TessCapturePlan>* outPlans,
                              std::string* error) {
    if (!outPlans) {
        if (error) {
            *error = "svg capture output is null";
        }
        return false;
    }
    outPlans->clear();

    std::vector<skia_port::SvgFillShape> fillShapes;
    std::vector<skia_port::SvgStrokePath> strokePaths;
    if (!skia_port::LoadSvgFileToFillShapes(svgPath, &fillShapes, error) ||
        !skia_port::LoadSvgFileToStrokePaths(svgPath, &strokePaths, error)) {
        return false;
    }

    float minX = 0.0f;
    float minY = 0.0f;
    float maxX = 0.0f;
    float maxY = 0.0f;
    if (!compute_svg_bounds(fillShapes, strokePaths, &minX, &minY, &maxX, &maxY)) {
        if (error) {
            *error = "svg produced no source bounds";
        }
        return false;
    }

    const float width = std::max(maxX - minX, 1e-6f);
    const float height = std::max(maxY - minY, 1e-6f);
    const float scale = 1.6f / std::max(width, height);
    const float aspectScaleX = static_cast<float>(viewportHeight) / static_cast<float>(viewportWidth);
    const float cx = (minX + maxX) * 0.5f;
    const float cy = (minY + maxY) * 0.5f;
    const float sxNdc = scale * aspectScaleX;
    const float syNdc = scale;
    const float txNdc = -cx * sxNdc;
    const float tyNdc = -cy * syNdc;
    const float sxDev = sxNdc * (0.5f * viewportWidth);
    const float syDev = syNdc * (0.5f * viewportHeight);
    const float txDev = (txNdc + 1.0f) * (0.5f * viewportWidth);
    const float tyDev = (tyNdc + 1.0f) * (0.5f * viewportHeight);

    PathDrawOptions fillOptions;
    set_matrix(&fillOptions.patchOptions.viewMatrix, sxDev, syDev, txDev, tyDev);
    set_matrix(&fillOptions.patchOptions.shaderMatrix, sxDev, syDev, txDev, tyDev);
    set_matrix(&fillOptions.patchOptions.pathMatrix, sxDev, syDev, txDev, tyDev);
    fillOptions.patchOptions.hasClipConservativeBounds = true;
    fillOptions.patchOptions.clipConservativeBounds = {
            0.0f, 0.0f, static_cast<float>(viewportWidth), static_cast<float>(viewportHeight)};
    fillOptions.patchOptions.infinitySupport = false;
    fillOptions.patchOptions.vertexIDSupport = true;
    fillOptions.patchOptions.preChopCurvesIfNecessary = true;
    fillOptions.aaType = AAMode::kNone;

    outPlans->reserve(fillShapes.size() + strokePaths.size());
    for (const auto& shape : fillShapes) {
        TessCapturePlan plan;
        if (!skia_port::CapturePathDrawPlanOriginalSkia(shape.skPath, fillOptions, &plan, error)) {
            return false;
        }
        plan.color[0] = shape.r;
        plan.color[1] = shape.g;
        plan.color[2] = shape.b;
        plan.color[3] = shape.a;
        outPlans->push_back(std::move(plan));
    }
    for (const auto& stroke : strokePaths) {
        PathDrawOptions strokeOptions = fillOptions;
        strokeOptions.isStroke = true;
        strokeOptions.strokeOptions.width = stroke.width;
        strokeOptions.strokeOptions.miterLimit = stroke.miterLimit;
        strokeOptions.strokeOptions.cap = to_stroke_cap(stroke.lineCap);
        strokeOptions.strokeOptions.join = to_stroke_join(stroke.lineJoin);
        strokeOptions.strokeOptions.dashArray = stroke.dashArray;
        strokeOptions.strokeOptions.dashOffset = stroke.dashOffset;

        TessCapturePlan plan;
        if (!skia_port::CapturePathDrawPlanOriginalSkia(stroke.skPath, strokeOptions, &plan, error)) {
            return false;
        }
        plan.color[0] = stroke.r;
        plan.color[1] = stroke.g;
        plan.color[2] = stroke.b;
        plan.color[3] = stroke.a;
        outPlans->push_back(std::move(plan));
    }
    return true;
}

static bool capture_fill_plan(TessCapturePlan* outPlan, std::string* error) {
    PathDrawOptions options;
    options.patchOptions = make_patch_options(512.0f, 384.0f);
    options.aaType = AAMode::kNone;
    return skia_port::CapturePathDrawPlanOriginalSkia(make_fill_path(), options, outPlan, error);
}

static bool capture_fill_plan_msaa(TessCapturePlan* outPlan, std::string* error) {
    PathDrawOptions options;
    options.patchOptions = make_patch_options(512.0f, 384.0f);
    options.aaType = AAMode::kMSAA;
    return skia_port::CapturePathDrawPlanOriginalSkia(make_fill_path(), options, outPlan, error);
}

static bool capture_stroke_plan(TessCapturePlan* outPlan, std::string* error) {
    PathDrawOptions options;
    options.isStroke = true;
    options.strokeOptions = make_stroke_options();
    options.patchOptions = make_patch_options(512.0f, 384.0f);
    options.aaType = AAMode::kNone;
    return skia_port::CapturePathDrawPlanOriginalSkia(make_stroke_path(), options, outPlan, error);
}

static bool capture_stroke_plan_msaa(TessCapturePlan* outPlan, std::string* error) {
    PathDrawOptions options;
    options.isStroke = true;
    options.strokeOptions = make_stroke_options();
    options.patchOptions = make_patch_options(512.0f, 384.0f);
    options.aaType = AAMode::kMSAA;
    return skia_port::CapturePathDrawPlanOriginalSkia(make_stroke_path(), options, outPlan, error);
}

static bool capture_dashed_stroke_plan(TessCapturePlan* outPlan, std::string* error) {
    PathDrawOptions options;
    options.isStroke = true;
    options.strokeOptions = make_dashed_stroke_options();
    options.patchOptions = make_patch_options(512.0f, 384.0f);
    options.aaType = AAMode::kNone;
    return skia_port::CapturePathDrawPlanOriginalSkia(make_stroke_path(), options, outPlan, error);
}

static const TessCapturePlan* first_plan_with_pass(const std::vector<TessCapturePlan>& plans,
                                                   TessPlanPassKind kind) {
    for (const TessCapturePlan& plan : plans) {
        for (const auto& pass : plan.passes) {
            if (pass.kind == kind) {
                return &plan;
            }
        }
    }
    return nullptr;
}

static const GpuProbePassDump* first_probe_pass_with_kind(const GpuProbeDump& dump,
                                                          TessPlanPassKind kind) {
    const uint32_t encodedKind = static_cast<uint32_t>(kind);
    for (const auto& shape : dump.shapes) {
        for (const auto& pass : shape.passes) {
            if (pass.info.passKind == encodedKind) {
                return &pass;
            }
        }
    }
    return nullptr;
}

static const GpuProbePassDump* first_fill_probe_pass(const GpuProbeDump& dump) {
    static constexpr TessPlanPassKind kFillKinds[] = {
            TessPlanPassKind::kStencilCurvePatches,
            TessPlanPassKind::kStencilWedgePatches,
            TessPlanPassKind::kStencilFanTriangles,
            TessPlanPassKind::kFillFanTriangles,
            TessPlanPassKind::kCoverHulls,
            TessPlanPassKind::kCoverBoundingBoxes,
    };
    for (TessPlanPassKind kind : kFillKinds) {
        if (const GpuProbePassDump* pass = first_probe_pass_with_kind(dump, kind)) {
            return pass;
        }
    }
    return nullptr;
}

static const GpuProbeRecord* first_valid_record_with_flags(const GpuProbePassDump* pass,
                                                           uint32_t requiredFlags) {
    if (!pass) {
        return nullptr;
    }
    for (const auto& record : pass->records) {
        if (record.valid != 0 && (record.payloadFlags & requiredFlags) == requiredFlags) {
            return &record;
        }
    }
    return nullptr;
}

static const GpuProbeRecord* first_valid_record_with_flags_and_min_resolve(
        const GpuProbePassDump* pass,
        uint32_t requiredFlags,
        float minResolveLevel) {
    if (!pass) {
        return nullptr;
    }
    for (const auto& record : pass->records) {
        if (record.valid != 0 &&
            (record.payloadFlags & requiredFlags) == requiredFlags &&
            record.resolveLevel >= minResolveLevel) {
            return &record;
        }
    }
    return nullptr;
}

static uint32_t max_plan_num_samples(const TessCapturePlan& plan) {
    uint32_t maxSamples = 1;
    for (const auto& pass : plan.passes) {
        maxSamples = std::max(maxSamples, std::max(pass.programInfo.numSamples, 1u));
    }
    return maxSamples;
}

static TestResult test_gpu_input_dump_has_expected_buffers() {
    std::vector<TessCapturePlan> plans;
    std::string error;
    TessCapturePlan fillPlan;
    TessCapturePlan strokePlan;
    if (!capture_fill_plan(&fillPlan, &error) || !capture_stroke_plan(&strokePlan, &error)) {
        return make_result("gpu_input_dump_has_expected_buffers", false, error);
    }
    plans.push_back(fillPlan);
    plans.push_back(strokePlan);

    GpuInputDump dump;
    if (!skia_port::BuildGpuInputDump(plans, 512, 384, &dump, &error)) {
        return make_result("gpu_input_dump_has_expected_buffers", false, error);
    }

    size_t totalVertexBytes = 0;
    size_t totalInstanceBytes = 0;
    size_t totalPasses = 0;
    for (const auto& shape : dump.shapes) {
        totalPasses += shape.passes.size();
        for (const auto& pass : shape.passes) {
            totalVertexBytes += pass.vertexBytes.size();
            totalInstanceBytes += pass.instanceBytes.size();
        }
    }
    const bool ok = dump.shapes.size() == 2 &&
                    totalPasses >= 2 &&
                    totalVertexBytes > 0 &&
                    totalInstanceBytes > 0;
    std::ostringstream oss;
    oss << "shapes=" << dump.shapes.size()
        << " passes=" << totalPasses
        << " vertexBytes=" << totalVertexBytes
        << " instanceBytes=" << totalInstanceBytes;
    return make_result("gpu_input_dump_has_expected_buffers", ok, oss.str());
}

static TestResult test_gpu_probe_dump_emits_valid_records() {
    std::vector<TessCapturePlan> plans;
    std::string error;
    TessCapturePlan fillPlan;
    TessCapturePlan strokePlan;
    if (!capture_fill_plan(&fillPlan, &error) || !capture_stroke_plan(&strokePlan, &error)) {
        return make_result("gpu_probe_dump_emits_valid_records", false, error);
    }
    plans.push_back(fillPlan);
    plans.push_back(strokePlan);

    GpuProbeDump dump;
    if (!skia_port::RunGpuProbeDump(plans, 512, 384, &dump, &error)) {
        return make_result("gpu_probe_dump_emits_valid_records", false, error);
    }

    size_t validRecords = 0;
    size_t totalRecords = 0;
    for (const auto& shape : dump.shapes) {
        for (const auto& pass : shape.passes) {
            totalRecords += pass.records.size();
            for (const auto& record : pass.records) {
                if (record.valid != 0) {
                    ++validRecords;
                }
            }
        }
    }
    const bool ok = !dump.shapes.empty() && totalRecords > 0 && validRecords > 0;
    std::ostringstream oss;
    oss << "shapes=" << dump.shapes.size()
        << " totalRecords=" << totalRecords
        << " validRecords=" << validRecords;
    return make_result("gpu_probe_dump_emits_valid_records", ok, oss.str());
}

static TestResult test_gpu_probe_dump_has_enhanced_payloads() {
    std::vector<TessCapturePlan> plans;
    std::string error;
    TessCapturePlan fillPlan;
    TessCapturePlan strokePlan;
    if (!capture_fill_plan(&fillPlan, &error) || !capture_stroke_plan(&strokePlan, &error)) {
        return make_result("gpu_probe_dump_has_enhanced_payloads", false, error);
    }
    plans.push_back(fillPlan);
    plans.push_back(strokePlan);

    GpuProbeDump dump;
    if (!skia_port::RunGpuProbeDump(plans, 512, 384, &dump, &error)) {
        return make_result("gpu_probe_dump_has_enhanced_payloads", false, error);
    }

    const uint32_t fillFlags = skia_port::kGpuProbeHasLocalCoord |
                               skia_port::kGpuProbeHasDeviceCoord |
                               skia_port::kGpuProbeHasResolveLevel |
                               skia_port::kGpuProbeHasCurveType |
                               skia_port::kGpuProbeHasParametricT;
    const uint32_t strokeFlags = skia_port::kGpuProbeHasLocalCoord |
                                 skia_port::kGpuProbeHasDeviceCoord |
                                 skia_port::kGpuProbeHasResolveLevel |
                                 skia_port::kGpuProbeHasEdgeID |
                                 skia_port::kGpuProbeHasCurveType |
                                 skia_port::kGpuProbeHasTangent |
                                 skia_port::kGpuProbeHasNormal |
                                 skia_port::kGpuProbeHasStrokeOutset |
                                 skia_port::kGpuProbeHasMiterExtent |
                                 skia_port::kGpuProbeHasParametricT;
    const GpuProbePassDump* fillPass =
            first_probe_pass_with_kind(dump, TessPlanPassKind::kStencilCurvePatches);
    if (!fillPass) {
        fillPass = first_probe_pass_with_kind(dump, TessPlanPassKind::kStencilWedgePatches);
    }
    const GpuProbePassDump* strokePass =
            first_probe_pass_with_kind(dump, TessPlanPassKind::kStrokePatches);
    const GpuProbeRecord* fillRecord =
            first_valid_record_with_flags_and_min_resolve(fillPass, fillFlags, 0.0f);
    if (!fillRecord) {
        fillRecord = first_valid_record_with_flags(fillPass, fillFlags);
    }
    const GpuProbeRecord* strokeRecord = first_valid_record_with_flags(strokePass, strokeFlags);
    const float tangentLen2 = strokeRecord
            ? (strokeRecord->tangent[0] * strokeRecord->tangent[0] +
               strokeRecord->tangent[1] * strokeRecord->tangent[1])
            : 0.0f;
    const float normalLen2 = strokeRecord
            ? (strokeRecord->normal[0] * strokeRecord->normal[0] +
               strokeRecord->normal[1] * strokeRecord->normal[1])
            : 0.0f;
    const bool ok = fillRecord != nullptr && strokeRecord != nullptr &&
                    fillRecord->resolveLevel >= 0.0f &&
                    strokeRecord->resolveLevel >= 0.0f &&
                    tangentLen2 > 0.0f &&
                    normalLen2 > 0.0f &&
                    strokeRecord->parametricT >= 0.0f &&
                    strokeRecord->parametricT <= 1.0f &&
                    strokeRecord->miterExtent >= 1.0f;
    std::ostringstream oss;
    oss << "fillFlags=" << (fillRecord ? fillRecord->payloadFlags : 0)
        << " strokeFlags=" << (strokeRecord ? strokeRecord->payloadFlags : 0)
        << " fillResolve=" << (fillRecord ? fillRecord->resolveLevel : -1.0f)
        << " strokeResolve=" << (strokeRecord ? strokeRecord->resolveLevel : -1.0f)
        << " strokeEdgeID=" << (strokeRecord ? strokeRecord->edgeID : 0.0f)
        << " strokeMiter=" << (strokeRecord ? strokeRecord->miterExtent : 0.0f)
        << " strokeT=" << (strokeRecord ? strokeRecord->parametricT : -1.0f);
    return make_result("gpu_probe_dump_has_enhanced_payloads", ok, oss.str());
}

static TestResult test_gpu_oracle_files_write() {
    std::vector<TessCapturePlan> plans;
    std::string error;
    TessCapturePlan fillPlan;
    if (!capture_fill_plan(&fillPlan, &error)) {
        return make_result("gpu_oracle_files_write", false, error);
    }
    plans.push_back(fillPlan);

    GpuInputDump inputDump;
    GpuProbeDump probeDump;
    if (!skia_port::BuildGpuInputDump(plans, 320, 240, &inputDump, &error) ||
        !skia_port::RunGpuProbeDump(plans, 320, 240, &probeDump, &error)) {
        return make_result("gpu_oracle_files_write", false, error);
    }

    const std::string inputPath =
            "E:\\skia\\example\\build\\phase10a_regression\\Debug\\phase10a_gpuinput.bin";
    const std::string probePath =
            "E:\\skia\\example\\build\\phase10a_regression\\Debug\\phase10a_gpuprobe.bin";
    if (!skia_port::WriteGpuInputDumpFile(inputPath, inputDump, &error) ||
        !skia_port::WriteGpuProbeDumpFile(probePath, probeDump, &error)) {
        return make_result("gpu_oracle_files_write", false, error);
    }

    std::ifstream input(inputPath, std::ios::binary | std::ios::ate);
    std::ifstream probe(probePath, std::ios::binary | std::ios::ate);
    const auto inputSize = input.is_open() ? input.tellg() : std::streampos(0);
    const auto probeSize = probe.is_open() ? probe.tellg() : std::streampos(0);
    const bool ok = input.is_open() && probe.is_open() &&
                    inputSize > std::streampos(8) && probeSize > std::streampos(8);
    std::ostringstream oss;
    oss << "inputSize=" << static_cast<long long>(inputSize)
        << " probeSize=" << static_cast<long long>(probeSize);
    return make_result("gpu_oracle_files_write", ok, oss.str());
}

static TestResult test_gpu_oracle_supports_dashed_stroke_plan() {
    TessCapturePlan dashedStrokePlan;
    std::string error;
    if (!capture_dashed_stroke_plan(&dashedStrokePlan, &error)) {
        return make_result("gpu_oracle_supports_dashed_stroke_plan", false, error);
    }

    std::vector<TessCapturePlan> plans;
    plans.push_back(std::move(dashedStrokePlan));

    GpuInputDump inputDump;
    if (!skia_port::BuildGpuInputDump(plans, 512, 384, &inputDump, &error)) {
        return make_result("gpu_oracle_supports_dashed_stroke_plan", false, error);
    }

    GpuProbeDump probeDump;
    if (!skia_port::RunGpuProbeDump(plans, 512, 384, &probeDump, &error)) {
        return make_result("gpu_oracle_supports_dashed_stroke_plan", false, error);
    }

    const TessCapturePlan* strokePlan =
            first_plan_with_pass(plans, TessPlanPassKind::kStrokePatches);
    const GpuProbePassDump* strokePass =
            first_probe_pass_with_kind(probeDump, TessPlanPassKind::kStrokePatches);
    const uint32_t strokeFlags = skia_port::kGpuProbeHasLocalCoord |
                                 skia_port::kGpuProbeHasDeviceCoord |
                                 skia_port::kGpuProbeHasResolveLevel |
                                 skia_port::kGpuProbeHasEdgeID |
                                 skia_port::kGpuProbeHasCurveType |
                                 skia_port::kGpuProbeHasTangent |
                                 skia_port::kGpuProbeHasNormal |
                                 skia_port::kGpuProbeHasStrokeOutset |
                                 skia_port::kGpuProbeHasMiterExtent |
                                 skia_port::kGpuProbeHasParametricT;
    const GpuProbeRecord* strokeRecord = first_valid_record_with_flags(strokePass, strokeFlags);

    size_t instanceBytes = 0;
    size_t vertexBytes = 0;
    size_t passCount = 0;
    for (const auto& shape : inputDump.shapes) {
        passCount += shape.passes.size();
        for (const auto& pass : shape.passes) {
            instanceBytes += pass.instanceBytes.size();
            vertexBytes += pass.vertexBytes.size();
        }
    }

    const bool ok = strokePlan != nullptr &&
                    strokePass != nullptr &&
                    strokeRecord != nullptr &&
                    passCount > 0 &&
                    instanceBytes > 0 &&
                    vertexBytes > 0;
    std::ostringstream oss;
    oss << "passes=" << passCount
        << " instanceBytes=" << instanceBytes
        << " vertexBytes=" << vertexBytes
        << " strokeResolve=" << (strokeRecord ? strokeRecord->resolveLevel : -1.0f)
        << " strokeEdgeID=" << (strokeRecord ? strokeRecord->edgeID : -1.0f);
    return make_result("gpu_oracle_supports_dashed_stroke_plan", ok, oss.str());
}

static TestResult test_gpu_oracle_supports_msaa_fill_and_stroke_plans() {
    TessCapturePlan fillPlan;
    TessCapturePlan strokePlan;
    std::string error;
    if (!capture_fill_plan_msaa(&fillPlan, &error) || !capture_stroke_plan_msaa(&strokePlan, &error)) {
        return make_result("gpu_oracle_supports_msaa_fill_and_stroke_plans", false, error);
    }

    std::vector<TessCapturePlan> plans;
    plans.push_back(fillPlan);
    plans.push_back(strokePlan);

    GpuInputDump inputDump;
    if (!skia_port::BuildGpuInputDump(plans, 512, 384, &inputDump, &error)) {
        return make_result("gpu_oracle_supports_msaa_fill_and_stroke_plans", false, error);
    }

    GpuProbeDump probeDump;
    if (!skia_port::RunGpuProbeDump(plans, 512, 384, &probeDump, &error)) {
        return make_result("gpu_oracle_supports_msaa_fill_and_stroke_plans", false, error);
    }

    const GpuProbePassDump* fillPass = first_fill_probe_pass(probeDump);
    const GpuProbePassDump* strokePass =
            first_probe_pass_with_kind(probeDump, TessPlanPassKind::kStrokePatches);

    size_t validRecords = 0;
    for (const auto& shape : probeDump.shapes) {
        for (const auto& pass : shape.passes) {
            for (const auto& record : pass.records) {
                if (record.valid != 0) {
                    ++validRecords;
                }
            }
        }
    }

    const uint32_t fillSamples = max_plan_num_samples(fillPlan);
    const uint32_t strokeSamples = max_plan_num_samples(strokePlan);
    const bool ok = fillSamples >= 4 &&
                    strokeSamples >= 4 &&
                    fillPass != nullptr &&
                    strokePass != nullptr &&
                    validRecords > 0;
    std::ostringstream oss;
    oss << "fillSamples=" << fillSamples
        << " strokeSamples=" << strokeSamples
        << " validRecords=" << validRecords
        << " fillPasses=" << (fillPass ? fillPass->records.size() : 0)
        << " strokePasses=" << (strokePass ? strokePass->records.size() : 0);
    return make_result("gpu_oracle_supports_msaa_fill_and_stroke_plans", ok, oss.str());
}

static TestResult test_spaces_svg_gpu_oracle_keeps_middleout_bbox_and_stroke_passes_alive() {
    std::vector<TessCapturePlan> plans;
    std::string error;
    if (!capture_spaces_svg_plans(&plans, &error)) {
        return make_result("spaces_svg_gpu_oracle_keeps_middleout_bbox_and_stroke_passes_alive",
                           false,
                           error);
    }

    GpuProbeDump probeDump;
    if (!skia_port::RunGpuProbeDump(plans, 1024, 768, &probeDump, &error)) {
        return make_result("spaces_svg_gpu_oracle_keeps_middleout_bbox_and_stroke_passes_alive",
                           false,
                           error);
    }

    size_t wedgePasses = 0;
    size_t bboxPasses = 0;
    size_t strokePasses = 0;
    size_t validWedgePasses = 0;
    size_t validBBoxPasses = 0;
    size_t validStrokePasses = 0;
    size_t totalValidRecords = 0;
    const GpuProbeRecord* wedgeRecord = nullptr;

    const uint32_t wedgeFlags = skia_port::kGpuProbeHasLocalCoord |
                                skia_port::kGpuProbeHasDeviceCoord |
                                skia_port::kGpuProbeHasResolveLevel |
                                skia_port::kGpuProbeHasCurveType |
                                skia_port::kGpuProbeHasParametricT;

    for (const auto& shape : probeDump.shapes) {
        for (const auto& pass : shape.passes) {
            bool hasValid = false;
            for (const auto& record : pass.records) {
                if (record.valid != 0) {
                    ++totalValidRecords;
                    hasValid = true;
                    if (!wedgeRecord &&
                        pass.info.passKind ==
                                static_cast<uint32_t>(TessPlanPassKind::kStencilWedgePatches) &&
                        (record.payloadFlags & wedgeFlags) == wedgeFlags) {
                        wedgeRecord = &record;
                    }
                }
            }

            if (pass.info.passKind ==
                static_cast<uint32_t>(TessPlanPassKind::kStencilWedgePatches)) {
                ++wedgePasses;
                if (hasValid) {
                    ++validWedgePasses;
                }
            } else if (pass.info.passKind ==
                       static_cast<uint32_t>(TessPlanPassKind::kCoverBoundingBoxes)) {
                ++bboxPasses;
                if (hasValid) {
                    ++validBBoxPasses;
                }
            } else if (pass.info.passKind ==
                       static_cast<uint32_t>(TessPlanPassKind::kStrokePatches)) {
                ++strokePasses;
                if (hasValid) {
                    ++validStrokePasses;
                }
            }
        }
    }

    const bool ok = plans.size() == 179 &&
                    wedgePasses == 169 &&
                    bboxPasses == 157 &&
                    strokePasses == 20 &&
                    validWedgePasses == wedgePasses &&
                    validBBoxPasses == bboxPasses &&
                    validStrokePasses == strokePasses &&
                    wedgeRecord != nullptr &&
                    totalValidRecords > 2000;
    std::ostringstream oss;
    oss << "plans=" << plans.size()
        << " wedgePasses=" << wedgePasses
        << " bboxPasses=" << bboxPasses
        << " strokePasses=" << strokePasses
        << " validWedge=" << validWedgePasses
        << " validBBox=" << validBBoxPasses
        << " validStroke=" << validStrokePasses
        << " totalValidRecords=" << totalValidRecords
        << " wedgeFlags=" << (wedgeRecord ? wedgeRecord->payloadFlags : 0);
    return make_result("spaces_svg_gpu_oracle_keeps_middleout_bbox_and_stroke_passes_alive",
                       ok,
                       oss.str());
}

static bool pass_has_valid_records(const GpuProbePassDump& pass) {
    for (const auto& record : pass.records) {
        if (record.valid != 0) {
            return true;
        }
    }
    return false;
}

static bool is_fill_like_pass(uint32_t passKind) {
    return passKind == static_cast<uint32_t>(TessPlanPassKind::kStencilCurvePatches) ||
           passKind == static_cast<uint32_t>(TessPlanPassKind::kStencilWedgePatches) ||
           passKind == static_cast<uint32_t>(TessPlanPassKind::kStencilFanTriangles) ||
           passKind == static_cast<uint32_t>(TessPlanPassKind::kFillFanTriangles) ||
           passKind == static_cast<uint32_t>(TessPlanPassKind::kCoverHulls) ||
           passKind == static_cast<uint32_t>(TessPlanPassKind::kCoverBoundingBoxes);
}

static TestResult test_marker_style_combo_gpu_oracle_keeps_fill_and_stroke_records_alive() {
    std::vector<TessCapturePlan> plans;
    std::string error;
    if (!capture_svg_plans(primitive_marker_style_combo_svg_path(), 384, 192, &plans, &error)) {
        return make_result("marker_style_combo_gpu_oracle_keeps_fill_and_stroke_records_alive",
                           false,
                           error);
    }

    GpuProbeDump probeDump;
    if (!skia_port::RunGpuProbeDump(plans, 384, 192, &probeDump, &error)) {
        return make_result("marker_style_combo_gpu_oracle_keeps_fill_and_stroke_records_alive",
                           false,
                           error);
    }

    size_t validFillPasses = 0;
    size_t validStrokePasses = 0;
    size_t totalValidRecords = 0;
    for (const auto& shape : probeDump.shapes) {
        for (const auto& pass : shape.passes) {
            bool hasValid = false;
            for (const auto& record : pass.records) {
                if (record.valid != 0) {
                    ++totalValidRecords;
                    hasValid = true;
                }
            }
            if (!hasValid) {
                continue;
            }
            if (pass.info.passKind == static_cast<uint32_t>(TessPlanPassKind::kStrokePatches)) {
                ++validStrokePasses;
            } else if (is_fill_like_pass(pass.info.passKind)) {
                ++validFillPasses;
            }
        }
    }

    const bool ok = plans.size() == 3 &&
                    probeDump.shapes.size() == 3 &&
                    validFillPasses >= 1 &&
                    validStrokePasses >= 2 &&
                    totalValidRecords > 0;
    std::ostringstream oss;
    oss << "plans=" << plans.size()
        << " shapes=" << probeDump.shapes.size()
        << " validFillPasses=" << validFillPasses
        << " validStrokePasses=" << validStrokePasses
        << " totalValidRecords=" << totalValidRecords;
    return make_result("marker_style_combo_gpu_oracle_keeps_fill_and_stroke_records_alive",
                       ok,
                       oss.str());
}

static TestResult test_marker_transform_combo_gpu_oracle_keeps_transformed_marker_fill_alive() {
    std::vector<TessCapturePlan> plans;
    std::string error;
    if (!capture_svg_plans(primitive_marker_transform_combo_svg_path(), 384, 192, &plans, &error)) {
        return make_result("marker_transform_combo_gpu_oracle_keeps_transformed_marker_fill_alive",
                           false,
                           error);
    }

    GpuProbeDump probeDump;
    if (!skia_port::RunGpuProbeDump(plans, 384, 192, &probeDump, &error)) {
        return make_result("marker_transform_combo_gpu_oracle_keeps_transformed_marker_fill_alive",
                           false,
                           error);
    }

    size_t validFillPasses = 0;
    size_t validStrokePasses = 0;
    size_t totalValidRecords = 0;
    for (const auto& shape : probeDump.shapes) {
        for (const auto& pass : shape.passes) {
            if (!pass_has_valid_records(pass)) {
                continue;
            }
            for (const auto& record : pass.records) {
                if (record.valid != 0) {
                    ++totalValidRecords;
                }
            }
            if (pass.info.passKind == static_cast<uint32_t>(TessPlanPassKind::kStrokePatches)) {
                ++validStrokePasses;
            } else if (is_fill_like_pass(pass.info.passKind)) {
                ++validFillPasses;
            }
        }
    }

    const bool ok = plans.size() == 2 &&
                    probeDump.shapes.size() == 2 &&
                    validFillPasses >= 1 &&
                    (validFillPasses + validStrokePasses) >= 2 &&
                    totalValidRecords > 0;
    std::ostringstream oss;
    oss << "plans=" << plans.size()
        << " shapes=" << probeDump.shapes.size()
        << " validFillPasses=" << validFillPasses
        << " validStrokePasses=" << validStrokePasses
        << " totalValidRecords=" << totalValidRecords;
    return make_result("marker_transform_combo_gpu_oracle_keeps_transformed_marker_fill_alive",
                       ok,
                       oss.str());
}

static TestResult test_marker_dash_combo_gpu_oracle_keeps_dash_stroke_and_marker_fills_alive() {
    std::vector<TessCapturePlan> plans;
    std::string error;
    if (!capture_svg_plans(primitive_marker_dash_combo_svg_path(), 384, 192, &plans, &error)) {
        return make_result("marker_dash_combo_gpu_oracle_keeps_dash_stroke_and_marker_fills_alive",
                           false,
                           error);
    }

    GpuProbeDump probeDump;
    if (!skia_port::RunGpuProbeDump(plans, 384, 192, &probeDump, &error)) {
        return make_result("marker_dash_combo_gpu_oracle_keeps_dash_stroke_and_marker_fills_alive",
                           false,
                           error);
    }

    size_t validFillPasses = 0;
    size_t validStrokePasses = 0;
    size_t totalValidRecords = 0;
    for (const auto& shape : probeDump.shapes) {
        for (const auto& pass : shape.passes) {
            if (!pass_has_valid_records(pass)) {
                continue;
            }
            for (const auto& record : pass.records) {
                if (record.valid != 0) {
                    ++totalValidRecords;
                }
            }
            if (pass.info.passKind == static_cast<uint32_t>(TessPlanPassKind::kStrokePatches)) {
                ++validStrokePasses;
            } else if (is_fill_like_pass(pass.info.passKind)) {
                ++validFillPasses;
            }
        }
    }

    const bool ok = plans.size() == 4 &&
                    probeDump.shapes.size() == 4 &&
                    validFillPasses >= 3 &&
                    validStrokePasses >= 1 &&
                    totalValidRecords > 0;
    std::ostringstream oss;
    oss << "plans=" << plans.size()
        << " shapes=" << probeDump.shapes.size()
        << " validFillPasses=" << validFillPasses
        << " validStrokePasses=" << validStrokePasses
        << " totalValidRecords=" << totalValidRecords;
    return make_result("marker_dash_combo_gpu_oracle_keeps_dash_stroke_and_marker_fills_alive",
                       ok,
                       oss.str());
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

    out << "# Phase 10A Regression Summary\n\n";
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
        std::fprintf(stderr, "usage: %s <summary-path>\n",
                     argc > 0 ? argv[0] : "SkiaPhase10ARegression");
        return 2;
    }

    const std::vector<TestResult> results = {
        test_gpu_input_dump_has_expected_buffers(),
        test_gpu_probe_dump_emits_valid_records(),
        test_gpu_probe_dump_has_enhanced_payloads(),
        test_gpu_oracle_files_write(),
        test_gpu_oracle_supports_dashed_stroke_plan(),
        test_gpu_oracle_supports_msaa_fill_and_stroke_plans(),
        test_spaces_svg_gpu_oracle_keeps_middleout_bbox_and_stroke_passes_alive(),
        test_marker_style_combo_gpu_oracle_keeps_fill_and_stroke_records_alive(),
        test_marker_transform_combo_gpu_oracle_keeps_transformed_marker_fill_alive(),
        test_marker_dash_combo_gpu_oracle_keeps_dash_stroke_and_marker_fills_alive(),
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
