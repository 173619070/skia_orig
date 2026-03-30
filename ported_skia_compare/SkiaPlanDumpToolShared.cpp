#include "SkiaPlanDumpToolShared.h"

#include "SkiaGpuOracle.h"
#include "SkiaPlanDumpIO.h"
#include "SkiaSvgPathLoader.h"

#include "ported_skia/include/core/SkRRect.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace skia_port {

namespace {

enum class PathSourceMode {
    kDirectSkPath,
    kLegacyAdapter,
};

struct ToolConfig {
    std::string svgPath;
    std::string dumpPath;
    std::string gpuInputDumpPath;
    std::string gpuProbeDumpPath;
    uint32_t viewportWidth = 1024;
    uint32_t viewportHeight = 768;
    float viewScale = 1.0f;
    bool includeFills = true;
    bool includeStrokes = true;
    AAMode aaType = AAMode::kNone;
    bool vertexIDSupport = true;
    bool hasStencilClip = false;
    bool infinitySupport = false;
    PathSourceMode pathSource = PathSourceMode::kDirectSkPath;
};

static void print_usage(const char* label) {
    std::cerr
            << "Usage: " << label << " <svgPath> [dumpPath] [options]\n"
            << "Options:\n"
            << "  --fills-only         Capture filled shapes only.\n"
            << "  --strokes-only       Capture stroke shapes only.\n"
            << "  --aa=MODE            none, msaa, or coverage. Default none.\n"
            << "  --msaa               Alias for --aa=msaa.\n"
            << "  --coverage           Alias for --aa=coverage (expected to be rejected).\n"
            << "  --vertex-id=false    Force vertexIDSupport=false.\n"
            << "  --stencil-clip       Enable hasStencilClip.\n"
            << "  --infinity-support   Enable infinitySupport.\n"
            << "  --path-source=MODE   direct or legacy. Default direct.\n"
            << "  --gpu-input-dump=PATH   Write raw GPU input bytes + push constants dump.\n"
            << "  --gpu-probe-dump=PATH   Run headless Vulkan probe and dump pre-raster outputs.\n"
            << "  --viewport=WxH       Set device-space clip/viewport. Default 1024x768.\n"
            << "  --view-scale=S       Extra scale factor applied after fit-to-viewport. Default 1.\n";
}

static const char* aa_mode_name(AAMode aa) {
    switch (aa) {
        case AAMode::kMSAA:
            return "msaa";
        case AAMode::kCoverage:
            return "coverage";
        case AAMode::kNone:
        default:
            return "none";
    }
}

static bool parse_aa_mode(std::string_view text, AAMode* outMode) {
    if (!outMode) {
        return false;
    }
    if (text == "none") {
        *outMode = AAMode::kNone;
        return true;
    }
    if (text == "msaa") {
        *outMode = AAMode::kMSAA;
        return true;
    }
    if (text == "coverage") {
        *outMode = AAMode::kCoverage;
        return true;
    }
    return false;
}

static const char* path_source_name(PathSourceMode mode) {
    switch (mode) {
        case PathSourceMode::kLegacyAdapter:
            return "legacy";
        case PathSourceMode::kDirectSkPath:
        default:
            return "direct";
    }
}

static bool parse_path_source(std::string_view text, PathSourceMode* outMode) {
    if (!outMode) {
        return false;
    }
    if (text == "direct") {
        *outMode = PathSourceMode::kDirectSkPath;
        return true;
    }
    if (text == "legacy") {
        *outMode = PathSourceMode::kLegacyAdapter;
        return true;
    }
    return false;
}

static bool parse_u32(std::string_view text, uint32_t* value) {
    if (!value || text.empty()) {
        return false;
    }
    const std::string owned(text);
    char* end = nullptr;
    const unsigned long parsed = std::strtoul(owned.c_str(), &end, 10);
    if (!end || *end != '\0' || parsed > std::numeric_limits<uint32_t>::max()) {
        return false;
    }
    *value = static_cast<uint32_t>(parsed);
    return true;
}

static bool parse_f32(std::string_view text, float* value) {
    if (!value || text.empty()) {
        return false;
    }
    const std::string owned(text);
    char* end = nullptr;
    const float parsed = std::strtof(owned.c_str(), &end);
    if (!end || *end != '\0' || !std::isfinite(parsed)) {
        return false;
    }
    *value = parsed;
    return true;
}

static bool parse_viewport(std::string_view text, uint32_t* width, uint32_t* height) {
    const size_t x = text.find('x');
    if (x == std::string_view::npos || x == 0 || x + 1 >= text.size()) {
        return false;
    }
    uint32_t w = 0;
    uint32_t h = 0;
    if (!parse_u32(text.substr(0, x), &w) || !parse_u32(text.substr(x + 1), &h) ||
        w == 0 || h == 0) {
        return false;
    }
    *width = w;
    *height = h;
    return true;
}

static std::string default_dump_path(const std::string& label, const std::string& svgPath) {
    return svgPath + ".skia_" + label + ".planbin";
}

static bool parse_args(const char* label,
                       int argc,
                       char** argv,
                       ToolConfig* outConfig,
                       std::string* error) {
    if (!outConfig) {
        if (error) {
            *error = "outConfig is null";
        }
        return false;
    }

    ToolConfig cfg;
    std::vector<std::string> positional;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = (argv[i] != nullptr) ? argv[i] : "";
        if (arg.empty()) {
            continue;
        }
        if (arg == "--help" || arg == "-h") {
            print_usage(label);
            return false;
        }
        if (arg == "--fills-only") {
            cfg.includeFills = true;
            cfg.includeStrokes = false;
            continue;
        }
        if (arg == "--strokes-only") {
            cfg.includeFills = false;
            cfg.includeStrokes = true;
            continue;
        }
        if (arg == "--msaa") {
            cfg.aaType = AAMode::kMSAA;
            continue;
        }
        if (arg == "--coverage") {
            cfg.aaType = AAMode::kCoverage;
            continue;
        }
        if (arg.rfind("--aa=", 0) == 0) {
            if (!parse_aa_mode(std::string_view(arg).substr(5), &cfg.aaType)) {
                if (error) {
                    *error = "invalid --aa value: " + arg;
                }
                return false;
            }
            continue;
        }
        if (arg == "--vertex-id=false") {
            cfg.vertexIDSupport = false;
            continue;
        }
        if (arg == "--vertex-id=true") {
            cfg.vertexIDSupport = true;
            continue;
        }
        if (arg == "--stencil-clip") {
            cfg.hasStencilClip = true;
            continue;
        }
        if (arg == "--infinity-support") {
            cfg.infinitySupport = true;
            continue;
        }
        if (arg.rfind("--path-source=", 0) == 0) {
            if (!parse_path_source(std::string_view(arg).substr(14), &cfg.pathSource)) {
                if (error) {
                    *error = "invalid --path-source value: " + arg;
                }
                return false;
            }
            continue;
        }
        if (arg.rfind("--gpu-input-dump=", 0) == 0) {
            cfg.gpuInputDumpPath = arg.substr(17);
            continue;
        }
        if (arg.rfind("--gpu-probe-dump=", 0) == 0) {
            cfg.gpuProbeDumpPath = arg.substr(17);
            continue;
        }
        if (arg.rfind("--viewport=", 0) == 0) {
            if (!parse_viewport(std::string_view(arg).substr(11),
                                &cfg.viewportWidth,
                                &cfg.viewportHeight)) {
                if (error) {
                    *error = "invalid --viewport value: " + arg;
                }
                return false;
            }
            continue;
        }
        if (arg.rfind("--view-scale=", 0) == 0) {
            if (!parse_f32(std::string_view(arg).substr(13), &cfg.viewScale) ||
                cfg.viewScale <= 0.0f) {
                if (error) {
                    *error = "invalid --view-scale value: " + arg;
                }
                return false;
            }
            continue;
        }
        if (!arg.empty() && arg[0] == '-') {
            if (error) {
                *error = "unknown option: " + arg;
            }
            return false;
        }
        positional.push_back(arg);
    }

    if (positional.empty()) {
        print_usage(label);
        if (error) {
            *error = "missing svgPath";
        }
        return false;
    }

    cfg.svgPath = positional[0];
    cfg.dumpPath = (positional.size() >= 2) ? positional[1] : default_dump_path(label, cfg.svgPath);
    if (!cfg.includeFills && !cfg.includeStrokes) {
        if (error) {
            *error = "at least one of fills or strokes must be enabled";
        }
        return false;
    }
    *outConfig = std::move(cfg);
    return true;
}

static void set_matrix(Mat3* out, float sx, float sy, float tx, float ty) {
    if (!out) {
        return;
    }
    out->v[0] = sx;
    out->v[1] = 0.0f;
    out->v[2] = tx;
    out->v[3] = 0.0f;
    out->v[4] = sy;
    out->v[5] = ty;
    out->v[6] = 0.0f;
    out->v[7] = 0.0f;
    out->v[8] = 1.0f;
}

static void expand_bounds_with_point(const Vec2& p,
                                     float* minX,
                                     float* minY,
                                     float* maxX,
                                     float* maxY,
                                     bool* hasAny) {
    *minX = std::min(*minX, p.x);
    *minY = std::min(*minY, p.y);
    *maxX = std::max(*maxX, p.x);
    *maxY = std::max(*maxY, p.y);
    *hasAny = true;
}

static SkPath select_fill_path(const SvgFillShape& shape, PathSourceMode source) {
    if (source == PathSourceMode::kLegacyAdapter) {
        return ToSkPath(shape.path);
    }
    return shape.skPath;
}

static SkPath select_stroke_path(const SvgStrokePath& stroke, PathSourceMode source) {
    if (source == PathSourceMode::kLegacyAdapter) {
        return ToSkPath(stroke.path);
    }
    return stroke.skPath;
}

static RectF to_rectf(const SkRect& rect) {
    return {rect.left(), rect.top(), rect.right(), rect.bottom()};
}

static Vec2 to_vec2(const SkPoint& point) {
    return {point.x(), point.y()};
}

static FillRule fill_rule_from_path(const SkPath& path) {
    switch (path.getFillType()) {
        case SkPathFillType::kEvenOdd:
        case SkPathFillType::kInverseEvenOdd:
            return FillRule::kEvenOdd;
        case SkPathFillType::kWinding:
        case SkPathFillType::kInverseWinding:
        default:
            return FillRule::kWinding;
    }
}

static void capture_input_path_info(const SkPath& path, TessInputPathInfo* outInfo) {
    if (!outInfo) {
        return;
    }

    TessInputPathInfo info;
    info.fillType = static_cast<uint32_t>(path.getFillType());
    info.inverseFill = path.isInverseFillType();
    info.isFinite = path.isFinite();
    info.isVolatile = path.isVolatile();
    info.isLastContourClosed = path.isLastContourClosed();
    info.segmentMask = path.getSegmentMasks();
    info.verbCount = static_cast<uint32_t>(path.countVerbs());
    info.pointCount = static_cast<uint32_t>(path.countPoints());
    info.conicWeightCount = static_cast<uint32_t>(path.conicWeights().size());
    info.bounds = to_rectf(path.getBounds());
    info.tightBounds = to_rectf(path.computeTightBounds());

    SkPoint linePoints[2] = {};
    info.isLine = path.isLine(linePoints);
    if (info.isLine) {
        info.linePoints[0] = to_vec2(linePoints[0]);
        info.linePoints[1] = to_vec2(linePoints[1]);
    }

    SkRect rectBounds = SkRect::MakeEmpty();
    bool rectClosed = false;
    SkPathDirection rectDirection = SkPathDirection::kCW;
    info.isRect = path.isRect(&rectBounds, &rectClosed, &rectDirection);
    if (info.isRect) {
        info.rectClosed = rectClosed;
        info.rectDirection = static_cast<uint32_t>(rectDirection);
        info.rectBounds = to_rectf(rectBounds);
    }

    SkRect ovalBounds = SkRect::MakeEmpty();
    info.isOval = path.isOval(&ovalBounds);
    if (info.isOval) {
        info.ovalBounds = to_rectf(ovalBounds);
    }

    SkRRect rrect;
    info.isRRect = path.isRRect(&rrect);
    if (info.isRRect) {
        info.rrectType = static_cast<uint32_t>(rrect.type());
        info.rrectBounds = to_rectf(rrect.rect());
        for (int i = 0; i < 4; ++i) {
            const SkVector radius = rrect.radii(static_cast<SkRRect::Corner>(i));
            info.rrectRadii[i] = {radius.x(), radius.y()};
        }
    }

    *outInfo = info;
}

static void copy_node_paint_info(const SvgNodePaintInfo& src, TessNodePaintInfo* dst) {
    if (!dst) {
        return;
    }
    dst->nodeTransform = src.nodeTransform;
    for (int i = 0; i < 4; ++i) {
        dst->currentColor[i] = src.currentColor[i];
        dst->resolvedColor[i] = src.resolvedColor[i];
    }
    dst->opacity = src.opacity;
    dst->fillOpacity = src.fillOpacity;
    dst->strokeOpacity = src.strokeOpacity;
}

static bool compute_source_bounds(const std::vector<SvgFillShape>& fillShapes,
                                  const std::vector<SvgStrokePath>& strokePaths,
                                  PathSourceMode pathSource,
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

    for (const SvgFillShape& shape : fillShapes) {
        const SkPath path = select_fill_path(shape, pathSource);
        const SkRect bounds = path.getBounds();
        if (!bounds.isEmpty()) {
            expand_bounds_with_point({bounds.left(), bounds.top()}, minX, minY, maxX, maxY, &hasAny);
            expand_bounds_with_point({bounds.right(), bounds.bottom()},
                                     minX,
                                     minY,
                                     maxX,
                                     maxY,
                                     &hasAny);
        }
    }

    for (const SvgStrokePath& stroke : strokePaths) {
        const SkPath path = select_stroke_path(stroke, pathSource);
        const SkRect bounds = path.getBounds();
        if (!bounds.isEmpty()) {
            expand_bounds_with_point({bounds.left(), bounds.top()}, minX, minY, maxX, maxY, &hasAny);
            expand_bounds_with_point({bounds.right(), bounds.bottom()},
                                     minX,
                                     minY,
                                     maxX,
                                     maxY,
                                     &hasAny);
        }
    }
    return hasAny;
}

static StrokeCap to_stroke_cap(SvgLineCap cap) {
    switch (cap) {
        case SvgLineCap::kRound:
            return StrokeCap::kRound;
        case SvgLineCap::kSquare:
            return StrokeCap::kSquare;
        case SvgLineCap::kButt:
        default:
            return StrokeCap::kButt;
    }
}

static StrokeJoin to_stroke_join(SvgLineJoin join) {
    switch (join) {
        case SvgLineJoin::kRound:
            return StrokeJoin::kRound;
        case SvgLineJoin::kBevel:
            return StrokeJoin::kBevel;
        case SvgLineJoin::kMiter:
        default:
            return StrokeJoin::kMiter;
    }
}

static void make_capture_options(const ToolConfig& cfg,
                                 const std::vector<SvgFillShape>& fillShapes,
                                 const std::vector<SvgStrokePath>& strokePaths,
                                 PatchPrepareOptions* outOptions,
                                 std::string* error) {
    if (!outOptions) {
        if (error) {
            *error = "outOptions is null";
        }
        return;
    }

    float minX = 0.0f;
    float minY = 0.0f;
    float maxX = 0.0f;
    float maxY = 0.0f;
    if (!compute_source_bounds(fillShapes, strokePaths, cfg.pathSource, &minX, &minY, &maxX, &maxY)) {
        if (error) {
            *error = "input set produced no source bounds";
        }
        return;
    }

    const float width = std::max(maxX - minX, 1e-6f);
    const float height = std::max(maxY - minY, 1e-6f);
    const float scale = (1.6f / std::max(width, height)) * cfg.viewScale;
    const float aspectScaleX =
            static_cast<float>(cfg.viewportHeight) / static_cast<float>(cfg.viewportWidth);
    const float cx = (minX + maxX) * 0.5f;
    const float cy = (minY + maxY) * 0.5f;

    const float sxNdc = scale * aspectScaleX;
    const float syNdc = scale;
    const float txNdc = -cx * sxNdc;
    const float tyNdc = -cy * syNdc;
    const float sxDev = sxNdc * (0.5f * static_cast<float>(cfg.viewportWidth));
    const float syDev = syNdc * (0.5f * static_cast<float>(cfg.viewportHeight));
    const float txDev = (txNdc + 1.0f) * (0.5f * static_cast<float>(cfg.viewportWidth));
    const float tyDev = (tyNdc + 1.0f) * (0.5f * static_cast<float>(cfg.viewportHeight));

    PatchPrepareOptions options;
    set_matrix(&options.viewMatrix, sxDev, syDev, txDev, tyDev);
    set_matrix(&options.shaderMatrix, sxDev, syDev, txDev, tyDev);
    set_matrix(&options.pathMatrix, sxDev, syDev, txDev, tyDev);
    options.hasClipConservativeBounds = true;
    options.clipConservativeBounds = {
            0.0f,
            0.0f,
            static_cast<float>(cfg.viewportWidth),
            static_cast<float>(cfg.viewportHeight)};
    options.infinitySupport = cfg.infinitySupport;
    options.vertexIDSupport = cfg.vertexIDSupport;
    options.hasStencilClip = cfg.hasStencilClip;
    options.preChopCurvesIfNecessary = true;
    *outOptions = options;
}

static bool capture_fill_plan(const SvgFillShape& shape,
                              PathSourceMode pathSource,
                              const PathDrawOptions& drawOptions,
                              TessCapturePlan* outPlan,
                              std::string* error) {
    const SkPath path = select_fill_path(shape, pathSource);
    if (!CapturePathDrawPlanOriginalSkia(path, drawOptions, outPlan, error)) {
        return false;
    }
    outPlan->color[0] = shape.r;
    outPlan->color[1] = shape.g;
    outPlan->color[2] = shape.b;
    outPlan->color[3] = shape.a;
    outPlan->node.nodeTag = shape.node.nodeTag;
    outPlan->node.nodeId = shape.node.nodeId;
    outPlan->node.nodeIndex = shape.node.nodeIndex;
    outPlan->node.contourIndex = shape.node.contourIndex;
    capture_input_path_info(path, &outPlan->inputPath);
    outPlan->nodeStyle.fillRule = fill_rule_from_path(path);
    copy_node_paint_info(shape.paint, &outPlan->nodePaint);
    return true;
}

static bool capture_stroke_plan(const SvgStrokePath& stroke,
                                PathSourceMode pathSource,
                                const PathDrawOptions& baseDrawOptions,
                                TessCapturePlan* outPlan,
                                std::string* error) {
    PathDrawOptions drawOptions = baseDrawOptions;
    drawOptions.isStroke = true;
    drawOptions.strokeOptions.width = stroke.width;
    drawOptions.strokeOptions.miterLimit = stroke.miterLimit;
    drawOptions.strokeOptions.cap = to_stroke_cap(stroke.lineCap);
    drawOptions.strokeOptions.join = to_stroke_join(stroke.lineJoin);
    drawOptions.strokeOptions.dashArray = stroke.dashArray;
    drawOptions.strokeOptions.dashOffset = stroke.dashOffset;

    const SkPath path = select_stroke_path(stroke, pathSource);
    if (!CapturePathDrawPlanOriginalSkia(path, drawOptions, outPlan, error)) {
        return false;
    }
    outPlan->color[0] = stroke.r;
    outPlan->color[1] = stroke.g;
    outPlan->color[2] = stroke.b;
    outPlan->color[3] = stroke.a;
    outPlan->node.nodeTag = stroke.node.nodeTag;
    outPlan->node.nodeId = stroke.node.nodeId;
    outPlan->node.nodeIndex = stroke.node.nodeIndex;
    outPlan->node.contourIndex = stroke.node.contourIndex;
    capture_input_path_info(path, &outPlan->inputPath);
    outPlan->nodeStyle.fillRule = fill_rule_from_path(path);
    outPlan->nodeStyle.strokeWidth = stroke.width;
    outPlan->nodeStyle.strokeMiterLimit = stroke.miterLimit;
    outPlan->nodeStyle.strokeCap = to_stroke_cap(stroke.lineCap);
    outPlan->nodeStyle.strokeJoin = to_stroke_join(stroke.lineJoin);
    outPlan->nodeStyle.dashOffset = stroke.dashOffset;
    outPlan->nodeStyle.dashArray = stroke.dashArray;
    copy_node_paint_info(stroke.paint, &outPlan->nodePaint);
    return true;
}

}  // namespace

int RunPlanDumpToolMain(const char* label, int argc, char** argv) {
    ToolConfig cfg;
    std::string error;
    if (!parse_args(label, argc, argv, &cfg, &error)) {
        if (!error.empty()) {
            std::cerr << "[" << label << "][error] " << error << std::endl;
            return 1;
        }
        return 0;
    }

    std::vector<SvgFillShape> fillShapes;
    std::vector<SvgStrokePath> strokePaths;
    if (cfg.includeFills) {
        if (!LoadSvgFileToFillShapes(cfg.svgPath, &fillShapes, &error)) {
            std::cerr << "[" << label << "][error] failed to load fills: " << error << std::endl;
            return 1;
        }
    }
    if (cfg.includeStrokes) {
        if (!LoadSvgFileToStrokePaths(cfg.svgPath, &strokePaths, &error)) {
            std::cerr << "[" << label << "][error] failed to load strokes: " << error
                      << std::endl;
            return 1;
        }
    }
    if (fillShapes.empty() && strokePaths.empty()) {
        std::cerr << "[" << label << "][error] no shapes selected from SVG" << std::endl;
        return 1;
    }

    PatchPrepareOptions patchOptions;
    make_capture_options(cfg, fillShapes, strokePaths, &patchOptions, &error);
    if (!error.empty()) {
        std::cerr << "[" << label << "][error] failed to build capture options: " << error
                  << std::endl;
        return 1;
    }

    PathDrawOptions drawOptions;
    drawOptions.isStroke = false;
    drawOptions.patchOptions = patchOptions;
    drawOptions.aaType = cfg.aaType;

    std::vector<TessCapturePlan> plans;
    plans.reserve(fillShapes.size() + strokePaths.size());

    uint32_t fillCount = 0;
    uint32_t strokeCount = 0;
    for (const SvgFillShape& shape : fillShapes) {
        TessCapturePlan plan;
        error.clear();
        if (!capture_fill_plan(shape, cfg.pathSource, drawOptions, &plan, &error)) {
            std::cerr << "[" << label << "][error] fill capture failed: " << error << std::endl;
            return 1;
        }
        plans.push_back(std::move(plan));
        ++fillCount;
    }

    for (const SvgStrokePath& stroke : strokePaths) {
        TessCapturePlan plan;
        error.clear();
        if (!capture_stroke_plan(stroke, cfg.pathSource, drawOptions, &plan, &error)) {
            std::cerr << "[" << label << "][error] stroke capture failed: " << error
                      << std::endl;
            return 1;
        }
        plans.push_back(std::move(plan));
        ++strokeCount;
    }

    if (!WritePlanDumpFile(cfg.dumpPath, plans, &error)) {
        std::cerr << "[" << label << "][error] failed to write plan dump: " << error
                  << std::endl;
        return 1;
    }

    if (!cfg.gpuInputDumpPath.empty()) {
        GpuInputDump gpuInputDump;
        error.clear();
        if (!BuildGpuInputDump(plans,
                               cfg.viewportWidth,
                               cfg.viewportHeight,
                               &gpuInputDump,
                               &error) ||
            !WriteGpuInputDumpFile(cfg.gpuInputDumpPath, gpuInputDump, &error)) {
            std::cerr << "[" << label << "][error] failed to write gpu input dump: " << error
                      << std::endl;
            return 1;
        }
    }

    if (!cfg.gpuProbeDumpPath.empty()) {
        GpuProbeDump gpuProbeDump;
        error.clear();
        if (!RunGpuProbeDump(plans,
                             cfg.viewportWidth,
                             cfg.viewportHeight,
                             &gpuProbeDump,
                             &error) ||
            !WriteGpuProbeDumpFile(cfg.gpuProbeDumpPath, gpuProbeDump, &error)) {
            std::cerr << "[" << label << "][error] failed to write gpu probe dump: " << error
                      << std::endl;
            return 1;
        }
    }

    uint64_t totalPasses = 0;
    for (const TessCapturePlan& plan : plans) {
        totalPasses += plan.passes.size();
    }

    std::cout << "[" << label << "] svg=" << cfg.svgPath
              << " fills=" << fillCount
              << " strokes=" << strokeCount
              << " plans=" << plans.size()
              << " passes=" << totalPasses
              << " viewport=" << cfg.viewportWidth << "x" << cfg.viewportHeight
              << " viewScale=" << cfg.viewScale
              << " pathSource=" << path_source_name(cfg.pathSource)
              << " aa=" << aa_mode_name(cfg.aaType)
              << " vertexID=" << (cfg.vertexIDSupport ? "true" : "false")
              << " dump=" << cfg.dumpPath
              << (cfg.gpuInputDumpPath.empty() ? "" : (" gpuInput=" + cfg.gpuInputDumpPath))
              << (cfg.gpuProbeDumpPath.empty() ? "" : (" gpuProbe=" + cfg.gpuProbeDumpPath))
              << std::endl;
    return 0;
}

}  // namespace skia_port
