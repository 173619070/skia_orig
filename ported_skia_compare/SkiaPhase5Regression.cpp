#include "SkiaPathMeshPort.h"
#include "SkiaCpuGpuBuffers.h"
#include "SkiaCpuOpFlushState.h"
#include "SkiaSimpleHardClip.h"
#include "SkiaSvgPathLoader.h"
#include "SkiaVkTessPlanExecutor.h"

#include "ported_skia/include/core/SkPath.h"
#include "ported_skia/include/core/SkRect.h"
#include "ported_skia/include/gpu/ganesh/GrDirectContext.h"
#include "ported_skia/include/gpu/ganesh/GrRecordingContext.h"
#include "ported_skia/include/private/gpu/ganesh/GrTypesPriv.h"
#include "ported_skia/src/gpu/SkBackingFit.h"
#include "ported_skia/src/gpu/ganesh/GrAppliedClip.h"
#include "ported_skia/src/gpu/ganesh/GrCaps.h"
#include "ported_skia/src/gpu/ganesh/GrClip.h"
#include "ported_skia/src/gpu/ganesh/GrDirectContextPriv.h"
#include "ported_skia/src/gpu/ganesh/GrGeometryProcessor.h"
#include "ported_skia/src/gpu/ganesh/GrPipeline.h"
#include "ported_skia/src/gpu/ganesh/GrProgramInfo.h"
#include "ported_skia/src/gpu/ganesh/GrStencilSettings.h"
#include "ported_skia/src/gpu/ganesh/GrSurfaceProxy.h"
#include "ported_skia/src/gpu/ganesh/GrSurfaceProxyView.h"
#include "ported_skia/src/gpu/ganesh/GrThreadSafeCache.h"
#include "ported_skia/src/gpu/ganesh/GrUserStencilSettings.h"
#include "ported_skia/src/gpu/ganesh/SurfaceDrawContext.h"
#include "ported_skia/src/gpu/ganesh/geometry/GrStyledShape.h"
#include "ported_skia/src/gpu/ganesh/ops/PathStencilCoverOp.h"
#include "ported_skia/src/gpu/ganesh/ops/PathTessellateOp.h"
#include "ported_skia/src/gpu/ganesh/ops/TessellationPathRenderer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <filesystem>
#include <sstream>
#include <string>
#include <limits>
#include <utility>
#include <vector>

namespace {

using skia_port::CpuOpFlushState;
using skia_port::CpuResourceProvider;
using skgpu::ganesh::PathRenderer;
using skgpu::ganesh::PathStencilCoverOp;
using skgpu::ganesh::PathTessellateOp;
using skgpu::ganesh::TessellationPathRenderer;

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

static bool nearly_equal(float a, float b) {
    return SkScalarNearlyEqual(a, b);
}

static bool rect_nearly_equal(const SkRect& a, const SkRect& b) {
    return nearly_equal(a.left(), b.left()) &&
           nearly_equal(a.top(), b.top()) &&
           nearly_equal(a.right(), b.right()) &&
           nearly_equal(a.bottom(), b.bottom());
}

static bool irect_equal(const SkIRect& a, const SkIRect& b) {
    return a.left() == b.left() &&
           a.top() == b.top() &&
           a.right() == b.right() &&
           a.bottom() == b.bottom();
}

static std::string rect_to_string(const SkRect& rect) {
    std::ostringstream oss;
    oss << "[" << rect.left() << ", " << rect.top() << ", "
        << rect.right() << ", " << rect.bottom() << "]";
    return oss.str();
}

static std::string irect_to_string(const SkIRect& rect) {
    std::ostringstream oss;
    oss << "[" << rect.left() << ", " << rect.top() << ", "
        << rect.right() << ", " << rect.bottom() << "]";
    return oss.str();
}

static GrCaps make_caps() {
    GrShaderCaps shaderCaps;
    shaderCaps.fInfinitySupport = true;
    shaderCaps.fVertexIDSupport = true;
    return GrCaps(shaderCaps);
}

static SkPath make_inverse_rect_path(const SkRect& rect) {
    SkPath path = SkPath::Rect(rect);
    path.setFillType(SkPathFillType::kInverseWinding);
    return path;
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
    const std::filesystem::path parentDir = sourceDir.parent_path();
    if (!parentDir.empty() && std::filesystem::exists(parentDir / "spaces.svg")) {
        return parentDir;
    }

    const std::filesystem::path cwd = std::filesystem::current_path();
    if (std::filesystem::exists(cwd / "example" / "spaces.svg")) {
        return cwd / "example";
    }
    if (std::filesystem::exists(cwd / "spaces.svg")) {
        return cwd;
    }

    return parentDir.empty() ? sourceDir : parentDir;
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

static std::string phase1_case_path(const char* fileName) {
    return (compare_source_dir() / "phase1_cases" / fileName).string();
}

static std::string spaces_svg_path() {
    return (example_source_dir() / "spaces.svg").string();
}

static std::string primitive_line_marker_end_svg_path() {
    return phase1_case_path("primitive_line_marker_end.svg");
}

static std::string primitive_line_marker_viewbox_stroke_svg_path() {
    return phase1_case_path("primitive_line_marker_viewbox_stroke.svg");
}

static std::string primitive_marker_inherit_fill_stroke_svg_path() {
    return phase1_case_path("primitive_marker_inherit_fill_stroke.svg");
}

static std::string primitive_marker_orient_variants_svg_path() {
    return phase1_case_path("primitive_marker_orient_variants.svg");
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

static std::string primitive_path_curve_marker_mid_svg_path() {
    return phase1_case_path("primitive_path_curve_marker_mid.svg");
}

static std::string primitive_path_closed_marker_mid_svg_path() {
    return phase1_case_path("primitive_path_closed_marker_mid.svg");
}

static std::string primitive_path_arc_mixed_marker_mid_svg_path() {
    return phase1_case_path("primitive_path_arc_mixed_marker_mid.svg");
}

static std::string primitive_path_relative_marker_mid_svg_path() {
    return phase1_case_path("primitive_path_relative_marker_mid.svg");
}

static std::string primitive_path_multicontour_marker_svg_path() {
    return phase1_case_path("primitive_path_multicontour_marker.svg");
}

static std::string primitive_path_closed_all_markers_svg_path() {
    return phase1_case_path("primitive_path_closed_all_markers.svg");
}

static std::string primitive_path_relative_arc_multicontour_marker_svg_path() {
    return phase1_case_path("primitive_path_relative_arc_multicontour_marker.svg");
}

static void set_patch_matrix(skia_port::Mat3* out, float sx, float sy, float tx, float ty) {
    if (!out) {
        return;
    }
    *out = {};
    out->v[0] = sx;
    out->v[4] = sy;
    out->v[2] = tx;
    out->v[5] = ty;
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

static bool capture_spaces_svg_plans(std::vector<skia_port::SvgFillShape>* outFillShapes,
                                     std::vector<skia_port::SvgStrokePath>* outStrokePaths,
                                     std::vector<skia_port::TessCapturePlan>* outPlans,
                                     std::string* error) {
    if (!outFillShapes || !outStrokePaths || !outPlans) {
        if (error) {
            *error = "spaces capture outputs are null";
        }
        return false;
    }

    outFillShapes->clear();
    outStrokePaths->clear();
    outPlans->clear();

    const std::string svgPath = spaces_svg_path();
    if (!skia_port::LoadSvgFileToFillShapes(svgPath, outFillShapes, error) ||
        !skia_port::LoadSvgFileToStrokePaths(svgPath, outStrokePaths, error)) {
        return false;
    }

    float minX = 0.0f;
    float minY = 0.0f;
    float maxX = 0.0f;
    float maxY = 0.0f;
    if (!compute_svg_bounds(*outFillShapes, *outStrokePaths, &minX, &minY, &maxX, &maxY)) {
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

    skia_port::PatchPrepareOptions patchOptions;
    set_patch_matrix(&patchOptions.viewMatrix, sxDev, syDev, txDev, tyDev);
    set_patch_matrix(&patchOptions.shaderMatrix, sxDev, syDev, txDev, tyDev);
    set_patch_matrix(&patchOptions.pathMatrix, sxDev, syDev, txDev, tyDev);
    patchOptions.hasClipConservativeBounds = true;
    patchOptions.clipConservativeBounds = {0.0f, 0.0f, kViewportWidth, kViewportHeight};
    patchOptions.infinitySupport = false;
    patchOptions.vertexIDSupport = true;
    patchOptions.preChopCurvesIfNecessary = true;

    skia_port::PathDrawOptions fillOptions;
    fillOptions.patchOptions = patchOptions;
    fillOptions.aaType = skia_port::AAMode::kNone;
    outPlans->reserve(outFillShapes->size() + outStrokePaths->size());

    for (const auto& shape : *outFillShapes) {
        skia_port::TessCapturePlan plan;
        if (!skia_port::CapturePathDrawPlanOriginalSkia(shape.skPath, fillOptions, &plan, error)) {
            return false;
        }
        plan.color[0] = shape.r;
        plan.color[1] = shape.g;
        plan.color[2] = shape.b;
        plan.color[3] = shape.a;
        outPlans->push_back(std::move(plan));
    }

    for (const auto& stroke : *outStrokePaths) {
        skia_port::PathDrawOptions strokeOptions = fillOptions;
        strokeOptions.isStroke = true;
        strokeOptions.strokeOptions.width = stroke.width;
        strokeOptions.strokeOptions.miterLimit = stroke.miterLimit;
        strokeOptions.strokeOptions.cap = to_stroke_cap(stroke.lineCap);
        strokeOptions.strokeOptions.join = to_stroke_join(stroke.lineJoin);
        strokeOptions.strokeOptions.dashArray = stroke.dashArray;
        strokeOptions.strokeOptions.dashOffset = stroke.dashOffset;

        skia_port::TessCapturePlan plan;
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

static PathRenderer::CanDrawPath make_can_draw_args(PathRenderer::CanDrawPathArgs* args,
                                                    const GrStyledShape& shape,
                                                    const SkMatrix& viewMatrix,
                                                    const SkIRect& clipBounds,
                                                    const GrCaps& caps,
                                                    const GrSurfaceDrawContext& sdc) {
    args->fShape = &shape;
    args->fViewMatrix = &viewMatrix;
    args->fClipConservativeBounds = &clipBounds;
    args->fAAType = GrAAType::kNone;
    args->fHasUserStencilSettings = false;
    args->fCaps = &caps;
    args->fProxy = sdc.asRenderTargetProxy();
    args->fSurfaceProps = &sdc.surfaceProps();
    return PathRenderer::CanDrawPath::kYes;
}

static TestResult test_renderer_support_respects_caps() {
    GrCaps caps = make_caps();
    const bool defaultSupported = TessellationPathRenderer::IsSupported(caps);

    caps.setDrawInstancedSupport(false);
    const bool noInstancing = TessellationPathRenderer::IsSupported(caps);

    caps.setDrawInstancedSupport(true);
    caps.setAvoidStencilBuffers(true);
    const bool avoidStencil = TessellationPathRenderer::IsSupported(caps);

    caps.setAvoidStencilBuffers(false);
    caps.setDisableTessellationPathRenderer(true);
    const bool disabled = TessellationPathRenderer::IsSupported(caps);

    const bool ok = defaultSupported && !noInstancing && !avoidStencil && !disabled;
    return make_result("renderer_support_respects_caps",
                       ok,
                       ok ? "IsSupported matched drawInstanced/avoidStencil/disable gates"
                          : "TessellationPathRenderer::IsSupported no longer followed caps gates");
}

static TestResult test_render_target_proxy_stencil_gate() {
    GrCaps caps = make_caps();
    GrRenderTargetProxy proxy(64, 32, 1);

    const bool base = proxy.canUseStencil(caps);

    caps.setAvoidStencilBuffers(true);
    const bool avoidStencil = proxy.canUseStencil(caps);

    caps.setAvoidStencilBuffers(false);
    proxy.setWrapsVkSecondaryCB(true);
    const bool wrapsSecondary = proxy.canUseStencil(caps);

    proxy.setWrapsVkSecondaryCB(false);
    proxy.setCanUseStencil(false);
    const bool explicitBlock = proxy.canUseStencil(caps);

    const bool ok = base && !avoidStencil && !wrapsSecondary && !explicitBlock;
    return make_result("render_target_proxy_stencil_gate",
                       ok,
                       ok ? "proxy stencil support respected caps and wrapped-secondary flags"
                          : "GrRenderTargetProxy::canUseStencil drifted from expected gates");
}

static TestResult test_renderer_rejects_coverage_aa() {
    GrCaps caps = make_caps();
    GrRenderTargetProxy proxy(64, 48, 1);
    GrSurfaceDrawContext sdc(&proxy);
    const SkPath path = SkPath::Rect(SkRect::MakeLTRB(0, 0, 30, 20));
    const GrStyledShape shape(path);
    const SkMatrix viewMatrix = SkMatrix::I();
    const SkIRect clipBounds = SkIRect::MakeWH(proxy.width(), proxy.height());
    TessellationPathRenderer renderer;

    PathRenderer::CanDrawPathArgs canArgs;
    make_can_draw_args(&canArgs, shape, viewMatrix, clipBounds, caps, sdc);
    canArgs.fAAType = GrAAType::kCoverage;

    const bool ok = renderer.canDrawPath(canArgs) == PathRenderer::CanDrawPath::kNo;
    return make_result("renderer_rejects_coverage_aa",
                       ok,
                       ok ? "renderer rejected coverage AA per upstream gate"
                          : "renderer unexpectedly accepted coverage AA");
}

static TestResult test_renderer_accepts_msaa_on_supported_fill() {
    GrCaps caps = make_caps();
    GrRenderTargetProxy proxy(64, 48, 1);
    GrSurfaceDrawContext sdc(&proxy);
    const SkPath path = SkPath::Rect(SkRect::MakeLTRB(0, 0, 30, 20));
    const GrStyledShape shape(path);
    const SkMatrix viewMatrix = SkMatrix::I();
    const SkIRect clipBounds = SkIRect::MakeWH(proxy.width(), proxy.height());
    TessellationPathRenderer renderer;

    PathRenderer::CanDrawPathArgs canArgs;
    make_can_draw_args(&canArgs, shape, viewMatrix, clipBounds, caps, sdc);
    canArgs.fAAType = GrAAType::kMSAA;

    const bool ok = renderer.canDrawPath(canArgs) == PathRenderer::CanDrawPath::kYes;
    return make_result("renderer_accepts_msaa_on_supported_fill",
                       ok,
                       ok ? "renderer accepted msaa on supported convex fill"
                          : "renderer unexpectedly rejected msaa on convex fill");
}

static TestResult test_applied_clip_scissor_from_logical_backing() {
    GrAppliedClip clip(SkISize::Make(40, 30), SkISize::Make(96, 80));
    const SkIRect expected = SkIRect::MakeWH(40, 30);
    const bool ok = clip.hardClip().scissorState().enabled() &&
                    irect_equal(clip.hardClip().scissorState().rect(), expected);
    return make_result("applied_clip_scissor_from_logical_backing",
                       ok,
                       ok ? irect_to_string(clip.hardClip().scissorState().rect())
                          : "expected logical RT scissor " + irect_to_string(expected));
}

static TestResult test_clip_apply_sets_scissor_and_clips_bounds() {
    GrRenderTargetProxy proxy(100, 90, 1);
    GrSurfaceDrawContext sdc(&proxy);
    skia_port::SimpleHardClip clip;
    clip.setConservativeBounds(SkIRect::MakeLTRB(10, 20, 70, 80));

    GrAppliedClip appliedClip(SkISize::Make(proxy.width(), proxy.height()));
    SkRect bounds = SkRect::MakeLTRB(0, 0, 100, 90);
    const GrClip::Effect effect =
            static_cast<const GrClip&>(clip).apply(nullptr,
                                                   &sdc,
                                                   nullptr,
                                                   GrAAType::kNone,
                                                   &appliedClip,
                                                   &bounds);

    const SkRect expectedBounds = SkRect::MakeLTRB(10, 20, 70, 80);
    const SkIRect expectedScissor = SkIRect::MakeLTRB(10, 20, 70, 80);
    const bool ok = effect == GrClip::Effect::kClipped &&
                    rect_nearly_equal(bounds, expectedBounds) &&
                    appliedClip.hardClip().scissorState().enabled() &&
                    irect_equal(appliedClip.hardClip().scissorState().rect(), expectedScissor);
    return make_result("clip_apply_sets_scissor_and_clips_bounds",
                       ok,
                       ok ? rect_to_string(bounds)
                          : "clip/apply produced bounds=" + rect_to_string(bounds) +
                                    " scissor=" +
                                    irect_to_string(appliedClip.hardClip().scissorState().rect()));
}

static TestResult test_clip_apply_clipped_out() {
    GrRenderTargetProxy proxy(100, 90, 1);
    GrSurfaceDrawContext sdc(&proxy);
    skia_port::SimpleHardClip clip;
    clip.setConservativeBounds(SkIRect::MakeLTRB(10, 20, 30, 40));

    GrAppliedClip appliedClip(SkISize::Make(proxy.width(), proxy.height()));
    SkRect bounds = SkRect::MakeLTRB(50, 50, 80, 80);
    const GrClip::Effect effect =
            static_cast<const GrClip&>(clip).apply(nullptr,
                                                   &sdc,
                                                   nullptr,
                                                   GrAAType::kNone,
                                                   &appliedClip,
                                                   &bounds);

    const bool ok = effect == GrClip::Effect::kClippedOut;
    return make_result("clip_apply_clipped_out",
                       ok,
                       ok ? "draw was correctly clipped out"
                          : "expected clipped-out draw, got bounds=" + rect_to_string(bounds));
}

static TestResult test_clip_apply_marks_stencil_clip() {
    GrRenderTargetProxy proxy(64, 48, 1);
    GrSurfaceDrawContext sdc(&proxy);
    skia_port::SimpleHardClip clip;
    clip.setStencilClip(true);

    GrAppliedClip appliedClip(SkISize::Make(proxy.width(), proxy.height()));
    SkRect bounds = SkRect::MakeLTRB(0, 0, 20, 20);
    const GrClip::Effect effect =
            static_cast<const GrClip&>(clip).apply(nullptr,
                                                   &sdc,
                                                   nullptr,
                                                   GrAAType::kNone,
                                                   &appliedClip,
                                                   &bounds);

    const bool ok = effect == GrClip::Effect::kClipped &&
                    appliedClip.hardClip().hasStencilClip();
    return make_result("clip_apply_marks_stencil_clip",
                       ok,
                       ok ? "stencil clip propagated into GrAppliedClip"
                          : "GrClip failed to propagate stencil-clip state");
}

static TestResult test_inverse_fill_uses_backing_store_bounds() {
    GrCaps caps = make_caps();
    GrRecordingContext context(&caps);
    GrRenderTargetProxy proxy(40, 30, 1, 128, 96);
    GrSurfaceDrawContext sdc(&proxy);

    const SkPath path = make_inverse_rect_path(SkRect::MakeLTRB(5, 5, 15, 15));
    const GrStyledShape shape(path);
    const SkMatrix viewMatrix = SkMatrix::I();
    const SkIRect clipBounds = SkIRect::MakeWH(proxy.width(), proxy.height());
    TessellationPathRenderer renderer;

    PathRenderer::CanDrawPathArgs canArgs;
    make_can_draw_args(&canArgs, shape, viewMatrix, clipBounds, caps, sdc);
    if (renderer.canDrawPath(canArgs) != PathRenderer::CanDrawPath::kYes) {
        return make_result("inverse_fill_uses_backing_store_bounds",
                           false,
                           "renderer unexpectedly rejected inverse fill");
    }

    skia_port::SimpleHardClip clip;
    clip.setConservativeBounds(clipBounds);
    GrPaint paint;
    PathRenderer::DrawPathArgs drawArgs{&context,
                                        std::move(paint),
                                        &GrUserStencilSettings::kUnused,
                                        &sdc,
                                        &clip,
                                        &clipBounds,
                                        &viewMatrix,
                                        &shape,
                                        GrAAType::kNone,
                                        false};

    if (!renderer.drawPath(drawArgs) || sdc.ops().empty()) {
        return make_result("inverse_fill_uses_backing_store_bounds",
                           false,
                           "drawPath failed to enqueue inverse-fill op");
    }

    const SkRect expected = SkRect::MakeIWH(128, 96);
    const SkRect actual = static_cast<const GrDrawOp*>(sdc.ops().front().get())->bounds();
    const bool ok = rect_nearly_equal(actual, expected) &&
                    dynamic_cast<const PathStencilCoverOp*>(sdc.ops().front().get()) != nullptr;
    return make_result("inverse_fill_uses_backing_store_bounds",
                       ok,
                       ok ? rect_to_string(actual)
                          : "expected backing-store bounds " + rect_to_string(expected) +
                                    ", got " + rect_to_string(actual));
}

static TestResult test_empty_inverse_fill_draw_paint_emits_full_surface_op() {
    GrCaps caps = make_caps();
    GrRecordingContext context(&caps);
    GrRenderTargetProxy proxy(64, 48, 1);
    GrSurfaceDrawContext sdc(&proxy);

    SkPath path;
    path.setFillType(SkPathFillType::kInverseWinding);
    const GrStyledShape shape(path);
    const SkMatrix viewMatrix = SkMatrix::I();
    const SkIRect clipBounds = SkIRect::MakeWH(proxy.width(), proxy.height());
    TessellationPathRenderer renderer;

    PathRenderer::CanDrawPathArgs canArgs;
    make_can_draw_args(&canArgs, shape, viewMatrix, clipBounds, caps, sdc);
    if (renderer.canDrawPath(canArgs) != PathRenderer::CanDrawPath::kYes) {
        return make_result("empty_inverse_fill_draw_paint_emits_full_surface_op",
                           false,
                           "renderer unexpectedly rejected empty inverse fill");
    }

    skia_port::SimpleHardClip clip;
    clip.setConservativeBounds(clipBounds);
    GrPaint paint;
    PathRenderer::DrawPathArgs drawArgs{&context,
                                        std::move(paint),
                                        &GrUserStencilSettings::kUnused,
                                        &sdc,
                                        &clip,
                                        &clipBounds,
                                        &viewMatrix,
                                        &shape,
                                        GrAAType::kNone,
                                        false};

    if (!renderer.drawPath(drawArgs) || sdc.ops().empty()) {
        return make_result("empty_inverse_fill_draw_paint_emits_full_surface_op",
                           false,
                           "drawPath failed to route empty inverse fill through drawPaint");
    }

    const SkRect expected = proxy.getBoundsRect();
    const GrDrawOp* op = static_cast<const GrDrawOp*>(sdc.ops().front().get());
    const bool ok = rect_nearly_equal(op->bounds(), expected);
    return make_result("empty_inverse_fill_draw_paint_emits_full_surface_op",
                       ok,
                       ok ? rect_to_string(op->bounds())
                          : "bounds=" + rect_to_string(op->bounds()) +
                                    " expected=" + rect_to_string(expected));
}

static TestResult test_capture_path_draw_plan_applies_dash_before_tessellation() {
    const SkPath path = SkPathBuilder()
                                .moveTo(8.0f, 40.0f)
                                .cubicTo(28.0f, 4.0f, 68.0f, 76.0f, 92.0f, 40.0f)
                                .detach();

    skia_port::PathDrawOptions options;
    options.isStroke = true;
    options.strokeOptions.width = 4.0f;
    options.strokeOptions.miterLimit = 4.0f;
    options.strokeOptions.cap = skia_port::StrokeCap::kButt;
    options.strokeOptions.join = skia_port::StrokeJoin::kMiter;
    options.strokeOptions.dashArray = {7.0f, 3.0f};
    options.strokeOptions.dashOffset = 1.0f;
    options.patchOptions.hasClipConservativeBounds = true;
    options.patchOptions.clipConservativeBounds = {0.0f, 0.0f, 128.0f, 96.0f};
    options.aaType = skia_port::AAMode::kNone;

    skia_port::TessCapturePlan plan;
    std::string error;
    const bool captured =
            skia_port::CapturePathDrawPlanOriginalSkia(path, options, &plan, &error);

    bool allStrokePasses = captured && !plan.passes.empty();
    bool hasPatches = false;
    if (captured) {
        for (const auto& pass : plan.passes) {
            allStrokePasses &= pass.kind == skia_port::TessPlanPassKind::kStrokePatches;
            hasPatches |= pass.patchBuffer.patchCount > 0;
        }
    }

    const bool ok = captured &&
                    plan.complete &&
                    plan.opKind == skia_port::TessPlanOpKind::kStrokeTessellateOp &&
                    allStrokePasses &&
                    hasPatches;
    return make_result("capture_path_draw_plan_applies_dash_before_tessellation",
                       ok,
                       ok ? "dashed cubic stroke reached stroke tessellation after path-effect apply"
                          : "capture failed or renderer rejected dashed stroke: " + error);
}

static TestResult test_capture_path_draw_plan_rejects_coverage_aa() {
    const SkPath path = SkPath::Rect(SkRect::MakeLTRB(0.0f, 0.0f, 40.0f, 30.0f));

    skia_port::PathDrawOptions options;
    options.patchOptions.hasClipConservativeBounds = true;
    options.patchOptions.clipConservativeBounds = {0.0f, 0.0f, 64.0f, 48.0f};
    options.aaType = skia_port::AAMode::kCoverage;

    skia_port::TessCapturePlan plan;
    std::string error;
    const bool captured =
            skia_port::CapturePathDrawPlanOriginalSkia(path, options, &plan, &error);
    const bool ok = !captured &&
                    error ==
                            "coverage AA is not supported by tessellation path renderer; "
                            "supported modes are none and msaa";
    return make_result("capture_path_draw_plan_rejects_coverage_aa",
                       ok,
                       ok ? error : "unexpected capture result: " + error);
}

static TestResult test_capture_path_draw_plan_accepts_msaa_fill_and_stroke() {
    const SkPath fillPath = SkPath::Rect(SkRect::MakeLTRB(0.0f, 0.0f, 40.0f, 30.0f));
    const SkPath strokePath = SkPathBuilder()
                                      .moveTo(4.0f, 24.0f)
                                      .quadTo(20.0f, 4.0f, 44.0f, 28.0f)
                                      .detach();

    skia_port::PathDrawOptions fillOptions;
    fillOptions.patchOptions.hasClipConservativeBounds = true;
    fillOptions.patchOptions.clipConservativeBounds = {0.0f, 0.0f, 64.0f, 48.0f};
    fillOptions.aaType = skia_port::AAMode::kMSAA;

    skia_port::PathDrawOptions strokeOptions = fillOptions;
    strokeOptions.isStroke = true;
    strokeOptions.strokeOptions.width = 6.0f;
    strokeOptions.strokeOptions.cap = skia_port::StrokeCap::kRound;
    strokeOptions.strokeOptions.join = skia_port::StrokeJoin::kRound;

    skia_port::TessCapturePlan fillPlan;
    skia_port::TessCapturePlan strokePlan;
    std::string error;
    const bool capturedFill =
            skia_port::CapturePathDrawPlanOriginalSkia(fillPath, fillOptions, &fillPlan, &error);
    if (!capturedFill) {
        return make_result("capture_path_draw_plan_accepts_msaa_fill_and_stroke",
                           false,
                           "fill capture failed: " + error);
    }

    error.clear();
    const bool capturedStroke = skia_port::CapturePathDrawPlanOriginalSkia(
            strokePath, strokeOptions, &strokePlan, &error);
    const bool ok = capturedStroke &&
                    fillPlan.complete &&
                    strokePlan.complete &&
                    !fillPlan.passes.empty() &&
                    !strokePlan.passes.empty() &&
                    fillPlan.opKind == skia_port::TessPlanOpKind::kPathTessellateOp &&
                    strokePlan.opKind == skia_port::TessPlanOpKind::kStrokeTessellateOp;
    return make_result("capture_path_draw_plan_accepts_msaa_fill_and_stroke",
                       ok,
                       ok ? "msaa capture succeeded for fill and stroke tessellation"
                          : "stroke capture failed or unexpected op kinds: " + error);
}

static TestResult test_prepared_pipeline_observes_scissor_and_stencil_clip() {
    GrCaps caps = make_caps();
    GrRecordingContext context(&caps);
    GrRenderTargetProxy proxy(64, 48, 1);
    GrSurfaceDrawContext sdc(&proxy);

    const SkPath path = SkPath::Rect(SkRect::MakeLTRB(0, 0, 40, 30));
    const GrStyledShape shape(path);
    const SkMatrix viewMatrix = SkMatrix::I();
    const SkIRect clipBounds = SkIRect::MakeLTRB(5, 6, 30, 28);
    TessellationPathRenderer renderer;

    PathRenderer::CanDrawPathArgs canArgs;
    make_can_draw_args(&canArgs, shape, viewMatrix, clipBounds, caps, sdc);
    if (renderer.canDrawPath(canArgs) != PathRenderer::CanDrawPath::kYes) {
        return make_result("prepared_pipeline_observes_scissor_and_stencil_clip",
                           false,
                           "renderer unexpectedly rejected convex fill");
    }

    skia_port::SimpleHardClip clip;
    clip.setConservativeBounds(clipBounds);
    clip.setStencilClip(true);

    GrPaint paint;
    PathRenderer::DrawPathArgs drawArgs{&context,
                                        std::move(paint),
                                        &GrUserStencilSettings::kUnused,
                                        &sdc,
                                        &clip,
                                        &clipBounds,
                                        &viewMatrix,
                                        &shape,
                                        GrAAType::kNone,
                                        false};

    if (!renderer.drawPath(drawArgs) || sdc.ops().empty()) {
        return make_result("prepared_pipeline_observes_scissor_and_stencil_clip",
                           false,
                           "drawPath failed to enqueue convex fill");
    }

    CpuResourceProvider resourceProvider;
    CpuOpFlushState flushState(&resourceProvider, caps);
    flushState.setWriteViewSize(proxy.width(), proxy.height(), proxy.numSamples());

    auto* drawOp = static_cast<GrDrawOp*>(sdc.ops().front().get());
    GrAppliedClip appliedClip(proxy.dimensions(), proxy.backingStoreDimensions());
    SkRect clippedBounds = drawOp->bounds();
    if (static_cast<const GrClip&>(clip).apply(&context,
                                               &sdc,
                                               drawOp,
                                               GrAAType::kNone,
                                               &appliedClip,
                                               &clippedBounds) == GrClip::Effect::kClippedOut) {
        return make_result("prepared_pipeline_observes_scissor_and_stencil_clip",
                           false,
                           "clip unexpectedly clipped out the convex fill");
    }

    drawOp->finalize(caps, &appliedClip, GrClampType::kAuto);
    flushState.setAppliedClip(std::move(appliedClip));
    flushState.setCurrentOp(drawOp);
    drawOp->prepare(&flushState);
    drawOp->execute(&flushState, clippedBounds);
    flushState.clearCurrentOp();

    if (flushState.capturedDraws().empty() || !flushState.capturedDraws().front().program) {
        return make_result("prepared_pipeline_observes_scissor_and_stencil_clip",
                           false,
                           "prepare/execute produced no captured draws");
    }

    const GrPipeline& pipeline = flushState.capturedDraws().front().program->pipeline();
    const bool ok = pipeline.isScissorTestEnabled() && pipeline.hasStencilClip();
    return make_result("prepared_pipeline_observes_scissor_and_stencil_clip",
                       ok,
                       ok ? "prepared program observed both scissor and stencil clip"
                          : "pipeline missed scissor/stencil clip state during prepare");
}

static TestResult test_program_info_tracks_target_view_and_pass_state() {
    class DummyGeomProc final : public GrGeometryProcessor {
    public:
        DummyGeomProc() : GrGeometryProcessor(0x5050) {}
        const char* name() const override { return "DummyGeomProc"; }
    };

    GrCaps caps = make_caps();
    GrRenderTargetProxy proxy(64, 48, 1);
    proxy.setNeedsStencil(true);
    proxy.setSupportsVkInputAttachment(true);
    proxy.setBackendFormat(GrBackendFormat::MakeMock());

    GrSurfaceProxyView writeView(&proxy, kBottomLeft_GrSurfaceOrigin, skgpu::Swizzle::RGBA());
    GrAppliedClip appliedClip(proxy.dimensions(), proxy.backingStoreDimensions());
    appliedClip.hardClip().addStencilClip(1);
    const GrPipeline pipeline(appliedClip.hardClip(), GrPipeline::InputFlags::kWireframe, false);
    DummyGeomProc geomProc;

    GrProgramInfo info(caps,
                       writeView,
                       false,
                       &pipeline,
                       &GrUserStencilSettings::kUnused,
                       &geomProc,
                       GrPrimitiveType::kTriangles,
                       GrXferBarrierFlags::kTexture,
                       GrLoadOp::kClear);

    const bool ok = info.numSamples() == 1 &&
                    info.isStencilEnabled() &&
                    info.renderPassBarriers() == GrXferBarrierFlags::kTexture &&
                    info.colorLoadOp() == GrLoadOp::kClear &&
                    info.primitiveType() == GrPrimitiveType::kTriangles;
    return make_result("program_info_tracks_target_view_and_pass_state",
                       ok,
                       ok ? "program info preserved minimal sample/barrier/load-op state"
                          : "GrProgramInfo no longer reflected minimal pass state");
}

static TestResult test_program_info_uses_internal_msaa_count() {
    class DummyGeomProc final : public GrGeometryProcessor {
    public:
        DummyGeomProc() : GrGeometryProcessor(0x5051) {}
        const char* name() const override { return "DummyMsaaGeomProc"; }
    };

    GrCaps caps = make_caps();
    caps.setInternalMultisampleCount(4);

    GrRenderTargetProxy proxy(64, 48, 1);
    proxy.setBackendFormat(GrBackendFormat::MakeMock());

    GrSurfaceProxyView writeView(&proxy, kTopLeft_GrSurfaceOrigin, skgpu::Swizzle::RGBA());
    GrAppliedClip appliedClip(proxy.dimensions(), proxy.backingStoreDimensions());
    const GrPipeline pipeline(appliedClip.hardClip(), GrPipeline::InputFlags::kNone, false);
    DummyGeomProc geomProc;

    GrProgramInfo info(caps,
                       writeView,
                       true,
                       &pipeline,
                       &GrUserStencilSettings::kUnused,
                       &geomProc,
                       GrPrimitiveType::kTriangles,
                       GrXferBarrierFlags::kNone,
                       GrLoadOp::kLoad);

    const bool ok = info.numSamples() == 4;
    return make_result("program_info_uses_internal_msaa_count",
                       ok,
                       ok ? "program info used caps internal multisample count for msaa surfaces"
                          : "expected internal multisample count to override 1x target samples");
}

static TestResult test_program_info_builds_non_gl_stencil_settings() {
    class DummyGeomProc final : public GrGeometryProcessor {
    public:
        DummyGeomProc() : GrGeometryProcessor(0x5052) {}
        const char* name() const override { return "DummyStencilGeomProc"; }
    };

    constexpr static GrUserStencilSettings kUserStencil(
            GrUserStencilSettings::StaticInit<
                    0x0001,
                    GrUserStencilTest::kLessIfInClip,
                    0xffff,
                    GrUserStencilOp::kZero,
                    GrUserStencilOp::kReplace,
                    0xffff>());

    GrCaps caps = make_caps();
    GrRenderTargetProxy proxy(64, 48, 1);
    proxy.setNeedsStencil(true);
    proxy.setBackendFormat(GrBackendFormat::MakeMock());

    GrSurfaceProxyView writeView(&proxy, kTopLeft_GrSurfaceOrigin, skgpu::Swizzle::RGBA());
    GrAppliedClip appliedClip(proxy.dimensions(), proxy.backingStoreDimensions());
    appliedClip.hardClip().addStencilClip(1);
    const GrPipeline pipeline(appliedClip.hardClip(), GrPipeline::InputFlags::kNone, false);
    DummyGeomProc geomProc;

    GrProgramInfo info(caps,
                       writeView,
                       false,
                       &pipeline,
                       &kUserStencil,
                       &geomProc,
                       GrPrimitiveType::kTriangles,
                       GrXferBarrierFlags::kNone,
                       GrLoadOp::kLoad);

    GrStencilSettings stencil;
    stencil.reset(*info.userStencilSettings(), info.pipeline().hasStencilClip(), 8);
    const bool ok = stencil.isValid() &&
                    !stencil.isDisabled() &&
                    stencil.doesWrite() &&
                    !stencil.isTwoSided() &&
                    !stencil.usesWrapOp() &&
                    stencil.singleSidedFace().fTest == GrStencilTest::kLess;
    return make_result("program_info_builds_non_gl_stencil_settings",
                       ok,
                       ok ? "program info produced concrete non-GL stencil settings"
                          : "GrProgramInfo failed to materialize concrete stencil settings");
}

static TestResult test_thread_safe_cache_create_lazy_view_tracks_proxy_state() {
    GrCaps caps = make_caps();
    GrDirectContext context(&caps);

    auto [view, trampoline] = GrThreadSafeCache::CreateLazyView(&context,
                                                                GrColorType::kRGBA_8888,
                                                                SkISize::Make(17, 11),
                                                                kBottomLeft_GrSurfaceOrigin,
                                                                SkBackingFit::kExact);
    auto [emptyView, emptyTrampoline] = GrThreadSafeCache::CreateLazyView(&context,
                                                                          GrColorType::kUnknown,
                                                                          SkISize::Make(17, 11),
                                                                          kTopLeft_GrSurfaceOrigin,
                                                                          SkBackingFit::kExact);

    const bool ok = view &&
                    trampoline &&
                    view.proxy() != nullptr &&
                    view.proxy()->isLazy() &&
                    !view.proxy()->isInstantiated() &&
                    trampoline->fProxy &&
                    view.asRenderTargetProxy() != nullptr &&
                    view.asTextureProxy() != nullptr &&
                    view.asTextureProxy() == trampoline->fProxy.get() &&
                    !view.proxy()->peekTexture() &&
                    !trampoline->fProxy->isInstantiated() &&
                    view.width() == 17 &&
                    view.height() == 11 &&
                    view.origin() == kBottomLeft_GrSurfaceOrigin &&
                    view.swizzle() == skgpu::Swizzle::RGBA() &&
                    view.asTextureProxy()->proxyMipmapped() == skgpu::Mipmapped::kNo &&
                    view.asTextureProxy()->textureType() == GrTextureType::k2D &&
                    view.proxy()->backendFormat().isValid() &&
                    !emptyView &&
                    !emptyTrampoline;
    return make_result("thread_safe_cache_create_lazy_view_tracks_proxy_state",
                       ok,
                       ok ? "CreateLazyView preserved lazy RT/texture linkage and fallback state"
                          : "CreateLazyView no longer produced expected lazy proxy/view state");
}

static TestResult test_lazy_render_target_proxy_instantiates_from_trampoline() {
    GrCaps caps = make_caps();
    GrDirectContext context(&caps);
    CpuResourceProvider resourceProvider;

    auto [view, trampoline] = GrThreadSafeCache::CreateLazyView(&context,
                                                                GrColorType::kRGBA_8888,
                                                                SkISize::Make(19, 13),
                                                                kTopLeft_GrSurfaceOrigin,
                                                                SkBackingFit::kExact);
    if (!view || !trampoline || !view.asRenderTargetProxy() || !view.asTextureProxy()) {
        return make_result("lazy_render_target_proxy_instantiates_from_trampoline",
                           false,
                           "CreateLazyView failed to produce lazy RT/texture proxies");
    }

    auto* rtProxy = view.asRenderTargetProxy();
    auto* textureProxy = view.asTextureProxy();
    const bool precondition = rtProxy->isLazy() &&
                              !rtProxy->isInstantiated() &&
                              !rtProxy->peekTexture() &&
                              trampoline->fProxy.get() == textureProxy &&
                              !textureProxy->isInstantiated();

    trampoline->fProxy->setInstantiated(true);
    const bool instantiated = rtProxy->instantiate(&resourceProvider);

    const bool ok = precondition &&
                    instantiated &&
                    rtProxy->isInstantiated() &&
                    !rtProxy->isLazy() &&
                    rtProxy->peekTexture() == trampoline->fProxy.get() &&
                    rtProxy->peekTexture() == textureProxy &&
                    trampoline->fProxy->isInstantiated();
    return make_result("lazy_render_target_proxy_instantiates_from_trampoline",
                       ok,
                       ok ? "lazy RT proxy instantiated through trampoline-owned texture proxy"
                          : "lazy RT proxy failed to instantiate from trampoline state");
}

static TestResult test_lazy_callback_result_tracks_proxy_and_key_mode() {
    sk_sp<GrTextureProxy> proxy(new GrTextureProxy(9, 7));
    GrSurfaceProxy::LazyCallbackResult result(
            proxy, true, GrSurfaceProxy::LazyInstantiationKeyMode::kUnsynced);

    const bool ok = result.fTextureProxy.get() == proxy.get() &&
                    result.fReleaseCallback &&
                    result.fKeyMode == GrSurfaceProxy::LazyInstantiationKeyMode::kUnsynced;
    return make_result("lazy_callback_result_tracks_proxy_and_key_mode",
                       ok,
                       ok ? "lazy callback result preserved proxy/key-mode metadata"
                          : "GrSurfaceProxy::LazyCallbackResult drifted from expected metadata");
}

static skgpu::UniqueKey make_test_unique_key(uint32_t value, const char* tag) {
    skgpu::UniqueKey key;
    skgpu::UniqueKey::Builder builder(&key, skgpu::UniqueKey::GenerateDomain(), 1, tag);
    builder[0] = value;
    return key;
}

static TestResult test_lazy_render_target_proxy_syncs_unique_key_when_requested() {
    GrCaps caps = make_caps();
    GrDirectContext context(&caps);
    CpuResourceProvider resourceProvider;

    auto* proxyProvider = context.priv().proxyProvider();
    if (!proxyProvider) {
        return make_result("lazy_render_target_proxy_syncs_unique_key_when_requested",
                           false,
                           "direct context had no proxy provider");
    }

    skgpu::UniqueKey proxyKey = make_test_unique_key(0x1234u, "phase5_lazy_proxy_key");
    auto returnedTexture = sk_sp<GrTextureProxy>(new GrTextureProxy(23, 17));
    GrProxyProvider::TextureInfo texInfo{skgpu::Mipmapped::kNo, GrTextureType::k2D};

    GrRenderTargetProxy* rtProxy = proxyProvider->createLazyRenderTargetProxy(
            [returnedTexture](
                    GrResourceProvider*,
                    const GrSurfaceProxy::LazySurfaceDesc&)
                    -> GrSurfaceProxy::LazyCallbackResult {
                return GrSurfaceProxy::LazyCallbackResult(
                        returnedTexture, true, GrSurfaceProxy::LazyInstantiationKeyMode::kSynced);
            },
            GrBackendFormat(),
            SkISize::Make(23, 17),
            1,
            GrInternalSurfaceFlags::kNone,
            &texInfo,
            GrMipmapStatus::kNotAllocated,
            SkBackingFit::kExact,
            skgpu::Budgeted::kYes,
            GrProtected::kNo,
            false,
            GrSurfaceProxy::UseAllocator::kYes);

    if (!rtProxy || !rtProxy->asTextureProxy()) {
        return make_result("lazy_render_target_proxy_syncs_unique_key_when_requested",
                           false,
                           "failed to create lazy RT/texture proxy pair");
    }

    rtProxy->asTextureProxy()->setUniqueKey(proxyKey);
    const bool ok = rtProxy->instantiate(&resourceProvider) &&
                    rtProxy->isInstantiated() &&
                    rtProxy->peekTexture() == returnedTexture.get() &&
                    rtProxy->peekTexture()->getUniqueKey() == proxyKey;
    return make_result("lazy_render_target_proxy_syncs_unique_key_when_requested",
                       ok,
                       ok ? "lazy RT proxy synced proxy key onto instantiated texture"
                          : "lazy RT proxy failed to sync proxy key during instantiation");
}

static TestResult test_lazy_render_target_proxy_releases_callback_on_destroy() {
    GrCaps caps = make_caps();
    int cleanupCount = 0;

    {
        GrProxyProvider provider(&caps);
        GrProxyProvider::TextureInfo texInfo{skgpu::Mipmapped::kNo, GrTextureType::k2D};
        auto callback = [&cleanupCount](
                                GrResourceProvider* resourceProvider,
                                const GrSurfaceProxy::LazySurfaceDesc&)
                                -> GrSurfaceProxy::LazyCallbackResult {
            if (!resourceProvider) {
                ++cleanupCount;
            }
            return {};
        };

        GrRenderTargetProxy* proxy = provider.createLazyRenderTargetProxy(
                std::move(callback),
                GrBackendFormat(),
                SkISize::Make(11, 9),
                1,
                GrInternalSurfaceFlags::kNone,
                &texInfo,
                GrMipmapStatus::kNotAllocated,
                SkBackingFit::kExact,
                skgpu::Budgeted::kYes,
                GrProtected::kNo,
                false,
                GrSurfaceProxy::UseAllocator::kYes);
        if (!proxy || !proxy->isLazy()) {
            return make_result("lazy_render_target_proxy_releases_callback_on_destroy",
                               false,
                               "failed to create lazy proxy for destruction test");
        }
    }

    const bool ok = cleanupCount == 1;
    return make_result("lazy_render_target_proxy_releases_callback_on_destroy",
                       ok,
                       ok ? "lazy RT proxy called cleanup callback on destruction"
                          : "lazy RT proxy did not release callback when destroyed");
}

static TestResult test_marker_defs_drive_fill_shape_geometry() {
    std::vector<skia_port::SvgFillShape> fillShapes;
    std::string error;
    if (!skia_port::LoadSvgFileToFillShapes(primitive_line_marker_end_svg_path(), &fillShapes, &error)) {
        return make_result("marker_defs_drive_fill_shape_geometry", false, error);
    }

    const skia_port::SvgFillShape* markerShape = nullptr;
    for (const auto& shape : fillShapes) {
        if (shape.node.nodeId == "marker_line") {
            markerShape = &shape;
            break;
        }
    }
    if (!markerShape) {
        return make_result("marker_defs_drive_fill_shape_geometry",
                           false,
                           "no marker-generated fill shape found for marker_line");
    }

    const SkRect bounds = markerShape->skPath.getBounds();
    const bool ok = std::fabs(bounds.left() - 96.0f) <= 0.05f &&
                    std::fabs(bounds.top() - 34.0f) <= 0.05f &&
                    std::fabs(bounds.right() - 108.0f) <= 0.05f &&
                    std::fabs(bounds.bottom() - 46.0f) <= 0.05f;
    std::ostringstream oss;
    oss << "bounds=" << rect_to_string(bounds) << " fills=" << fillShapes.size();
    return make_result("marker_defs_drive_fill_shape_geometry", ok, oss.str());
}

static TestResult test_marker_viewbox_and_stroke_defs_drive_marker_strokes() {
    std::vector<skia_port::SvgStrokePath> strokePaths;
    std::string error;
    if (!skia_port::LoadSvgFileToStrokePaths(primitive_line_marker_viewbox_stroke_svg_path(),
                                             &strokePaths,
                                             &error)) {
        return make_result("marker_viewbox_and_stroke_defs_drive_marker_strokes", false, error);
    }

    const skia_port::SvgStrokePath* markerStroke = nullptr;
    for (const auto& stroke : strokePaths) {
        if (stroke.node.nodeId == "marker_viewbox_line" &&
            std::fabs(stroke.r - 1.0f) <= 0.01f &&
            std::fabs(stroke.g) <= 0.01f &&
            std::fabs(stroke.b) <= 0.01f) {
            markerStroke = &stroke;
            break;
        }
    }
    if (!markerStroke) {
        return make_result("marker_viewbox_and_stroke_defs_drive_marker_strokes",
                           false,
                           "no marker stroke path found for marker_viewbox_line");
    }

    const SkRect bounds = markerStroke->skPath.getBounds();
    const bool ok = strokePaths.size() == 2 &&
                    std::fabs(bounds.left() - 70.0f) <= 0.05f &&
                    std::fabs(bounds.top() - 15.0f) <= 0.05f &&
                    std::fabs(bounds.right() - 90.0f) <= 0.05f &&
                    std::fabs(bounds.bottom() - 25.0f) <= 0.05f &&
                    std::fabs(markerStroke->width - 2.0f) <= 0.05f;
    std::ostringstream oss;
    oss << "strokes=" << strokePaths.size()
        << " bounds=" << rect_to_string(bounds)
        << " width=" << markerStroke->width;
    return make_result("marker_viewbox_and_stroke_defs_drive_marker_strokes", ok, oss.str());
}

static TestResult test_marker_subtree_inherits_fill_stroke_and_current_color() {
    std::vector<skia_port::SvgFillShape> fillShapes;
    std::vector<skia_port::SvgStrokePath> strokePaths;
    std::string error;
    if (!skia_port::LoadSvgFileToFillShapes(primitive_marker_inherit_fill_stroke_svg_path(),
                                            &fillShapes,
                                            &error) ||
        !skia_port::LoadSvgFileToStrokePaths(primitive_marker_inherit_fill_stroke_svg_path(),
                                             &strokePaths,
                                             &error)) {
        return make_result("marker_subtree_inherits_fill_stroke_and_current_color", false, error);
    }

    const skia_port::SvgFillShape* markerFill = nullptr;
    const skia_port::SvgStrokePath* markerStroke = nullptr;
    for (const auto& shape : fillShapes) {
        if (shape.node.nodeId == "marker_inherit_line") {
            markerFill = &shape;
            break;
        }
    }
    for (const auto& stroke : strokePaths) {
        if (stroke.node.nodeId == "marker_inherit_line" &&
            std::fabs(stroke.g - (170.0f / 255.0f)) <= 0.02f) {
            markerStroke = &stroke;
            break;
        }
    }

    if (!markerFill || !markerStroke) {
        return make_result("marker_subtree_inherits_fill_stroke_and_current_color",
                           false,
                           "missing inherited marker fill or stroke geometry");
    }

    const SkRect fillBounds = markerFill->skPath.getBounds();
    const SkRect strokeBounds = markerStroke->skPath.getBounds();
    const bool ok = fillShapes.size() == 1 &&
                    strokePaths.size() == 2 &&
                    std::fabs(markerFill->r - (102.0f / 255.0f)) <= 0.02f &&
                    std::fabs(markerFill->g - (51.0f / 255.0f)) <= 0.02f &&
                    std::fabs(markerFill->b - 1.0f) <= 0.02f &&
                    std::fabs(markerStroke->r - 0.0f) <= 0.02f &&
                    std::fabs(markerStroke->g - (170.0f / 255.0f)) <= 0.02f &&
                    std::fabs(markerStroke->b - (68.0f / 255.0f)) <= 0.02f &&
                    std::fabs(fillBounds.left() - 58.0f) <= 0.05f &&
                    std::fabs(fillBounds.top() - 14.0f) <= 0.05f &&
                    std::fabs(fillBounds.right() - 70.0f) <= 0.05f &&
                    std::fabs(fillBounds.bottom() - 26.0f) <= 0.05f &&
                    rect_nearly_equal(fillBounds, strokeBounds) &&
                    std::fabs(markerStroke->width - 1.5f) <= 0.05f;
    std::ostringstream oss;
    oss << "fills=" << fillShapes.size()
        << " strokes=" << strokePaths.size()
        << " fillBounds=" << rect_to_string(fillBounds)
        << " strokeBounds=" << rect_to_string(strokeBounds)
        << " fillRGB=(" << markerFill->r << "," << markerFill->g << "," << markerFill->b << ")"
        << " strokeRGB=(" << markerStroke->r << "," << markerStroke->g << "," << markerStroke->b << ")"
        << " strokeWidth=" << markerStroke->width;
    return make_result("marker_subtree_inherits_fill_stroke_and_current_color", ok, oss.str());
}

static TestResult test_marker_preserve_aspect_ratio_and_orient_variants() {
    std::vector<skia_port::SvgFillShape> fillShapes;
    std::string error;
    if (!skia_port::LoadSvgFileToFillShapes(primitive_marker_orient_variants_svg_path(),
                                            &fillShapes,
                                            &error)) {
        return make_result("marker_preserve_aspect_ratio_and_orient_variants", false, error);
    }

    const skia_port::SvgFillShape* redMarker = nullptr;
    const skia_port::SvgFillShape* blueMarker = nullptr;
    for (const auto& shape : fillShapes) {
        if (shape.node.nodeId == "marker_orient_start" && shape.r > 0.9f && shape.g < 0.1f &&
            shape.b < 0.1f) {
            redMarker = &shape;
        }
        if (shape.node.nodeId == "marker_orient_end" && shape.b > 0.9f && shape.r < 0.1f &&
            shape.g < 0.1f) {
            blueMarker = &shape;
        }
    }
    if (!redMarker || !blueMarker) {
        return make_result("marker_preserve_aspect_ratio_and_orient_variants",
                           false,
                           "missing orient-variant marker fill geometry");
    }

    const SkRect redBounds = redMarker->skPath.getBounds();
    const SkRect blueBounds = blueMarker->skPath.getBounds();
    const bool ok = fillShapes.size() == 2 &&
                    std::fabs(redBounds.left() - 15.0f) <= 0.05f &&
                    std::fabs(redBounds.top() - 15.0f) <= 0.05f &&
                    std::fabs(redBounds.right() - 25.0f) <= 0.05f &&
                    std::fabs(redBounds.bottom() - 25.0f) <= 0.05f &&
                    std::fabs(blueBounds.left() - 85.0f) <= 0.05f &&
                    std::fabs(blueBounds.top() - 20.0f) <= 0.05f &&
                    std::fabs(blueBounds.right() - 95.0f) <= 0.05f &&
                    std::fabs(blueBounds.bottom() - 40.0f) <= 0.05f;
    std::ostringstream oss;
    oss << "fills=" << fillShapes.size()
        << " redBounds=" << rect_to_string(redBounds)
        << " blueBounds=" << rect_to_string(blueBounds);
    return make_result("marker_preserve_aspect_ratio_and_orient_variants", ok, oss.str());
}

static TestResult test_marker_style_combo_preserves_opacity_and_hidden_children() {
    std::vector<skia_port::SvgFillShape> fillShapes;
    std::vector<skia_port::SvgStrokePath> strokePaths;
    std::string error;
    if (!skia_port::LoadSvgFileToFillShapes(primitive_marker_style_combo_svg_path(), &fillShapes, &error) ||
        !skia_port::LoadSvgFileToStrokePaths(primitive_marker_style_combo_svg_path(), &strokePaths, &error)) {
        return make_result("marker_style_combo_preserves_opacity_and_hidden_children", false, error);
    }

    const skia_port::SvgFillShape* markerFill = nullptr;
    const skia_port::SvgStrokePath* markerStroke = nullptr;
    for (const auto& shape : fillShapes) {
        if (shape.node.nodeId == "marker_style_combo_line") {
            markerFill = &shape;
            break;
        }
    }
    for (const auto& stroke : strokePaths) {
        if (stroke.node.nodeId == "marker_style_combo_line" &&
            std::fabs(stroke.g - (170.0f / 255.0f)) <= 0.02f) {
            markerStroke = &stroke;
            break;
        }
    }
    if (!markerFill || !markerStroke) {
        return make_result("marker_style_combo_preserves_opacity_and_hidden_children",
                           false,
                           "missing style-combo marker fill or marker stroke geometry");
    }

    const SkRect fillBounds = markerFill->skPath.getBounds();
    const SkRect strokeBounds = markerStroke->skPath.getBounds();
    const bool ok = fillShapes.size() == 1 &&
                    strokePaths.size() == 2 &&
                    std::fabs(markerFill->a - 0.125f) <= 0.02f &&
                    std::fabs(markerStroke->a - 0.1f) <= 0.02f &&
                    std::fabs(markerFill->paint.opacity - 0.25f) <= 0.02f &&
                    std::fabs(markerFill->paint.fillOpacity - 0.5f) <= 0.02f &&
                    std::fabs(markerStroke->paint.opacity - 0.25f) <= 0.02f &&
                    std::fabs(markerStroke->paint.strokeOpacity - 0.4f) <= 0.02f &&
                    std::fabs(fillBounds.left() - 104.0f) <= 0.05f &&
                    std::fabs(fillBounds.top() - 32.0f) <= 0.05f &&
                    std::fabs(fillBounds.right() - 120.0f) <= 0.05f &&
                    std::fabs(fillBounds.bottom() - 48.0f) <= 0.05f &&
                    std::fabs(strokeBounds.left() - 106.0f) <= 0.05f &&
                    std::fabs(strokeBounds.top() - 36.0f) <= 0.05f &&
                    std::fabs(strokeBounds.right() - 114.0f) <= 0.05f &&
                    std::fabs(strokeBounds.bottom() - 44.0f) <= 0.05f;
    std::ostringstream oss;
    oss << "fills=" << fillShapes.size()
        << " strokes=" << strokePaths.size()
        << " fillA=" << markerFill->a
        << " strokeA=" << markerStroke->a
        << " fillOpacity=" << markerFill->paint.opacity
        << " strokeOpacity=" << markerStroke->paint.opacity
        << " fillBounds=" << rect_to_string(fillBounds)
        << " strokeBounds=" << rect_to_string(strokeBounds);
    return make_result("marker_style_combo_preserves_opacity_and_hidden_children", ok, oss.str());
}

static TestResult test_marker_transform_combo_applies_group_node_and_viewbox_transforms() {
    std::vector<skia_port::SvgFillShape> fillShapes;
    std::vector<skia_port::SvgStrokePath> strokePaths;
    std::string error;
    if (!skia_port::LoadSvgFileToFillShapes(primitive_marker_transform_combo_svg_path(), &fillShapes, &error) ||
        !skia_port::LoadSvgFileToStrokePaths(primitive_marker_transform_combo_svg_path(), &strokePaths, &error)) {
        return make_result("marker_transform_combo_applies_group_node_and_viewbox_transforms",
                           false,
                           error);
    }

    const skia_port::SvgFillShape* markerFill = nullptr;
    for (const auto& shape : fillShapes) {
        if (shape.node.nodeId == "marker_transform_combo_line") {
            markerFill = &shape;
            break;
        }
    }
    if (!markerFill) {
        return make_result("marker_transform_combo_applies_group_node_and_viewbox_transforms",
                           false,
                           "missing transformed marker fill geometry");
    }

    const SkRect bounds = markerFill->skPath.getBounds();
    const bool ok = fillShapes.size() == 1 &&
                    strokePaths.size() == 1 &&
                    std::fabs(bounds.left() - 75.0f) <= 0.05f &&
                    std::fabs(bounds.top() - 20.0f) <= 0.05f &&
                    std::fabs(bounds.right() - 115.0f) <= 0.05f &&
                    std::fabs(bounds.bottom() - 40.0f) <= 0.05f;
    std::ostringstream oss;
    oss << "fills=" << fillShapes.size()
        << " strokes=" << strokePaths.size()
        << " bounds=" << rect_to_string(bounds);
    return make_result("marker_transform_combo_applies_group_node_and_viewbox_transforms",
                       ok,
                       oss.str());
}

static TestResult test_dash_and_marker_path_keep_dash_style_and_authored_marker_vertices() {
    std::vector<skia_port::SvgFillShape> fillShapes;
    std::vector<skia_port::SvgStrokePath> strokePaths;
    std::string error;
    if (!skia_port::LoadSvgFileToFillShapes(primitive_marker_dash_combo_svg_path(), &fillShapes, &error) ||
        !skia_port::LoadSvgFileToStrokePaths(primitive_marker_dash_combo_svg_path(), &strokePaths, &error)) {
        return make_result("dash_and_marker_path_keep_dash_style_and_authored_marker_vertices", false, error);
    }
    if (strokePaths.empty()) {
        return make_result("dash_and_marker_path_keep_dash_style_and_authored_marker_vertices",
                           false,
                           "missing dashed host stroke");
    }

    std::vector<std::pair<float, float>> markerCenters;
    for (const auto& shape : fillShapes) {
        if (shape.node.nodeId != "marker_dash_combo_path") {
            continue;
        }
        const SkRect bounds = shape.skPath.getBounds();
        markerCenters.push_back({(bounds.left() + bounds.right()) * 0.5f,
                                 (bounds.top() + bounds.bottom()) * 0.5f});
    }
    std::sort(markerCenters.begin(), markerCenters.end());

    const auto& hostStroke = strokePaths.front();
    bool ok = strokePaths.size() == 1 &&
              fillShapes.size() == 3 &&
              hostStroke.dashArray.size() == 2 &&
              markerCenters.size() == 3 &&
              std::fabs(hostStroke.dashArray[0] - 12.0f) <= 0.05f &&
              std::fabs(hostStroke.dashArray[1] - 6.0f) <= 0.05f &&
              std::fabs(hostStroke.dashOffset - 3.0f) <= 0.05f;
    if (ok) {
        const std::array<std::pair<float, float>, 3> expected = {
                std::pair<float, float>{26.0f, 40.0f},
                std::pair<float, float>{73.5969f, 41.9222f},
                std::pair<float, float>{133.359f, 23.7947f},
        };
        for (size_t i = 0; i < expected.size(); ++i) {
            ok = ok && std::fabs(markerCenters[i].first - expected[i].first) <= 0.35f &&
                 std::fabs(markerCenters[i].second - expected[i].second) <= 0.35f;
        }
    }

    std::ostringstream oss;
    oss << "fills=" << fillShapes.size()
        << " strokes=" << strokePaths.size()
        << " dashArray=";
    for (size_t i = 0; i < hostStroke.dashArray.size(); ++i) {
        if (i > 0) {
            oss << ",";
        }
        oss << hostStroke.dashArray[i];
    }
    oss << " dashOffset=" << hostStroke.dashOffset << " centers=";
    for (size_t i = 0; i < markerCenters.size(); ++i) {
        if (i > 0) {
            oss << ";";
        }
        oss << "[" << markerCenters[i].first << ", " << markerCenters[i].second << "]";
    }
    return make_result("dash_and_marker_path_keep_dash_style_and_authored_marker_vertices",
                       ok,
                       oss.str());
}

static TestResult test_marker_mid_uses_authored_curve_vertices() {
    std::vector<skia_port::SvgFillShape> fillShapes;
    std::vector<skia_port::SvgStrokePath> strokePaths;
    std::string error;
    if (!skia_port::LoadSvgFileToFillShapes(primitive_path_curve_marker_mid_svg_path(),
                                            &fillShapes,
                                            &error) ||
        !skia_port::LoadSvgFileToStrokePaths(primitive_path_curve_marker_mid_svg_path(),
                                             &strokePaths,
                                             &error)) {
        return make_result("marker_mid_uses_authored_curve_vertices", false, error);
    }

    std::vector<std::pair<float, float>> markerCenters;
    for (const auto& shape : fillShapes) {
        if (shape.node.nodeId != "curve_marker_mid_path") {
            continue;
        }
        const SkRect bounds = shape.skPath.getBounds();
        markerCenters.push_back({(bounds.left() + bounds.right()) * 0.5f,
                                 (bounds.top() + bounds.bottom()) * 0.5f});
    }
    std::sort(markerCenters.begin(), markerCenters.end());

    bool ok = strokePaths.size() == 1 && fillShapes.size() == 3 && markerCenters.size() == 3;
    if (ok) {
        const std::array<std::pair<float, float>, 3> expected = {
                std::pair<float, float>{20.0f, 80.0f},
                std::pair<float, float>{80.0f, 80.0f},
                std::pair<float, float>{140.0f, 80.0f},
        };
        for (size_t i = 0; i < expected.size(); ++i) {
            ok = ok && std::fabs(markerCenters[i].first - expected[i].first) <= 0.25f &&
                 std::fabs(markerCenters[i].second - expected[i].second) <= 0.25f;
        }
    }

    std::ostringstream oss;
    oss << "fills=" << fillShapes.size() << " strokes=" << strokePaths.size() << " centers=";
    for (size_t i = 0; i < markerCenters.size(); ++i) {
        if (i > 0) {
            oss << ";";
        }
        oss << "[" << markerCenters[i].first << ", " << markerCenters[i].second << "]";
    }
    return make_result("marker_mid_uses_authored_curve_vertices", ok, oss.str());
}

static TestResult test_marker_mid_on_closed_subpath_uses_closed_vertices() {
    std::vector<skia_port::SvgFillShape> fillShapes;
    std::vector<skia_port::SvgStrokePath> strokePaths;
    std::string error;
    if (!skia_port::LoadSvgFileToFillShapes(primitive_path_closed_marker_mid_svg_path(),
                                            &fillShapes,
                                            &error) ||
        !skia_port::LoadSvgFileToStrokePaths(primitive_path_closed_marker_mid_svg_path(),
                                             &strokePaths,
                                             &error)) {
        return make_result("marker_mid_on_closed_subpath_uses_closed_vertices", false, error);
    }

    std::vector<std::pair<float, float>> markerCenters;
    for (const auto& shape : fillShapes) {
        if (shape.node.nodeId != "closed_marker_mid_path") {
            continue;
        }
        const SkRect bounds = shape.skPath.getBounds();
        markerCenters.push_back({(bounds.left() + bounds.right()) * 0.5f,
                                 (bounds.top() + bounds.bottom()) * 0.5f});
    }
    std::sort(markerCenters.begin(), markerCenters.end());

    bool ok = strokePaths.size() == 1 && fillShapes.size() == 4 && markerCenters.size() == 4;
    if (ok) {
        const std::array<std::pair<float, float>, 4> expected = {
                std::pair<float, float>{20.0f, 20.0f},
                std::pair<float, float>{20.0f, 60.0f},
                std::pair<float, float>{60.0f, 20.0f},
                std::pair<float, float>{60.0f, 60.0f},
        };
        for (size_t i = 0; i < expected.size(); ++i) {
            ok = ok && std::fabs(markerCenters[i].first - expected[i].first) <= 0.25f &&
                 std::fabs(markerCenters[i].second - expected[i].second) <= 0.25f;
        }
    }

    std::ostringstream oss;
    oss << "fills=" << fillShapes.size() << " strokes=" << strokePaths.size() << " centers=";
    for (size_t i = 0; i < markerCenters.size(); ++i) {
        if (i > 0) {
            oss << ";";
        }
        oss << "[" << markerCenters[i].first << ", " << markerCenters[i].second << "]";
    }
    return make_result("marker_mid_on_closed_subpath_uses_closed_vertices", ok, oss.str());
}

static TestResult test_marker_mid_on_arc_path_uses_authored_arc_endpoint() {
    std::vector<skia_port::SvgFillShape> fillShapes;
    std::vector<skia_port::SvgStrokePath> strokePaths;
    std::string error;
    if (!skia_port::LoadSvgFileToFillShapes(primitive_path_arc_mixed_marker_mid_svg_path(),
                                            &fillShapes,
                                            &error) ||
        !skia_port::LoadSvgFileToStrokePaths(primitive_path_arc_mixed_marker_mid_svg_path(),
                                             &strokePaths,
                                             &error)) {
        return make_result("marker_mid_on_arc_path_uses_authored_arc_endpoint", false, error);
    }

    std::vector<std::pair<float, float>> markerCenters;
    for (const auto& shape : fillShapes) {
        if (shape.node.nodeId != "arc_mixed_marker_path") {
            continue;
        }
        const SkRect bounds = shape.skPath.getBounds();
        markerCenters.push_back({(bounds.left() + bounds.right()) * 0.5f,
                                 (bounds.top() + bounds.bottom()) * 0.5f});
    }
    std::sort(markerCenters.begin(), markerCenters.end());

    bool ok = strokePaths.size() == 1 && fillShapes.size() == 3 && markerCenters.size() == 3;
    if (ok) {
        const std::array<std::pair<float, float>, 3> expected = {
                std::pair<float, float>{20.0f, 80.0f},
                std::pair<float, float>{80.0f, 80.0f},
                std::pair<float, float>{140.0f, 80.0f},
        };
        for (size_t i = 0; i < expected.size(); ++i) {
            ok = ok && std::fabs(markerCenters[i].first - expected[i].first) <= 0.25f &&
                 std::fabs(markerCenters[i].second - expected[i].second) <= 0.25f;
        }
    }

    std::ostringstream oss;
    oss << "fills=" << fillShapes.size() << " strokes=" << strokePaths.size() << " centers=";
    for (size_t i = 0; i < markerCenters.size(); ++i) {
        if (i > 0) {
            oss << ";";
        }
        oss << "[" << markerCenters[i].first << ", " << markerCenters[i].second << "]";
    }
    return make_result("marker_mid_on_arc_path_uses_authored_arc_endpoint", ok, oss.str());
}

static TestResult test_marker_mid_on_relative_path_commands_uses_authored_vertices() {
    std::vector<skia_port::SvgFillShape> fillShapes;
    std::vector<skia_port::SvgStrokePath> strokePaths;
    std::string error;
    if (!skia_port::LoadSvgFileToFillShapes(primitive_path_relative_marker_mid_svg_path(),
                                            &fillShapes,
                                            &error) ||
        !skia_port::LoadSvgFileToStrokePaths(primitive_path_relative_marker_mid_svg_path(),
                                             &strokePaths,
                                             &error)) {
        return make_result("marker_mid_on_relative_path_commands_uses_authored_vertices", false, error);
    }

    std::vector<std::pair<float, float>> markerCenters;
    for (const auto& shape : fillShapes) {
        if (shape.node.nodeId != "relative_marker_mid_path") {
            continue;
        }
        const SkRect bounds = shape.skPath.getBounds();
        markerCenters.push_back({(bounds.left() + bounds.right()) * 0.5f,
                                 (bounds.top() + bounds.bottom()) * 0.5f});
    }
    std::sort(markerCenters.begin(), markerCenters.end());

    bool ok = strokePaths.size() == 1 && fillShapes.size() == 3 && markerCenters.size() == 3;
    if (ok) {
        const std::array<std::pair<float, float>, 3> expected = {
                std::pair<float, float>{20.0f, 80.0f},
                std::pair<float, float>{80.0f, 80.0f},
                std::pair<float, float>{140.0f, 80.0f},
        };
        for (size_t i = 0; i < expected.size(); ++i) {
            ok = ok && std::fabs(markerCenters[i].first - expected[i].first) <= 0.25f &&
                 std::fabs(markerCenters[i].second - expected[i].second) <= 0.25f;
        }
    }

    std::ostringstream oss;
    oss << "fills=" << fillShapes.size() << " strokes=" << strokePaths.size() << " centers=";
    for (size_t i = 0; i < markerCenters.size(); ++i) {
        if (i > 0) {
            oss << ";";
        }
        oss << "[" << markerCenters[i].first << ", " << markerCenters[i].second << "]";
    }
    return make_result("marker_mid_on_relative_path_commands_uses_authored_vertices", ok, oss.str());
}

static TestResult test_marker_mid_on_multicontour_path_stays_per_contour() {
    std::vector<skia_port::SvgFillShape> fillShapes;
    std::vector<skia_port::SvgStrokePath> strokePaths;
    std::string error;
    if (!skia_port::LoadSvgFileToFillShapes(primitive_path_multicontour_marker_svg_path(),
                                            &fillShapes,
                                            &error) ||
        !skia_port::LoadSvgFileToStrokePaths(primitive_path_multicontour_marker_svg_path(),
                                             &strokePaths,
                                             &error)) {
        return make_result("marker_mid_on_multicontour_path_stays_per_contour", false, error);
    }

    std::vector<std::pair<float, float>> markerCenters;
    for (const auto& shape : fillShapes) {
        if (shape.node.nodeId != "multicontour_marker_path") {
            continue;
        }
        const SkRect bounds = shape.skPath.getBounds();
        markerCenters.push_back({(bounds.left() + bounds.right()) * 0.5f,
                                 (bounds.top() + bounds.bottom()) * 0.5f});
    }
    std::sort(markerCenters.begin(), markerCenters.end());

    bool ok = strokePaths.size() == 2 && fillShapes.size() == 6 && markerCenters.size() == 6;
    if (ok) {
        const std::array<std::pair<float, float>, 6> expected = {
                std::pair<float, float>{20.0f, 20.0f},
                std::pair<float, float>{60.0f, 20.0f},
                std::pair<float, float>{60.0f, 60.0f},
                std::pair<float, float>{100.0f, 20.0f},
                std::pair<float, float>{140.0f, 20.0f},
                std::pair<float, float>{140.0f, 60.0f},
        };
        for (size_t i = 0; i < expected.size(); ++i) {
            ok = ok && std::fabs(markerCenters[i].first - expected[i].first) <= 0.25f &&
                 std::fabs(markerCenters[i].second - expected[i].second) <= 0.25f;
        }
    }

    std::ostringstream oss;
    oss << "fills=" << fillShapes.size() << " strokes=" << strokePaths.size() << " centers=";
    for (size_t i = 0; i < markerCenters.size(); ++i) {
        if (i > 0) {
            oss << ";";
        }
        oss << "[" << markerCenters[i].first << ", " << markerCenters[i].second << "]";
    }
    return make_result("marker_mid_on_multicontour_path_stays_per_contour", ok, oss.str());
}

static TestResult test_marker_start_mid_end_on_closed_path_stack_at_closed_vertex() {
    std::vector<skia_port::SvgFillShape> fillShapes;
    std::vector<skia_port::SvgStrokePath> strokePaths;
    std::string error;
    if (!skia_port::LoadSvgFileToFillShapes(primitive_path_closed_all_markers_svg_path(),
                                            &fillShapes,
                                            &error) ||
        !skia_port::LoadSvgFileToStrokePaths(primitive_path_closed_all_markers_svg_path(),
                                             &strokePaths,
                                             &error)) {
        return make_result("marker_start_mid_end_on_closed_path_stack_at_closed_vertex", false, error);
    }

    size_t redCount = 0;
    size_t greenCount = 0;
    size_t blueCount = 0;
    std::vector<std::pair<float, float>> greenCenters;
    std::pair<float, float> redCenter{};
    std::pair<float, float> blueCenter{};

    for (const auto& shape : fillShapes) {
        if (shape.node.nodeId != "closed_all_markers_path") {
            continue;
        }
        const SkRect bounds = shape.skPath.getBounds();
        const std::pair<float, float> center = {
                (bounds.left() + bounds.right()) * 0.5f,
                (bounds.top() + bounds.bottom()) * 0.5f,
        };
        if (shape.r > 0.9f && shape.g < 0.2f && shape.b < 0.2f) {
            ++redCount;
            redCenter = center;
        } else if (shape.g > 0.9f && shape.r < 0.2f && shape.b < 0.2f) {
            ++greenCount;
            greenCenters.push_back(center);
        } else if (shape.b > 0.9f && shape.r < 0.2f && shape.g < 0.2f) {
            ++blueCount;
            blueCenter = center;
        }
    }
    std::sort(greenCenters.begin(), greenCenters.end());

    bool ok = strokePaths.size() == 1 && fillShapes.size() == 6 && redCount == 1 && greenCount == 4 &&
              blueCount == 1;
    if (ok) {
        const std::array<std::pair<float, float>, 4> expectedMid = {
                std::pair<float, float>{20.0f, 20.0f},
                std::pair<float, float>{20.0f, 60.0f},
                std::pair<float, float>{60.0f, 20.0f},
                std::pair<float, float>{60.0f, 60.0f},
        };
        ok = std::fabs(redCenter.first - 20.0f) <= 0.25f &&
             std::fabs(redCenter.second - 20.0f) <= 0.25f &&
             std::fabs(blueCenter.first - 20.0f) <= 0.25f &&
             std::fabs(blueCenter.second - 20.0f) <= 0.25f &&
             greenCenters.size() == expectedMid.size();
        for (size_t i = 0; ok && i < expectedMid.size(); ++i) {
            ok = std::fabs(greenCenters[i].first - expectedMid[i].first) <= 0.25f &&
                 std::fabs(greenCenters[i].second - expectedMid[i].second) <= 0.25f;
        }
    }

    std::ostringstream oss;
    oss << "fills=" << fillShapes.size()
        << " strokes=" << strokePaths.size()
        << " red=" << redCount
        << " green=" << greenCount
        << " blue=" << blueCount
        << " redCenter=[" << redCenter.first << ", " << redCenter.second << "]"
        << " blueCenter=[" << blueCenter.first << ", " << blueCenter.second << "]"
        << " greenCenters=";
    for (size_t i = 0; i < greenCenters.size(); ++i) {
        if (i > 0) {
            oss << ";";
        }
        oss << "[" << greenCenters[i].first << ", " << greenCenters[i].second << "]";
    }
    return make_result("marker_start_mid_end_on_closed_path_stack_at_closed_vertex", ok, oss.str());
}

static TestResult test_marker_relative_arc_multicontour_path_preserves_authored_vertices() {
    std::vector<skia_port::SvgFillShape> fillShapes;
    std::vector<skia_port::SvgStrokePath> strokePaths;
    std::string error;
    if (!skia_port::LoadSvgFileToFillShapes(primitive_path_relative_arc_multicontour_marker_svg_path(),
                                            &fillShapes,
                                            &error) ||
        !skia_port::LoadSvgFileToStrokePaths(primitive_path_relative_arc_multicontour_marker_svg_path(),
                                             &strokePaths,
                                             &error)) {
        return make_result("marker_relative_arc_multicontour_path_preserves_authored_vertices", false, error);
    }

    std::vector<std::pair<float, float>> markerCenters;
    for (const auto& shape : fillShapes) {
        if (shape.node.nodeId != "relative_arc_multicontour_marker_path") {
            continue;
        }
        const SkRect bounds = shape.skPath.getBounds();
        markerCenters.push_back({(bounds.left() + bounds.right()) * 0.5f,
                                 (bounds.top() + bounds.bottom()) * 0.5f});
    }
    std::sort(markerCenters.begin(), markerCenters.end());

    bool ok = strokePaths.size() == 2 && fillShapes.size() == 6 && markerCenters.size() == 6;
    if (ok) {
        const std::array<std::pair<float, float>, 6> expected = {
                std::pair<float, float>{20.0f, 40.0f},
                std::pair<float, float>{20.0f, 80.0f},
                std::pair<float, float>{60.0f, 40.0f},
                std::pair<float, float>{80.0f, 80.0f},
                std::pair<float, float>{100.0f, 80.0f},
                std::pair<float, float>{140.0f, 80.0f},
        };
        for (size_t i = 0; i < expected.size(); ++i) {
            ok = ok && std::fabs(markerCenters[i].first - expected[i].first) <= 0.25f &&
                 std::fabs(markerCenters[i].second - expected[i].second) <= 0.25f;
        }
    }

    std::ostringstream oss;
    oss << "fills=" << fillShapes.size() << " strokes=" << strokePaths.size() << " centers=";
    for (size_t i = 0; i < markerCenters.size(); ++i) {
        if (i > 0) {
            oss << ";";
        }
        oss << "[" << markerCenters[i].first << ", " << markerCenters[i].second << "]";
    }
    return make_result("marker_relative_arc_multicontour_path_preserves_authored_vertices", ok, oss.str());
}

static TestResult test_spaces_svg_capture_preserves_fill_stroke_marker_mix() {
    std::vector<skia_port::SvgFillShape> fillShapes;
    std::vector<skia_port::SvgStrokePath> strokePaths;
    std::vector<skia_port::TessCapturePlan> plans;
    std::string error;
    if (!capture_spaces_svg_plans(&fillShapes, &strokePaths, &plans, &error)) {
        return make_result("spaces_svg_capture_preserves_fill_stroke_marker_mix",
                           false,
                           error);
    }

    size_t completePlans = 0;
    size_t middleOutTrianglePasses = 0;
    size_t bboxPasses = 0;
    size_t strokePatchPasses = 0;
    for (const auto& plan : plans) {
        if (plan.complete) {
            ++completePlans;
        }
        for (const auto& pass : plan.passes) {
            if (pass.programInfo.layout.kind == skia_port::TessLayoutKind::kMiddleOut &&
                pass.programInfo.primitiveType == skia_port::TessPrimitiveType::kTriangles) {
                ++middleOutTrianglePasses;
            }
            if (pass.kind == skia_port::TessPlanPassKind::kCoverBoundingBoxes) {
                ++bboxPasses;
            }
            if (pass.kind == skia_port::TessPlanPassKind::kStrokePatches) {
                ++strokePatchPasses;
            }
        }
    }

    const bool ok = fillShapes.size() == 169 &&
                    strokePaths.size() == 10 &&
                    plans.size() == 179 &&
                    completePlans == 179 &&
                    middleOutTrianglePasses == 169 &&
                    bboxPasses == 157 &&
                    strokePatchPasses == 20;
    std::ostringstream oss;
    oss << "fills=" << fillShapes.size()
        << " strokes=" << strokePaths.size()
        << " plans=" << plans.size()
        << " complete=" << completePlans
        << " middleOutTriangles=" << middleOutTrianglePasses
        << " bboxPasses=" << bboxPasses
        << " strokePatchPasses=" << strokePatchPasses;
    return make_result("spaces_svg_capture_preserves_fill_stroke_marker_mix",
                       ok,
                       oss.str());
}

static TestResult test_spaces_svg_executor_routes_middleout_and_bbox_passes() {
    std::vector<skia_port::SvgFillShape> fillShapes;
    std::vector<skia_port::SvgStrokePath> strokePaths;
    std::vector<skia_port::TessCapturePlan> plans;
    std::string error;
    if (!capture_spaces_svg_plans(&fillShapes, &strokePaths, &plans, &error)) {
        return make_result("spaces_svg_executor_routes_middleout_and_bbox_passes",
                           false,
                           error);
    }

    const skia_port::TessProgramInfo* middleOut = nullptr;
    const skia_port::TessProgramInfo* bbox = nullptr;
    const skia_port::TessProgramInfo* stroke = nullptr;
    for (const auto& plan : plans) {
        for (const auto& pass : plan.passes) {
            if (!middleOut &&
                pass.kind == skia_port::TessPlanPassKind::kStencilWedgePatches) {
                middleOut = &pass.programInfo;
            }
            if (!bbox &&
                pass.kind == skia_port::TessPlanPassKind::kCoverBoundingBoxes) {
                bbox = &pass.programInfo;
            }
            if (!stroke &&
                pass.kind == skia_port::TessPlanPassKind::kStrokePatches) {
                stroke = &pass.programInfo;
            }
        }
    }

    const bool ok = middleOut &&
                    bbox &&
                    stroke &&
                    middleOut->layout.kind == skia_port::TessLayoutKind::kMiddleOut &&
                    middleOut->primitiveType == skia_port::TessPrimitiveType::kTriangles &&
                    bbox->layout.kind == skia_port::TessLayoutKind::kBoundingBox &&
                    stroke->layout.kind == skia_port::TessLayoutKind::kStroke;
    std::ostringstream oss;
    oss << "middleOutLayout="
        << static_cast<int>(middleOut ? middleOut->layout.kind
                                      : skia_port::TessLayoutKind::kUnknown)
        << " middleOutPrimitive="
        << static_cast<int>(middleOut ? middleOut->primitiveType
                                      : skia_port::TessPrimitiveType::kUnknown)
        << " bboxLayout="
        << static_cast<int>(bbox ? bbox->layout.kind : skia_port::TessLayoutKind::kUnknown)
        << " strokeLayout="
        << static_cast<int>(stroke ? stroke->layout.kind : skia_port::TessLayoutKind::kUnknown);
    return make_result("spaces_svg_executor_routes_middleout_and_bbox_passes",
                       ok,
                       oss.str());
}

static std::string render_summary(const std::vector<TestResult>& results) {
    size_t passCount = 0;
    for (const TestResult& result : results) {
        if (result.passed) {
            ++passCount;
        }
    }

    std::ostringstream oss;
    oss << "# Phase 5 Regression Summary\n\n";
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
    results.push_back(test_renderer_support_respects_caps());
    results.push_back(test_render_target_proxy_stencil_gate());
    results.push_back(test_renderer_rejects_coverage_aa());
    results.push_back(test_renderer_accepts_msaa_on_supported_fill());
    results.push_back(test_applied_clip_scissor_from_logical_backing());
    results.push_back(test_clip_apply_sets_scissor_and_clips_bounds());
    results.push_back(test_clip_apply_clipped_out());
    results.push_back(test_clip_apply_marks_stencil_clip());
    results.push_back(test_inverse_fill_uses_backing_store_bounds());
    results.push_back(test_empty_inverse_fill_draw_paint_emits_full_surface_op());
    results.push_back(test_capture_path_draw_plan_applies_dash_before_tessellation());
    results.push_back(test_capture_path_draw_plan_rejects_coverage_aa());
    results.push_back(test_capture_path_draw_plan_accepts_msaa_fill_and_stroke());
    results.push_back(test_prepared_pipeline_observes_scissor_and_stencil_clip());
    results.push_back(test_program_info_tracks_target_view_and_pass_state());
    results.push_back(test_program_info_uses_internal_msaa_count());
    results.push_back(test_program_info_builds_non_gl_stencil_settings());
    results.push_back(test_thread_safe_cache_create_lazy_view_tracks_proxy_state());
    results.push_back(test_lazy_render_target_proxy_instantiates_from_trampoline());
    results.push_back(test_lazy_callback_result_tracks_proxy_and_key_mode());
    results.push_back(test_lazy_render_target_proxy_syncs_unique_key_when_requested());
    results.push_back(test_lazy_render_target_proxy_releases_callback_on_destroy());
    results.push_back(test_marker_defs_drive_fill_shape_geometry());
    results.push_back(test_marker_viewbox_and_stroke_defs_drive_marker_strokes());
    results.push_back(test_marker_subtree_inherits_fill_stroke_and_current_color());
    results.push_back(test_marker_preserve_aspect_ratio_and_orient_variants());
    results.push_back(test_marker_style_combo_preserves_opacity_and_hidden_children());
    results.push_back(test_marker_transform_combo_applies_group_node_and_viewbox_transforms());
    results.push_back(test_dash_and_marker_path_keep_dash_style_and_authored_marker_vertices());
    results.push_back(test_marker_mid_uses_authored_curve_vertices());
    results.push_back(test_marker_mid_on_closed_subpath_uses_closed_vertices());
    results.push_back(test_marker_mid_on_arc_path_uses_authored_arc_endpoint());
    results.push_back(test_marker_mid_on_relative_path_commands_uses_authored_vertices());
    results.push_back(test_marker_mid_on_multicontour_path_stays_per_contour());
    results.push_back(test_marker_start_mid_end_on_closed_path_stack_at_closed_vertex());
    results.push_back(test_marker_relative_arc_multicontour_path_preserves_authored_vertices());
    results.push_back(test_spaces_svg_capture_preserves_fill_stroke_marker_mix());
    results.push_back(test_spaces_svg_executor_routes_middleout_and_bbox_passes());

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
