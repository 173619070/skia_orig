#include "SkiaSvgPathLoader.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <locale>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "ported_skia/include/core/SkRRect.h"

namespace {

enum class PathSourceMode {
    kDirectSkPath,
    kLegacyAdapter,
};

struct ToolConfig {
    std::string svgPath;
    std::string dumpPath;
    bool includeFills = true;
    bool includeStrokes = true;
    PathSourceMode pathSource = PathSourceMode::kDirectSkPath;
};

struct SignatureStyleData {
    skia_port::FillRule fillRule = skia_port::FillRule::kWinding;
    float strokeWidth = 0.0f;
    float strokeMiterLimit = 4.0f;
    skia_port::StrokeCap strokeCap = skia_port::StrokeCap::kButt;
    skia_port::StrokeJoin strokeJoin = skia_port::StrokeJoin::kMiter;
    float dashOffset = 0.0f;
    std::vector<float> dashArray;
    skia_port::Mat3 nodeTransform{};
    float currentColor[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    float resolvedColor[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    float opacity = 1.0f;
    float fillOpacity = 1.0f;
    float strokeOpacity = 1.0f;
};

static void print_usage() {
    std::cerr
            << "Usage: SkiaPathSignatureDump <svgPath> [dumpPath] [options]\n"
            << "Options:\n"
            << "  --fills-only         Dump filled shapes only.\n"
            << "  --strokes-only       Dump stroke paths only.\n"
            << "  --path-source=MODE   direct or legacy. Default direct.\n"
            << "  --aa=MODE            Accepted for parity with plan dump; ignored here.\n"
            << "  --msaa               Accepted for parity with plan dump; ignored here.\n"
            << "  --coverage           Accepted for parity with plan dump; ignored here.\n"
            << "  --vertex-id=false    Accepted for parity with plan dump; ignored here.\n"
            << "  --stencil-clip       Accepted for parity with plan dump; ignored here.\n"
            << "  --infinity-support   Accepted for parity with plan dump; ignored here.\n"
            << "  --viewport=WxH       Accepted for parity with plan dump; ignored here.\n"
            << "  --view-scale=S       Accepted for parity with plan dump; ignored here.\n";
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

static std::string default_dump_path(const std::string& svgPath, PathSourceMode mode) {
    return svgPath + ".skia_" + path_source_name(mode) + ".pathsig.txt";
}

static bool parse_args(int argc, char** argv, ToolConfig* outConfig, std::string* error) {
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
            print_usage();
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
        if (arg == "--msaa" ||
            arg == "--coverage" ||
            arg == "--vertex-id=false" ||
            arg == "--vertex-id=true" ||
            arg == "--stencil-clip" ||
            arg == "--infinity-support" ||
            arg.rfind("--aa=", 0) == 0 ||
            arg.rfind("--viewport=", 0) == 0 ||
            arg.rfind("--view-scale=", 0) == 0) {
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
        if (!arg.empty() && arg[0] == '-') {
            if (error) {
                *error = "unknown option: " + arg;
            }
            return false;
        }
        positional.push_back(arg);
    }

    if (positional.empty()) {
        print_usage();
        if (error) {
            *error = "missing svgPath";
        }
        return false;
    }

    cfg.svgPath = positional[0];
    cfg.dumpPath = (positional.size() >= 2)
            ? positional[1]
            : default_dump_path(cfg.svgPath, cfg.pathSource);
    if (!cfg.includeFills && !cfg.includeStrokes) {
        if (error) {
            *error = "at least one of fills or strokes must be enabled";
        }
        return false;
    }

    *outConfig = std::move(cfg);
    return true;
}

static SkPath select_fill_path(const skia_port::SvgFillShape& shape, PathSourceMode source) {
    if (source == PathSourceMode::kLegacyAdapter) {
        return skia_port::ToSkPath(shape.path);
    }
    return shape.skPath;
}

static SkPath select_stroke_path(const skia_port::SvgStrokePath& stroke,
                                 PathSourceMode source) {
    if (source == PathSourceMode::kLegacyAdapter) {
        return skia_port::ToSkPath(stroke.path);
    }
    return stroke.skPath;
}

static uint32_t float_bits(float value) {
    uint32_t bits = 0;
    static_assert(sizeof(bits) == sizeof(value), "float_bits size mismatch");
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

static std::string hex_u32(uint32_t value) {
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << "0x" << std::hex << std::nouppercase << std::setfill('0') << std::setw(8) << value;
    return oss.str();
}

static std::string hex_f32(float value) {
    return hex_u32(float_bits(value));
}

static skia_port::FillRule fill_rule_from_path(const SkPath& path) {
    switch (path.getFillType()) {
        case SkPathFillType::kEvenOdd:
        case SkPathFillType::kInverseEvenOdd:
            return skia_port::FillRule::kEvenOdd;
        case SkPathFillType::kWinding:
        case SkPathFillType::kInverseWinding:
        default:
            return skia_port::FillRule::kWinding;
    }
}

static char verb_char(SkPathVerb verb) {
    switch (verb) {
        case SkPathVerb::kMove:
            return 'M';
        case SkPathVerb::kLine:
            return 'L';
        case SkPathVerb::kQuad:
            return 'Q';
        case SkPathVerb::kConic:
            return 'O';
        case SkPathVerb::kCubic:
            return 'C';
        case SkPathVerb::kClose:
            return 'Z';
        default:
            return '?';
    }
}

static void write_rect(std::ofstream* out, const SkRect& rect) {
    *out << hex_f32(rect.left()) << "," << hex_f32(rect.top())
         << "," << hex_f32(rect.right()) << "," << hex_f32(rect.bottom());
}

static void write_point(std::ofstream* out, const SkPoint& point) {
    *out << hex_f32(point.x()) << "," << hex_f32(point.y());
}

static void write_mat3(std::ofstream* out, const skia_port::Mat3& matrix) {
    for (int i = 0; i < 9; ++i) {
        if (i > 0) {
            *out << ",";
        }
        *out << hex_f32(matrix.v[i]);
    }
}

static bool write_path_signature(std::ofstream* out,
                                 const char* role,
                                 uint32_t inputIndex,
                                 const skia_port::SvgNodeMetadata& nodeMeta,
                                 const SignatureStyleData& style,
                                 const SkPath& path,
                                 std::string* error) {
    if (!out || !out->good()) {
        if (error) {
            *error = "invalid output stream";
        }
        return false;
    }

    const SkRect tightBounds = path.computeTightBounds();
    const auto verbs = path.verbs();
    const auto points = path.points();
    const auto conicWeights = path.conicWeights();
    SkPoint linePoints[2] = {};
    const bool isLine = path.isLine(linePoints);
    SkRect rectBounds = SkRect::MakeEmpty();
    bool rectClosed = false;
    SkPathDirection rectDirection = SkPathDirection::kCW;
    const bool isRect = path.isRect(&rectBounds, &rectClosed, &rectDirection);
    SkRect ovalBounds = SkRect::MakeEmpty();
    const bool isOval = path.isOval(&ovalBounds);
    SkRRect rrect;
    const bool isRRect = path.isRRect(&rrect);

    *out << "entry=" << inputIndex << "\n";
    *out << "role=" << role << "\n";
    *out << "nodeTag=" << nodeMeta.nodeTag << "\n";
    *out << "nodeId=" << nodeMeta.nodeId << "\n";
    *out << "nodeIndex=" << nodeMeta.nodeIndex << "\n";
    *out << "contourIndex=" << nodeMeta.contourIndex << "\n";
    *out << "fillRule=" << static_cast<uint32_t>(style.fillRule) << "\n";
    *out << "strokeWidth=" << hex_f32(style.strokeWidth) << "\n";
    *out << "strokeMiterLimit=" << hex_f32(style.strokeMiterLimit) << "\n";
    *out << "strokeCap=" << static_cast<uint32_t>(style.strokeCap) << "\n";
    *out << "strokeJoin=" << static_cast<uint32_t>(style.strokeJoin) << "\n";
    *out << "dashOffset=" << hex_f32(style.dashOffset) << "\n";
    *out << "dashArray=";
    for (size_t i = 0; i < style.dashArray.size(); ++i) {
        if (i > 0) {
            *out << ",";
        }
        *out << hex_f32(style.dashArray[i]);
    }
    *out << "\n";
    *out << "nodeTransform=";
    write_mat3(out, style.nodeTransform);
    *out << "\n";
    *out << "currentColor="
         << hex_f32(style.currentColor[0]) << ","
         << hex_f32(style.currentColor[1]) << ","
         << hex_f32(style.currentColor[2]) << ","
         << hex_f32(style.currentColor[3]) << "\n";
    *out << "resolvedColor="
         << hex_f32(style.resolvedColor[0]) << ","
         << hex_f32(style.resolvedColor[1]) << ","
         << hex_f32(style.resolvedColor[2]) << ","
         << hex_f32(style.resolvedColor[3]) << "\n";
    *out << "opacity=" << hex_f32(style.opacity) << "\n";
    *out << "fillOpacity=" << hex_f32(style.fillOpacity) << "\n";
    *out << "strokeOpacity=" << hex_f32(style.strokeOpacity) << "\n";
    *out << "fillType=" << static_cast<uint32_t>(path.getFillType()) << "\n";
    *out << "inverseFill=" << (path.isInverseFillType() ? 1 : 0) << "\n";
    *out << "isFinite=" << (path.isFinite() ? 1 : 0) << "\n";
    *out << "isVolatile=" << (path.isVolatile() ? 1 : 0) << "\n";
    *out << "lastContourClosed=" << (path.isLastContourClosed() ? 1 : 0) << "\n";
    *out << "isLine=" << (isLine ? 1 : 0) << "\n";
    *out << "linePoints=";
    write_point(out, linePoints[0]);
    *out << ";";
    write_point(out, linePoints[1]);
    *out << "\n";
    *out << "isRect=" << (isRect ? 1 : 0) << "\n";
    *out << "rectClosed=" << (rectClosed ? 1 : 0) << "\n";
    *out << "rectDirection=" << static_cast<uint32_t>(rectDirection) << "\n";
    *out << "rectBounds=";
    write_rect(out, rectBounds);
    *out << "\n";
    *out << "isOval=" << (isOval ? 1 : 0) << "\n";
    *out << "ovalBounds=";
    write_rect(out, ovalBounds);
    *out << "\n";
    *out << "isRRect=" << (isRRect ? 1 : 0) << "\n";
    *out << "rrectType=" << static_cast<uint32_t>(isRRect ? rrect.type() : 0) << "\n";
    *out << "rrectBounds=";
    write_rect(out, isRRect ? rrect.rect() : SkRect::MakeEmpty());
    *out << "\n";
    *out << "rrectRadii=";
    for (int i = 0; i < 4; ++i) {
        if (i > 0) {
            *out << ";";
        }
        const SkVector radius = isRRect ? rrect.radii(static_cast<SkRRect::Corner>(i))
                                        : SkVector{0.0f, 0.0f};
        *out << hex_f32(radius.x()) << "," << hex_f32(radius.y());
    }
    *out << "\n";
    *out << "segmentMask=" << hex_u32(path.getSegmentMasks()) << "\n";
    *out << "verbCount=" << verbs.size() << "\n";
    *out << "pointCount=" << points.size() << "\n";
    *out << "conicWeightCount=" << conicWeights.size() << "\n";
    *out << "bounds=";
    write_rect(out, path.getBounds());
    *out << "\n";
    *out << "tightBounds=";
    write_rect(out, tightBounds);
    *out << "\n";

    *out << "verbsText=";
    for (size_t i = 0; i < verbs.size(); ++i) {
        if (i > 0) {
            *out << ",";
        }
        *out << verb_char(verbs[i]);
    }
    *out << "\n";

    *out << "verbsRaw=";
    for (size_t i = 0; i < verbs.size(); ++i) {
        if (i > 0) {
            *out << ",";
        }
        *out << static_cast<uint32_t>(verbs[i]);
    }
    *out << "\n";

    *out << "points=";
    for (size_t i = 0; i < points.size(); ++i) {
        if (i > 0) {
            *out << ";";
        }
        *out << hex_f32(points[i].x()) << "," << hex_f32(points[i].y());
    }
    *out << "\n";

    *out << "conicWeights=";
    for (size_t i = 0; i < conicWeights.size(); ++i) {
        if (i > 0) {
            *out << ",";
        }
        *out << hex_f32(conicWeights[i]);
    }
    *out << "\n";
    *out << "---\n";

    if (!out->good()) {
        if (error) {
            *error = "failed to write path signature dump";
        }
        return false;
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    ToolConfig cfg;
    std::string error;
    if (!parse_args(argc, argv, &cfg, &error)) {
        if (!error.empty()) {
            std::cerr << "[pathsig][error] " << error << std::endl;
            return 1;
        }
        return 0;
    }

    std::vector<skia_port::SvgFillShape> fillShapes;
    std::vector<skia_port::SvgStrokePath> strokePaths;
    if (cfg.includeFills) {
        if (!skia_port::LoadSvgFileToFillShapes(cfg.svgPath, &fillShapes, &error)) {
            std::cerr << "[pathsig][error] failed to load fills: " << error << std::endl;
            return 1;
        }
    }
    if (cfg.includeStrokes) {
        if (!skia_port::LoadSvgFileToStrokePaths(cfg.svgPath, &strokePaths, &error)) {
            std::cerr << "[pathsig][error] failed to load strokes: " << error << std::endl;
            return 1;
        }
    }
    if (fillShapes.empty() && strokePaths.empty()) {
        std::cerr << "[pathsig][error] no shapes selected from SVG" << std::endl;
        return 1;
    }

    std::ofstream out(cfg.dumpPath, std::ios::binary);
    out.imbue(std::locale::classic());
    if (!out.is_open()) {
        std::cerr << "[pathsig][error] failed to open dump path: " << cfg.dumpPath << std::endl;
        return 1;
    }

    out << "format=skia_path_signature_v5\n";
    out << "svg=" << cfg.svgPath << "\n";
    out << "includeFills=" << (cfg.includeFills ? 1 : 0) << "\n";
    out << "includeStrokes=" << (cfg.includeStrokes ? 1 : 0) << "\n";
    out << "---\n";

    uint32_t fillCount = 0;
    uint32_t strokeCount = 0;
    for (size_t i = 0; i < fillShapes.size(); ++i) {
        const SkPath path = select_fill_path(fillShapes[i], cfg.pathSource);
        SignatureStyleData style;
        style.fillRule = fill_rule_from_path(path);
        style.nodeTransform = fillShapes[i].paint.nodeTransform;
        for (int c = 0; c < 4; ++c) {
            style.currentColor[c] = fillShapes[i].paint.currentColor[c];
            style.resolvedColor[c] = fillShapes[i].paint.resolvedColor[c];
        }
        style.opacity = fillShapes[i].paint.opacity;
        style.fillOpacity = fillShapes[i].paint.fillOpacity;
        style.strokeOpacity = fillShapes[i].paint.strokeOpacity;
        if (!write_path_signature(
                    &out,
                    "fill",
                    static_cast<uint32_t>(i),
                    fillShapes[i].node,
                    style,
                    path,
                    &error)) {
            std::cerr << "[pathsig][error] " << error << std::endl;
            return 1;
        }
        ++fillCount;
    }
    for (size_t i = 0; i < strokePaths.size(); ++i) {
        const SkPath path = select_stroke_path(strokePaths[i], cfg.pathSource);
        SignatureStyleData style;
        style.fillRule = fill_rule_from_path(path);
        style.strokeWidth = strokePaths[i].width;
        style.strokeMiterLimit = strokePaths[i].miterLimit;
        switch (strokePaths[i].lineCap) {
            case skia_port::SvgLineCap::kRound:
                style.strokeCap = skia_port::StrokeCap::kRound;
                break;
            case skia_port::SvgLineCap::kSquare:
                style.strokeCap = skia_port::StrokeCap::kSquare;
                break;
            case skia_port::SvgLineCap::kButt:
            default:
                style.strokeCap = skia_port::StrokeCap::kButt;
                break;
        }
        switch (strokePaths[i].lineJoin) {
            case skia_port::SvgLineJoin::kRound:
                style.strokeJoin = skia_port::StrokeJoin::kRound;
                break;
            case skia_port::SvgLineJoin::kBevel:
                style.strokeJoin = skia_port::StrokeJoin::kBevel;
                break;
            case skia_port::SvgLineJoin::kMiter:
            default:
                style.strokeJoin = skia_port::StrokeJoin::kMiter;
                break;
        }
        style.dashOffset = strokePaths[i].dashOffset;
        style.dashArray = strokePaths[i].dashArray;
        style.nodeTransform = strokePaths[i].paint.nodeTransform;
        for (int c = 0; c < 4; ++c) {
            style.currentColor[c] = strokePaths[i].paint.currentColor[c];
            style.resolvedColor[c] = strokePaths[i].paint.resolvedColor[c];
        }
        style.opacity = strokePaths[i].paint.opacity;
        style.fillOpacity = strokePaths[i].paint.fillOpacity;
        style.strokeOpacity = strokePaths[i].paint.strokeOpacity;
        if (!write_path_signature(
                    &out,
                    "stroke",
                    static_cast<uint32_t>(i),
                    strokePaths[i].node,
                    style,
                    path,
                    &error)) {
            std::cerr << "[pathsig][error] " << error << std::endl;
            return 1;
        }
        ++strokeCount;
    }

    out.flush();
    if (!out.good()) {
        std::cerr << "[pathsig][error] failed to flush dump file" << std::endl;
        return 1;
    }

    std::cout << "[pathsig] svg=" << cfg.svgPath
              << " fills=" << fillCount
              << " strokes=" << strokeCount
              << " pathSource=" << path_source_name(cfg.pathSource)
              << " dump=" << cfg.dumpPath
              << std::endl;
    return 0;
}
