#include "SkiaSvgPathLoader.h"

#include <ported_skia/include/core/SkColor.h>
#include <ported_skia/include/core/SkMatrix.h>
#include <ported_skia/include/core/SkPathBuilder.h>
#include <ported_skia/include/core/SkPoint.h>
#include <ported_skia/include/core/SkRRect.h>
#include <ported_skia/include/core/SkRect.h>
#include <ported_skia/include/core/SkStream.h>
#include <ported_skia/include/utils/SkParse.h>
#include <ported_skia/include/utils/SkParsePath.h>
#include <ported_skia/modules/svg/include/SkSVGAttributeParser.h>
#include <ported_skia/modules/svg/include/SkSVGTypes.h>
#include <ported_skia/src/xml/SkDOM.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace skia_port {

namespace {

// SECTION: helpers

struct MarkerFlags {
    bool start = false;
    bool mid = false;
    bool end = false;
};

struct MarkerRefs {
    std::string startId;
    std::string midId;
    std::string endId;

    bool hasAny() const { return !startId.empty() || !midId.empty() || !endId.empty(); }
};

struct MarkerFillDef {
    SkPath path;
    float currentColor[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    float opacity = 1.0f;
    float fillOpacity = 1.0f;
    float strokeOpacity = 1.0f;
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
};

struct MarkerStrokeDef {
    SkPath path;
    SvgLineCap lineCap = SvgLineCap::kButt;
    SvgLineJoin lineJoin = SvgLineJoin::kMiter;
    std::vector<float> dashArray;
    float dashOffset = 0.0f;
    float width = 1.0f;
    float miterLimit = 4.0f;
    float currentColor[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    float opacity = 1.0f;
    float fillOpacity = 1.0f;
    float strokeOpacity = 1.0f;
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
};

struct MarkerDefinition {
    enum class OrientMode {
        kAuto,
        kAngle,
        kAutoStartReverse,
    };

    float refX = 0.0f;
    float refY = 0.0f;
    bool useStrokeWidthUnits = true;
    OrientMode orient = OrientMode::kAuto;
    float orientDegrees = 0.0f;
    SkMatrix contentMatrix = SkMatrix::I();
    std::vector<MarkerFillDef> fills;
    std::vector<MarkerStrokeDef> strokes;
};

using MarkerContourSet = std::vector<std::vector<SvgMarkerVertex>>;

struct MarkerCatalog {
    std::unordered_map<std::string, MarkerDefinition> definitionsById;
    std::unordered_map<std::string, MarkerFlags> flagsByNodeId;
    std::vector<MarkerFlags> flagsByNodeIndex;
    std::unordered_map<std::string, MarkerRefs> refsByNodeId;
    std::vector<MarkerRefs> refsByNodeIndex;
    std::vector<std::string> idsByNodeIndex;
    std::unordered_map<std::string, MarkerContourSet> authoredMarkerContoursByNodeId;
    std::vector<MarkerContourSet> authoredMarkerContoursByNodeIndex;

    const MarkerDefinition* findDefinition(std::string_view id) const {
        if (id.empty()) {
            return nullptr;
        }
        const auto it = definitionsById.find(std::string(id));
        return it == definitionsById.end() ? nullptr : &it->second;
    }

    MarkerRefs refsForNode(const SvgNodeMetadata& node) const {
        if (!node.nodeId.empty()) {
            const auto byId = refsByNodeId.find(node.nodeId);
            if (byId != refsByNodeId.end()) {
                return byId->second;
            }
        }
        if (node.nodeIndex < refsByNodeIndex.size()) {
            return refsByNodeIndex[node.nodeIndex];
        }
        return {};
    }

    MarkerFlags flagsForNode(const SvgNodeMetadata& node) const {
        if (!node.nodeId.empty()) {
            const auto byId = flagsByNodeId.find(node.nodeId);
            if (byId != flagsByNodeId.end()) {
                return byId->second;
            }
        }
        if (node.nodeIndex < flagsByNodeIndex.size()) {
            return flagsByNodeIndex[node.nodeIndex];
        }
        return {};
    }

    const MarkerContourSet* authoredMarkerContoursForNode(const SvgNodeMetadata& node) const {
        if (!node.nodeId.empty()) {
            const auto byId = authoredMarkerContoursByNodeId.find(node.nodeId);
            if (byId != authoredMarkerContoursByNodeId.end()) {
                return &byId->second;
            }
        }
        if (node.nodeIndex < authoredMarkerContoursByNodeIndex.size() &&
            !authoredMarkerContoursByNodeIndex[node.nodeIndex].empty()) {
            return &authoredMarkerContoursByNodeIndex[node.nodeIndex];
        }
        return nullptr;
    }

    std::string nodeIdForNodeIndex(uint32_t nodeIndex) const {
        if (nodeIndex < idsByNodeIndex.size()) {
            return idsByNodeIndex[nodeIndex];
        }
        return {};
    }
};

static bool parse_svg_path_marker_contours(const char data[], MarkerContourSet* outContours);

struct LengthContext {
    enum class LengthType {
        kHorizontal,
        kVertical,
        kOther,
    };

    SkSize viewport = SkSize::Make(300.0f, 150.0f);

    float resolve(const SkSVGLength& length, LengthType type) const {
        switch (length.unit()) {
            case SkSVGLength::Unit::kNumber:
            case SkSVGLength::Unit::kPX:
                return length.value();
            case SkSVGLength::Unit::kPercentage:
                return length.value() * length_size_for_type(type) / 100.0f;
            default:
                return 0.0f;
        }
    }

    SkRect resolve_rect(const SkSVGLength& x,
                        const SkSVGLength& y,
                        const SkSVGLength& w,
                        const SkSVGLength& h) const {
        return SkRect::MakeXYWH(resolve(x, LengthType::kHorizontal),
                                resolve(y, LengthType::kVertical),
                                resolve(w, LengthType::kHorizontal),
                                resolve(h, LengthType::kVertical));
    }

private:
    float length_size_for_type(LengthType type) const {
        switch (type) {
            case LengthType::kHorizontal:
                return viewport.width();
            case LengthType::kVertical:
                return viewport.height();
            case LengthType::kOther: {
                constexpr float kInvSqrt2 = 1.0f / SK_ScalarSqrt2;
                const float w = viewport.width();
                const float h = viewport.height();
                return kInvSqrt2 * SkScalarSqrt(w * w + h * h);
            }
        }
        return 0.0f;
    }
};

struct TraversalContext {
    LengthContext lengths;
    SkMatrix matrix = SkMatrix::I();
};

class StringStream final : public SkStreamMemory {
public:
    explicit StringStream(const std::string& data) : fData(data), fOffset(0) {}

    size_t read(void* buffer, size_t size) override {
        const size_t remaining = fData.size() - fOffset;
        const size_t toRead = std::min(size, remaining);
        if (buffer && toRead > 0) {
            memcpy(buffer, fData.data() + fOffset, toRead);
        }
        fOffset += toRead;
        return toRead;
    }

    size_t peek(void* buffer, size_t size) const override {
        const size_t remaining = fData.size() - fOffset;
        const size_t toRead = std::min(size, remaining);
        if (buffer && toRead > 0) {
            memcpy(buffer, fData.data() + fOffset, toRead);
        }
        return toRead;
    }

    bool isAtEnd() const override { return fOffset >= fData.size(); }
    bool rewind() override {
        fOffset = 0;
        return true;
    }
    size_t getPosition() const override { return fOffset; }
    bool seek(size_t position) override {
        fOffset = std::min(position, fData.size());
        return true;
    }
    bool move(long offset) override {
        if (offset < 0 && static_cast<size_t>(-offset) > fOffset) {
            fOffset = 0;
        } else {
            const size_t next = offset < 0 ? fOffset - static_cast<size_t>(-offset)
                                           : fOffset + static_cast<size_t>(offset);
            fOffset = std::min(next, fData.size());
        }
        return true;
    }
    size_t getLength() const override { return fData.size(); }
    const void* getMemoryBase() override { return fData.data(); }

private:
    StringStream* onDuplicate() const override { return new StringStream(fData); }
    StringStream* onFork() const override {
        StringStream* copy = new StringStream(fData);
        copy->seek(fOffset);
        return copy;
    }

    std::string fData;
    size_t fOffset;
};

static std::string trim(std::string s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start])) != 0) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1])) != 0) {
        --end;
    }
    return s.substr(start, end - start);
}

static std::string to_lower(std::string s) {
    std::transform(
        s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

template <typename Fn>
static void for_each_style_declaration(const char* style, Fn&& fn) {
    if (!style) {
        return;
    }

    std::stringstream ss(style);
    std::string item;
    while (std::getline(ss, item, ';')) {
        const size_t sep = item.find(':');
        if (sep == std::string::npos) {
            continue;
        }

        const std::string key = to_lower(trim(item.substr(0, sep)));
        const std::string value = trim(item.substr(sep + 1));
        if (key.empty() || value.empty()) {
            continue;
        }

        fn(key, value);
    }
}

static std::string_view local_name(std::string_view qualifiedName) {
    const size_t colon = qualifiedName.find(':');
    return colon == std::string_view::npos ? qualifiedName : qualifiedName.substr(colon + 1);
}

template <typename T>
static std::optional<T> parse_svg_value(const char* value);
static std::optional<SkSVGViewBoxType> parse_viewbox_value(const char* value);
static std::optional<SkSVGPreserveAspectRatio> parse_preserve_aspect_ratio_value(const char* value);
static std::string parse_marker_ref_id(const std::string& value);
static bool parse_marker_orient(const char* value,
                                MarkerDefinition::OrientMode* mode,
                                float* degrees);

static void set_loader_error(std::string* error, const std::string& text) {
    if (error) {
        *error = text;
    }
}

template <size_t N>
static bool string_in_set(std::string_view value, const char* const (&set)[N]) {
    for (const char* candidate : set) {
        if (value == candidate) {
            return true;
        }
    }
    return false;
}

static bool is_xml_or_namespaced_attr(std::string_view qualifiedName) {
    return qualifiedName.find(':') != std::string_view::npos || qualifiedName.rfind("xmlns", 0) == 0;
}

static bool is_ignorable_metadata_attr(std::string_view name) {
    return name == "class" || name == "role" || name.rfind("aria-", 0) == 0;
}

static bool is_supported_shape_tag(std::string_view tag) {
    static constexpr const char* kShapeTags[] = {
            "path", "line", "rect", "circle", "ellipse", "polygon", "polyline",
    };
    return string_in_set(tag, kShapeTags);
}

static bool is_supported_style_host_tag(std::string_view tag) {
    return tag == "svg" || tag == "g" || tag == "marker" || is_supported_shape_tag(tag);
}

static bool is_skipped_metadata_tag(std::string_view tag) {
    static constexpr const char* kMetadataTags[] = {
            "metadata", "title", "desc", "namedview", "RDF", "Work", "format",
            // The minimal subset does not render text; ignore residual text subtrees.
            "text", "tspan",
    };
    return string_in_set(tag, kMetadataTags);
}

static bool is_supported_tag(std::string_view tag) {
    return tag == "svg" || tag == "g" || tag == "defs" || tag == "marker" || is_supported_shape_tag(tag) ||
           is_skipped_metadata_tag(tag);
}

static bool is_supported_presentation_property(std::string_view key) {
    static constexpr const char* kPresentationProps[] = {
            "fill",          "stroke",         "color",             "fill-rule",
            "stroke-linecap","stroke-linejoin","stroke-dasharray",  "visibility",
            "display",       "opacity",        "fill-opacity",      "stroke-opacity",
            "stroke-miterlimit","stroke-width","stroke-dashoffset", "marker-start",
            "marker-mid",    "marker-end",     "overflow",
            // Tolerated and ignored typography leftovers on path-converted text groups.
            "font-size",     "font-style",     "font-weight",       "font-family",
            "text-anchor",   "line-height",    "letter-spacing",    "word-spacing",
            "text-align",
    };
    return string_in_set(key, kPresentationProps);
}

template <typename T>
static bool validate_svg_parseable_value(const char* value) {
    return value && parse_svg_value<T>(value).has_value();
}

static bool validate_svg_paint_value(const char* value) {
    return value && (trim(value) == "inherit" || parse_svg_value<SkSVGPaint>(value).has_value());
}

static bool validate_svg_color_value(const char* value) {
    return value && (trim(value) == "inherit" || parse_svg_value<SkSVGColorType>(value).has_value());
}

static bool validate_svg_display_value(const char* value) {
    return value && (trim(value) == "inherit" || parse_svg_value<SkSVGDisplay>(value).has_value());
}

static bool validate_svg_visibility_value(const char* value) {
    return value && (trim(value) == "inherit" || parse_svg_value<SkSVGVisibility>(value).has_value());
}

static bool validate_marker_ref_value(const char* value) {
    if (!value) {
        return false;
    }
    const std::string normalized = trim(value);
    return normalized == "inherit" || to_lower(normalized) == "none" || !parse_marker_ref_id(normalized).empty();
}

static bool validate_marker_units_value(const char* value) {
    if (!value) {
        return false;
    }
    const std::string normalized = to_lower(trim(value));
    return normalized == "strokewidth" || normalized == "userspaceonuse";
}

static bool validate_marker_orient_value(const char* value) {
    MarkerDefinition::OrientMode orient = MarkerDefinition::OrientMode::kAuto;
    float degrees = 0.0f;
    return value && parse_marker_orient(value, &orient, &degrees);
}

static bool validate_path_data_value(const char* value) {
    return value && SkParsePath::FromSVGString(value).has_value();
}

static bool validate_presentation_property_value(std::string_view tag,
                                                 std::string_view key,
                                                 const char* value,
                                                 std::string* error) {
    const std::string lowerKey = to_lower(std::string(key));
    const std::string trimmed = trim(value ? value : "");
    if (trimmed.empty() || trimmed == "inherit") {
        return true;
    }

    bool valid = false;
    if (lowerKey == "fill" || lowerKey == "stroke") {
        valid = validate_svg_paint_value(value);
    } else if (lowerKey == "color") {
        valid = validate_svg_color_value(value);
    } else if (lowerKey == "fill-rule") {
        valid = validate_svg_parseable_value<SkSVGFillRule>(value);
    } else if (lowerKey == "stroke-linecap") {
        valid = validate_svg_parseable_value<SkSVGLineCap>(value);
    } else if (lowerKey == "stroke-linejoin") {
        valid = validate_svg_parseable_value<SkSVGLineJoin>(value);
    } else if (lowerKey == "stroke-dasharray") {
        valid = validate_svg_parseable_value<SkSVGDashArray>(value);
    } else if (lowerKey == "visibility") {
        valid = validate_svg_visibility_value(value);
    } else if (lowerKey == "display") {
        valid = validate_svg_display_value(value);
    } else if (lowerKey == "opacity" || lowerKey == "fill-opacity" || lowerKey == "stroke-opacity" ||
               lowerKey == "stroke-miterlimit") {
        valid = validate_svg_parseable_value<SkSVGNumberType>(value);
    } else if (lowerKey == "stroke-width" || lowerKey == "stroke-dashoffset") {
        valid = validate_svg_parseable_value<SkSVGLength>(value);
    } else if (lowerKey == "marker-start" || lowerKey == "marker-mid" || lowerKey == "marker-end") {
        valid = is_supported_shape_tag(tag) && validate_marker_ref_value(value);
    } else if (lowerKey == "overflow") {
        const std::string normalized = to_lower(trim(value ? value : ""));
        valid = tag == "marker" && (normalized == "visible" || normalized == "hidden" ||
                                    normalized == "inherit");
    } else if (lowerKey == "font-size" || lowerKey == "font-style" || lowerKey == "font-weight" ||
               lowerKey == "font-family" || lowerKey == "text-anchor" || lowerKey == "line-height" ||
               lowerKey == "letter-spacing" || lowerKey == "word-spacing" || lowerKey == "text-align") {
        valid = true;
    }

    if (!valid) {
        set_loader_error(error,
                         "unsupported value for SVG property '" + lowerKey + "' on <" + std::string(tag) + ">");
    }
    return valid;
}

static bool is_supported_attribute_for_tag(std::string_view tag,
                                           std::string_view qualifiedName,
                                           std::string_view name) {
    if (is_xml_or_namespaced_attr(qualifiedName)) {
        return true;
    }
    if (name == "id" || is_ignorable_metadata_attr(name)) {
        return true;
    }

    if (is_supported_style_host_tag(tag)) {
        if (name == "style" || name == "transform" || is_supported_presentation_property(name)) {
            return true;
        }
    }

    if (tag == "svg") {
        return name == "x" || name == "y" || name == "width" || name == "height" || name == "viewBox" ||
               name == "preserveAspectRatio" || name == "version";
    }
    if (tag == "marker") {
        return name == "markerWidth" || name == "markerHeight" || name == "markerUnits" || name == "refX" ||
               name == "refY" || name == "orient" || name == "viewBox" || name == "preserveAspectRatio";
    }
    if (tag == "path") {
        return name == "d";
    }
    if (tag == "line") {
        return name == "x1" || name == "y1" || name == "x2" || name == "y2";
    }
    if (tag == "rect") {
        return name == "x" || name == "y" || name == "width" || name == "height" || name == "rx" || name == "ry";
    }
    if (tag == "circle") {
        return name == "cx" || name == "cy" || name == "r";
    }
    if (tag == "ellipse") {
        return name == "cx" || name == "cy" || name == "rx" || name == "ry";
    }
    if (tag == "polygon" || tag == "polyline") {
        return name == "points";
    }

    return false;
}

static bool validate_supported_attribute_value(std::string_view tag,
                                               std::string_view name,
                                               const char* value,
                                               std::string* error) {
    if (name == "style") {
        bool ok = true;
        for_each_style_declaration(value, [&](const std::string& key, const std::string& text) {
            if (!ok) {
                return;
            }
            if (!is_supported_presentation_property(key)) {
                set_loader_error(
                        error, "unsupported SVG style property '" + key + "' on <" + std::string(tag) + ">");
                ok = false;
                return;
            }
            ok = validate_presentation_property_value(tag, key, text.c_str(), error);
        });
        return ok;
    }

    if (is_supported_presentation_property(name)) {
        return validate_presentation_property_value(tag, name, value, error);
    }
    if (name == "transform") {
        return validate_svg_parseable_value<SkSVGTransformType>(value);
    }
    if (name == "viewBox") {
        return parse_viewbox_value(value).has_value();
    }
    if (name == "preserveAspectRatio") {
        return parse_preserve_aspect_ratio_value(value).has_value();
    }
    if (name == "markerUnits") {
        return validate_marker_units_value(value);
    }
    if (name == "orient") {
        return validate_marker_orient_value(value);
    }
    if (name == "points") {
        return validate_svg_parseable_value<SkSVGPointsType>(value);
    }
    if (name == "d") {
        return validate_path_data_value(value);
    }
    if (name == "version") {
        return true;
    }

    if (name == "x" || name == "y" || name == "x1" || name == "y1" || name == "x2" || name == "y2" ||
        name == "cx" || name == "cy" || name == "r" || name == "rx" || name == "ry" || name == "width" ||
        name == "height" || name == "markerWidth" || name == "markerHeight" || name == "refX" || name == "refY") {
        return validate_svg_parseable_value<SkSVGLength>(value);
    }

    return true;
}

static bool validate_supported_node_attributes(const SkDOM& dom,
                                              const SkDOM::Node* node,
                                              std::string_view tag,
                                              std::string* error) {
    SkDOM::AttrIter iter(dom, node);
    const char* attrName = nullptr;
    const char* attrValue = nullptr;
    while ((attrName = iter.next(&attrValue)) != nullptr) {
        const std::string_view rawName = attrName;
        const std::string_view name = local_name(rawName);
        if (!is_supported_attribute_for_tag(tag, rawName, name)) {
            set_loader_error(
                    error, "unsupported SVG attribute '" + std::string(rawName) + "' on <" + std::string(tag) + ">");
            return false;
        }
        if (!validate_supported_attribute_value(tag, name, attrValue, error)) {
            if (error && error->empty()) {
                set_loader_error(error,
                                 "unsupported value for SVG attribute '" + std::string(rawName) + "' on <" +
                                         std::string(tag) + ">");
            }
            return false;
        }
    }
    return true;
}

static bool validate_supported_svg_node_recursive(const SkDOM& dom,
                                                  const SkDOM::Node* node,
                                                  bool insideDefs,
                                                  std::string* error) {
    if (!node || dom.getType(node) != SkDOM::kElement_Type) {
        return true;
    }

    const std::string_view tag = local_name(dom.getName(node));
    if (is_skipped_metadata_tag(tag)) {
        return true;
    }

    if (insideDefs && tag != "marker" && tag != "g" && tag != "svg" && tag != "defs" && !is_supported_shape_tag(tag)) {
        return true;
    }

    if (!is_supported_tag(tag)) {
        set_loader_error(error, "unsupported SVG element in minimal subset: <" + std::string(tag) + ">");
        return false;
    }
    if (!validate_supported_node_attributes(dom, node, tag, error)) {
        return false;
    }

    const bool childInsideDefs = insideDefs || tag == "defs";
    for (const SkDOM::Node* child = dom.getFirstChild(node); child; child = dom.getNextSibling(child)) {
        if (!validate_supported_svg_node_recursive(dom, child, childInsideDefs, error)) {
            return false;
        }
    }
    return true;
}

static std::string load_file_text(const std::string& path) {
    std::ifstream in(path, std::ios::in | std::ios::binary);
    if (!in) {
        return {};
    }
    std::ostringstream oss;
    oss << in.rdbuf();
    return oss.str();
}

template <typename T>
static std::optional<T> parse_svg_value(const char* value) {
    return value ? SkSVGAttributeParser::parse<T>(value) : std::optional<T>();
}

static Mat3 to_mat3(const SkMatrix& m) {
    Mat3 out{};
    out.v[0] = m.get(0);
    out.v[1] = m.get(1);
    out.v[2] = m.get(2);
    out.v[3] = m.get(3);
    out.v[4] = m.get(4);
    out.v[5] = m.get(5);
    out.v[6] = m.get(6);
    out.v[7] = m.get(7);
    out.v[8] = m.get(8);
    return out;
}

static std::optional<SkSVGViewBoxType> parse_viewbox_value(const char* value) {
    if (!value) {
        return {};
    }
    SkSVGViewBoxType parsed;
    return SkSVGAttributeParser(value).parseViewBox(&parsed) ? std::optional<SkSVGViewBoxType>(parsed)
                                                             : std::optional<SkSVGViewBoxType>();
}

static std::optional<SkSVGPreserveAspectRatio> parse_preserve_aspect_ratio_value(const char* value) {
    if (!value) {
        return {};
    }
    SkSVGPreserveAspectRatio parsed;
    return SkSVGAttributeParser(value).parsePreserveAspectRatio(&parsed)
               ? std::optional<SkSVGPreserveAspectRatio>(parsed)
               : std::optional<SkSVGPreserveAspectRatio>();
}

static std::optional<SkSVGLength> parse_length_attr(const SkDOM& dom,
                                                    const SkDOM::Node* node,
                                                    const char* name) {
    return parse_svg_value<SkSVGLength>(dom.findAttr(node, name));
}

static std::optional<SkSVGTransformType> parse_transform_attr(const SkDOM& dom,
                                                              const SkDOM::Node* node) {
    return parse_svg_value<SkSVGTransformType>(dom.findAttr(node, "transform"));
}

static SkMatrix compose_matrix(const SkMatrix& parent, const SkMatrix& local) {
    SkMatrix result = parent;
    result.preConcat(local);
    return result;
}

static SkMatrix compute_viewbox_matrix(const SkRect& viewBox,
                                       const SkRect& viewPort,
                                       SkSVGPreserveAspectRatio par);

static bool nearly_equal(const Vec2& a, const Vec2& b, float eps = 1e-6f) {
    return std::fabs(a.x - b.x) <= eps && std::fabs(a.y - b.y) <= eps;
}

// SECTION: style

struct ComputedStyle {
    SkSVGPaint fill = SkSVGPaint(SkSVGColor(SK_ColorBLACK));
    SkSVGPaint stroke = SkSVGPaint(SkSVGPaint::Type::kNone);
    SkSVGColorType currentColor = SK_ColorBLACK;
    SkSVGFillRule fillRule = SkSVGFillRule(SkSVGFillRule::Type::kNonZero);
    SkSVGLineCap lineCap = SkSVGLineCap::kButt;
    SkSVGLineJoin lineJoin = SkSVGLineJoin(SkSVGLineJoin::Type::kMiter);
    SkSVGDashArray dashArray = SkSVGDashArray(SkSVGDashArray::Type::kNone);
    SkSVGLength dashOffset = SkSVGLength(0.0f);
    SkSVGVisibility visibility = SkSVGVisibility(SkSVGVisibility::Type::kVisible);
    SkSVGDisplay display = SkSVGDisplay::kInline;
    float opacity = 1.0f;
    float fillOpacity = 1.0f;
    float strokeOpacity = 1.0f;
    float strokeWidth = 1.0f;
    float strokeMiterLimit = 4.0f;
};

// Marker references are the only remaining url(#...) SVG resource syntax in the trimmed loader.
static std::string parse_marker_ref_id(const std::string& value) {
    const std::string normalized = trim(value);
    if (normalized.empty() || to_lower(normalized) == "none") {
        return {};
    }
    if (normalized.rfind("url(#", 0) == 0 && !normalized.empty() && normalized.back() == ')') {
        return normalized.substr(5, normalized.size() - 6);
    }
    return {};
}

using StyleValueApplyFn = void (*)(ComputedStyle*, const std::string&);

template <typename Parsed, typename Stored, Stored ComputedStyle::*Member>
static void assign_parsed_style_member(ComputedStyle* style, const std::string& text) {
    if (auto parsed = parse_svg_value<Parsed>(text.c_str())) {
        style->*Member = *parsed;
    }
}

struct StyleValueHandler {
    const char* key;
    StyleValueApplyFn apply;
};

static bool apply_direct_presentation_property(ComputedStyle* style,
                                               std::string_view key,
                                               const std::string& text) {
    static const StyleValueHandler kHandlers[] = {
        {"fill",              &assign_parsed_style_member<SkSVGPaint, SkSVGPaint, &ComputedStyle::fill>},
        {"stroke",            &assign_parsed_style_member<SkSVGPaint, SkSVGPaint, &ComputedStyle::stroke>},
        {"color",             &assign_parsed_style_member<SkSVGColorType, SkSVGColorType, &ComputedStyle::currentColor>},
        {"fill-rule",         &assign_parsed_style_member<SkSVGFillRule, SkSVGFillRule, &ComputedStyle::fillRule>},
        {"stroke-linecap",    &assign_parsed_style_member<SkSVGLineCap, SkSVGLineCap, &ComputedStyle::lineCap>},
        {"stroke-linejoin",   &assign_parsed_style_member<SkSVGLineJoin, SkSVGLineJoin, &ComputedStyle::lineJoin>},
        {"stroke-dasharray",  &assign_parsed_style_member<SkSVGDashArray, SkSVGDashArray, &ComputedStyle::dashArray>},
        {"visibility",        &assign_parsed_style_member<SkSVGVisibility, SkSVGVisibility, &ComputedStyle::visibility>},
        {"display",           &assign_parsed_style_member<SkSVGDisplay, SkSVGDisplay, &ComputedStyle::display>},
        {"opacity",           &assign_parsed_style_member<SkSVGNumberType, float, &ComputedStyle::opacity>},
        {"fill-opacity",      &assign_parsed_style_member<SkSVGNumberType, float, &ComputedStyle::fillOpacity>},
        {"stroke-opacity",    &assign_parsed_style_member<SkSVGNumberType, float, &ComputedStyle::strokeOpacity>},
        {"stroke-miterlimit", &assign_parsed_style_member<SkSVGNumberType, float, &ComputedStyle::strokeMiterLimit>},
    };

    for (const StyleValueHandler& handler : kHandlers) {
        if (key == handler.key) {
            handler.apply(style, text);
            return true;
        }
    }

    return false;
}

static void parse_marker_info(const SkDOM& dom,
                              const SkDOM::Node* node,
                              MarkerFlags* flags,
                              MarkerRefs* refs) {
    if (flags) {
        *flags = {};
    }
    if (refs) {
        *refs = {};
    }
    if (const char* value = dom.findAttr(node, "marker-start")) {
        const std::string id = parse_marker_ref_id(value);
        if (flags) {
            flags->start = !id.empty();
        }
        if (refs) {
            refs->startId = id;
        }
    }
    if (const char* value = dom.findAttr(node, "marker-mid")) {
        const std::string id = parse_marker_ref_id(value);
        if (flags) {
            flags->mid = !id.empty();
        }
        if (refs) {
            refs->midId = id;
        }
    }
    if (const char* value = dom.findAttr(node, "marker-end")) {
        const std::string id = parse_marker_ref_id(value);
        if (flags) {
            flags->end = !id.empty();
        }
        if (refs) {
            refs->endId = id;
        }
    }
    for_each_style_declaration(dom.findAttr(node, "style"),
                               [&](const std::string& key, const std::string& value) {
        if (key == "marker-start" && (!flags || !flags->start) && (!refs || refs->startId.empty())) {
            const std::string id = parse_marker_ref_id(value);
            if (flags) {
                flags->start = !id.empty();
            }
            if (refs && refs->startId.empty()) {
                refs->startId = id;
            }
        } else if (key == "marker-mid" && (!flags || !flags->mid) && (!refs || refs->midId.empty())) {
            const std::string id = parse_marker_ref_id(value);
            if (flags) {
                flags->mid = !id.empty();
            }
            if (refs && refs->midId.empty()) {
                refs->midId = id;
            }
        } else if (key == "marker-end" && (!flags || !flags->end) && (!refs || refs->endId.empty())) {
            const std::string id = parse_marker_ref_id(value);
            if (flags) {
                flags->end = !id.empty();
            }
            if (refs && refs->endId.empty()) {
                refs->endId = id;
            }
        }
    });
}

static void apply_presentation_property(ComputedStyle* style,
                                        std::string_view name,
                                        std::string_view value,
                                        std::optional<SkSVGLength>* strokeWidthLength,
                                        std::optional<SkSVGLength>* dashOffsetLength) {
    if (!style) {
        return;
    }
    const std::string key = to_lower(std::string(name));
    const std::string text = trim(std::string(value));
    if (text.empty() || text == "inherit") {
        return;
    }

    if (apply_direct_presentation_property(style, key, text)) {
        return;
    }

    if (key == "stroke-width") {
        if (strokeWidthLength) {
            *strokeWidthLength = parse_svg_value<SkSVGLength>(text.c_str());
        }
    } else if (key == "stroke-dashoffset") {
        if (dashOffsetLength) {
            *dashOffsetLength = parse_svg_value<SkSVGLength>(text.c_str());
        }
    }
}

static ComputedStyle compute_style(const SkDOM& dom,
                                   const SkDOM::Node* node,
                                   const ComputedStyle& parentStyle,
                                   const LengthContext& lengths) {
    ComputedStyle style = parentStyle;
    std::optional<SkSVGLength> strokeWidthLength;
    std::optional<SkSVGLength> dashOffsetLength;
    bool opacitySpecified = false;

    const char* styleAttr = nullptr;
    SkDOM::AttrIter iter(dom, node);
    const char* attrName = nullptr;
    const char* attrValue = nullptr;
    while ((attrName = iter.next(&attrValue)) != nullptr) {
        const std::string_view key = local_name(attrName);
        if (key == "style") {
            styleAttr = attrValue;
            continue;
        }
        opacitySpecified = opacitySpecified || key == "opacity";
        apply_presentation_property(&style, key, attrValue, &strokeWidthLength, &dashOffsetLength);
    }

    for_each_style_declaration(styleAttr, [&](const std::string& key, const std::string& value) {
        opacitySpecified = opacitySpecified || key == "opacity";
        apply_presentation_property(&style, key, value, &strokeWidthLength, &dashOffsetLength);
    });

    if (strokeWidthLength.has_value()) {
        style.strokeWidth = std::max(0.0f, lengths.resolve(*strokeWidthLength, LengthContext::LengthType::kOther));
    }
    if (dashOffsetLength.has_value()) {
        style.dashOffset = *dashOffsetLength;
    }
    if (opacitySpecified) {
        style.opacity *= parentStyle.opacity;
    }

    style.opacity = std::clamp(style.opacity, 0.0f, 1.0f);
    style.fillOpacity = std::clamp(style.fillOpacity, 0.0f, 1.0f);
    style.strokeOpacity = std::clamp(style.strokeOpacity, 0.0f, 1.0f);
    style.strokeMiterLimit = std::max(0.0f, style.strokeMiterLimit);
    return style;
}

static bool is_renderable(const ComputedStyle& style) {
    return style.display != SkSVGDisplay::kNone &&
           style.visibility.type() != SkSVGVisibility::Type::kHidden;
}

static bool resolve_paint(const SkSVGPaint& paint,
                          SkColor currentColor,
                          float opacity,
                          float* r,
                          float* g,
                          float* b,
                          float* a);
static SvgLineCap to_line_cap(SkSVGLineCap cap);
static SvgLineJoin to_line_join(const SkSVGLineJoin& join);

static void write_current_color(SkColor color, float out[4]) {
    out[0] = SkColorGetR(color) / 255.0f;
    out[1] = SkColorGetG(color) / 255.0f;
    out[2] = SkColorGetB(color) / 255.0f;
    out[3] = 1.0f;
}

static void write_style_alpha_fields(const ComputedStyle& style,
                                     float* opacity,
                                     float* fillOpacity,
                                     float* strokeOpacity) {
    *opacity = style.opacity;
    *fillOpacity = style.fillOpacity;
    *strokeOpacity = style.strokeOpacity;
}

static void write_resolved_color(float r, float g, float b, float a, float out[4]) {
    out[0] = r;
    out[1] = g;
    out[2] = b;
    out[3] = a;
}

template <typename T>
static void write_rgba_fields(float r, float g, float b, float a, T* outValue) {
    outValue->r = r;
    outValue->g = g;
    outValue->b = b;
    outValue->a = a;
}

static void write_node_paint_info(const ComputedStyle& style,
                                  const SkMatrix& nodeTransform,
                                  float r,
                                  float g,
                                  float b,
                                  float a,
                                  SvgNodePaintInfo* outPaint) {
    outPaint->nodeTransform = to_mat3(nodeTransform);
    write_current_color(style.currentColor, outPaint->currentColor);
    write_resolved_color(r, g, b, a, outPaint->resolvedColor);
    write_style_alpha_fields(style, &outPaint->opacity, &outPaint->fillOpacity, &outPaint->strokeOpacity);
}

template <typename T>
static void write_marker_style_info(const ComputedStyle& style,
                                    float r,
                                    float g,
                                    float b,
                                    float a,
                                    T* outValue) {
    write_current_color(style.currentColor, outValue->currentColor);
    write_style_alpha_fields(style, &outValue->opacity, &outValue->fillOpacity, &outValue->strokeOpacity);
    write_rgba_fields(r, g, b, a, outValue);
}

static MarkerFillDef make_fallback_marker_fill(const SvgStrokePath& stroke) {
    MarkerFillDef fill;
    std::copy(std::begin(stroke.paint.currentColor), std::end(stroke.paint.currentColor), fill.currentColor);
    fill.opacity = stroke.paint.opacity;
    fill.fillOpacity = stroke.paint.strokeOpacity;
    fill.strokeOpacity = stroke.paint.strokeOpacity;
    write_rgba_fields(stroke.r, stroke.g, stroke.b, stroke.a, &fill);
    return fill;
}

template <typename T>
static void copy_marker_paint_info(const T& markerDef, SvgNodePaintInfo* outPaint) {
    std::copy(std::begin(markerDef.currentColor), std::end(markerDef.currentColor), outPaint->currentColor);
    write_resolved_color(markerDef.r, markerDef.g, markerDef.b, markerDef.a, outPaint->resolvedColor);
    outPaint->opacity = markerDef.opacity;
    outPaint->fillOpacity = markerDef.fillOpacity;
    outPaint->strokeOpacity = markerDef.strokeOpacity;
}

static void assign_scaled_dash_array(const MarkerStrokeDef& strokeDef,
                                     float widthScale,
                                     SvgStrokePath* outStroke) {
    outStroke->dashArray = strokeDef.dashArray;
    if (widthScale != 1.0f && !outStroke->dashArray.empty()) {
        for (float& dash : outStroke->dashArray) {
            dash *= widthScale;
        }
    }
    outStroke->dashOffset = strokeDef.dashOffset * widthScale;
}

static Path skpath_to_legacy_path(const SkPath& path);

template <typename T>
static void initialize_svg_path_output(const SkPath& path, const SvgNodeMetadata& nodeMeta, T* outValue) {
    outValue->skPath = path;
    outValue->path = skpath_to_legacy_path(path);
    outValue->node = nodeMeta;
}

template <typename TOut, typename TMarkerDef>
static bool initialize_marker_output_base(const SvgStrokePath& hostStroke,
                                          const SkPath& markerPath,
                                          const TMarkerDef& markerDef,
                                          TOut* outValue) {
    if (!outValue || markerPath.isEmpty()) {
        return false;
    }
    initialize_svg_path_output(markerPath, hostStroke.node, outValue);
    outValue->paint = hostStroke.paint;
    copy_marker_paint_info(markerDef, &outValue->paint);
    write_rgba_fields(markerDef.r, markerDef.g, markerDef.b, markerDef.a, outValue);
    return true;
}

static bool resolve_fill_paint(const ComputedStyle& style, float* r, float* g, float* b, float* a) {
    return resolve_paint(style.fill, style.currentColor, style.opacity * style.fillOpacity, r, g, b, a);
}

static bool resolve_stroke_paint(const ComputedStyle& style, float* r, float* g, float* b, float* a) {
    return style.strokeWidth > 0.0f &&
           resolve_paint(style.stroke, style.currentColor, style.opacity * style.strokeOpacity, r, g, b, a);
}

template <typename T>
static void write_stroke_style_fields(const ComputedStyle& style,
                                      const LengthContext& lengths,
                                      T* outStroke) {
    outStroke->lineCap = to_line_cap(style.lineCap);
    outStroke->lineJoin = to_line_join(style.lineJoin);
    outStroke->width = style.strokeWidth;
    outStroke->miterLimit = style.strokeMiterLimit;
    outStroke->dashOffset = lengths.resolve(style.dashOffset, LengthContext::LengthType::kOther);
    if (style.dashArray.type() == SkSVGDashArray::Type::kDashArray) {
        for (const SkSVGLength& dash : style.dashArray.dashArray()) {
            const float resolved = lengths.resolve(dash, LengthContext::LengthType::kOther);
            if (resolved > 0.0f) {
                outStroke->dashArray.push_back(resolved);
            }
        }
    }
}

static void unpack_color(SkColor color, float opacity, float* r, float* g, float* b, float* a) {
    *r = static_cast<float>(SkColorGetR(color)) / 255.0f;
    *g = static_cast<float>(SkColorGetG(color)) / 255.0f;
    *b = static_cast<float>(SkColorGetB(color)) / 255.0f;
    *a = std::clamp(static_cast<float>(SkColorGetA(color)) / 255.0f * opacity, 0.0f, 1.0f);
}

static bool resolve_color_paint(const SkSVGColor& color,
                                SkColor currentColor,
                                float opacity,
                                float* r,
                                float* g,
                                float* b,
                                float* a) {
    SkColor resolved = currentColor;
    switch (color.type()) {
        case SkSVGColor::Type::kColor:
            resolved = color.color();
            break;
        case SkSVGColor::Type::kCurrentColor:
            resolved = currentColor;
            break;
        default:
            return false;
    }
    unpack_color(resolved, opacity, r, g, b, a);
    return *a > 0.0f;
}

static bool resolve_paint(const SkSVGPaint& paint,
                          SkColor currentColor,
                          float opacity,
                          float* r,
                          float* g,
                          float* b,
                          float* a) {
    switch (paint.type()) {
        case SkSVGPaint::Type::kNone:
            return false;
        case SkSVGPaint::Type::kColor:
            return resolve_color_paint(paint.color(), currentColor, opacity, r, g, b, a);
        default:
            return false;
    }
}

static SvgLineCap to_line_cap(SkSVGLineCap cap) {
    switch (cap) {
        case SkSVGLineCap::kRound:
            return SvgLineCap::kRound;
        case SkSVGLineCap::kSquare:
            return SvgLineCap::kSquare;
        case SkSVGLineCap::kButt:
        default:
            return SvgLineCap::kButt;
    }
}

static SvgLineJoin to_line_join(const SkSVGLineJoin& join) {
    switch (join.type()) {
        case SkSVGLineJoin::Type::kRound:
            return SvgLineJoin::kRound;
        case SkSVGLineJoin::Type::kBevel:
            return SvgLineJoin::kBevel;
        case SkSVGLineJoin::Type::kMiter:
        default:
            return SvgLineJoin::kMiter;
    }
}

static FillRule to_fill_rule(const SkSVGFillRule& fillRule) {
    return fillRule.type() == SkSVGFillRule::Type::kEvenOdd ? FillRule::kEvenOdd : FillRule::kWinding;
}

// SECTION: geometry

static float point_line_distance_sq(const Vec2& p, const Vec2& a, const Vec2& b) {
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    const float lenSq = dx * dx + dy * dy;
    if (lenSq <= 1e-12f) {
        const float ex = p.x - a.x;
        const float ey = p.y - a.y;
        return ex * ex + ey * ey;
    }
    const float t = ((p.x - a.x) * dx + (p.y - a.y) * dy) / lenSq;
    const float qx = a.x + t * dx;
    const float qy = a.y + t * dy;
    const float ex = p.x - qx;
    const float ey = p.y - qy;
    return ex * ex + ey * ey;
}

static void flatten_quad_recursive(const Vec2& p0,
                                   const Vec2& c,
                                   const Vec2& p2,
                                   float toleranceSq,
                                   int depth,
                                   std::vector<Vec2>* outPoints) {
    if (depth >= 12 || point_line_distance_sq(c, p0, p2) <= toleranceSq) {
        outPoints->push_back(p2);
        return;
    }

    const Vec2 p01{(p0.x + c.x) * 0.5f, (p0.y + c.y) * 0.5f};
    const Vec2 p12{(c.x + p2.x) * 0.5f, (c.y + p2.y) * 0.5f};
    const Vec2 mid{(p01.x + p12.x) * 0.5f, (p01.y + p12.y) * 0.5f};
    flatten_quad_recursive(p0, p01, mid, toleranceSq, depth + 1, outPoints);
    flatten_quad_recursive(mid, p12, p2, toleranceSq, depth + 1, outPoints);
}

static void flatten_cubic_recursive(const Vec2& p0,
                                    const Vec2& c1,
                                    const Vec2& c2,
                                    const Vec2& p3,
                                    float toleranceSq,
                                    int depth,
                                    std::vector<Vec2>* outPoints) {
    const float d1 = point_line_distance_sq(c1, p0, p3);
    const float d2 = point_line_distance_sq(c2, p0, p3);
    if (depth >= 12 || (d1 <= toleranceSq && d2 <= toleranceSq)) {
        outPoints->push_back(p3);
        return;
    }

    const Vec2 p01{(p0.x + c1.x) * 0.5f, (p0.y + c1.y) * 0.5f};
    const Vec2 p12{(c1.x + c2.x) * 0.5f, (c1.y + c2.y) * 0.5f};
    const Vec2 p23{(c2.x + p3.x) * 0.5f, (c2.y + p3.y) * 0.5f};
    const Vec2 p012{(p01.x + p12.x) * 0.5f, (p01.y + p12.y) * 0.5f};
    const Vec2 p123{(p12.x + p23.x) * 0.5f, (p12.y + p23.y) * 0.5f};
    const Vec2 mid{(p012.x + p123.x) * 0.5f, (p012.y + p123.y) * 0.5f};
    flatten_cubic_recursive(p0, p01, p012, mid, toleranceSq, depth + 1, outPoints);
    flatten_cubic_recursive(mid, p123, p23, p3, toleranceSq, depth + 1, outPoints);
}

static void flatten_conic(const Vec2& p0,
                          const Vec2& c,
                          const Vec2& p2,
                          float w,
                          float toleranceSq,
                          std::vector<Vec2>* outPoints) {
    SkPoint quads[33];
    const int quadCount = SkPath::ConvertConicToQuads(SkPoint::Make(p0.x, p0.y),
                                                      SkPoint::Make(c.x, c.y),
                                                      SkPoint::Make(p2.x, p2.y),
                                                      w,
                                                      quads,
                                                      1);
    const int pointCount = 2 * quadCount + 1;
    for (int i = 0; i + 2 < pointCount; i += 2) {
        std::vector<Vec2> quadPoints;
        quadPoints.reserve(12);
        quadPoints.push_back({quads[i].x(), quads[i].y()});
        flatten_quad_recursive({quads[i].x(), quads[i].y()},
                               {quads[i + 1].x(), quads[i + 1].y()},
                               {quads[i + 2].x(), quads[i + 2].y()},
                               toleranceSq,
                               0,
                               &quadPoints);
        for (size_t j = 1; j < quadPoints.size(); ++j) {
            outPoints->push_back(quadPoints[j]);
        }
    }
}

static void push_unique_point(std::vector<Vec2>* points, const Vec2& p) {
    if (points->empty() || !nearly_equal(points->back(), p)) {
        points->push_back(p);
    }
}

static void apply_fill_type(const ComputedStyle& style, SkPath* path) {
    path->setFillType(style.fillRule.type() == SkSVGFillRule::Type::kEvenOdd ? SkPathFillType::kEvenOdd
                                                                              : SkPathFillType::kWinding);
}

static std::tuple<float, float> resolve_optional_radii(const std::optional<SkSVGLength>& optRx,
                                                       const std::optional<SkSVGLength>& optRy,
                                                       const LengthContext& lengths) {
    const float rx = optRx.has_value() ? lengths.resolve(*optRx, LengthContext::LengthType::kHorizontal) : 0.0f;
    const float ry = optRy.has_value() ? lengths.resolve(*optRy, LengthContext::LengthType::kVertical) : 0.0f;
    return std::make_tuple(optRx.has_value() ? rx : ry, optRy.has_value() ? ry : rx);
}

static Path skpath_to_legacy_path(const SkPath& path) {
    Path legacy;
    legacy.setFillRule(path.getFillType() == SkPathFillType::kEvenOdd ||
                               path.getFillType() == SkPathFillType::kInverseEvenOdd
                           ? FillRule::kEvenOdd
                           : FillRule::kWinding);
    legacy.setInverseFill(path.isInverseFillType());

    const auto verbs = path.verbs();
    const auto points = path.points();
    const auto conics = path.conicWeights();
    size_t pointIndex = 0;
    size_t conicIndex = 0;

    for (SkPathVerb verb : verbs) {
        switch (verb) {
            case SkPathVerb::kMove:
                legacy.moveTo(points[pointIndex].x(), points[pointIndex].y());
                ++pointIndex;
                break;
            case SkPathVerb::kLine:
                legacy.lineTo(points[pointIndex].x(), points[pointIndex].y());
                ++pointIndex;
                break;
            case SkPathVerb::kQuad:
                legacy.quadTo(points[pointIndex].x(),
                              points[pointIndex].y(),
                              points[pointIndex + 1].x(),
                              points[pointIndex + 1].y());
                pointIndex += 2;
                break;
            case SkPathVerb::kConic:
                legacy.conicTo(points[pointIndex].x(),
                               points[pointIndex].y(),
                               points[pointIndex + 1].x(),
                               points[pointIndex + 1].y(),
                               conics[conicIndex]);
                pointIndex += 2;
                ++conicIndex;
                break;
            case SkPathVerb::kCubic:
                legacy.cubicTo(points[pointIndex].x(),
                               points[pointIndex].y(),
                               points[pointIndex + 1].x(),
                               points[pointIndex + 1].y(),
                               points[pointIndex + 2].x(),
                               points[pointIndex + 2].y());
                pointIndex += 3;
                break;
            case SkPathVerb::kClose:
                legacy.close();
                break;
            default:
                break;
        }
    }

    return legacy;
}

static void split_path_into_contours(const SkPath& path, std::vector<SkPath>* outContours) {
    outContours->clear();
    const auto verbs = path.verbs();
    const auto points = path.points();
    const auto conics = path.conicWeights();
    size_t pointIndex = 0;
    size_t conicIndex = 0;
    size_t verbCount = 0;
    SkPathBuilder builder;
    builder.setFillType(path.getFillType());

    auto flush = [&]() {
        if (verbCount == 0) {
            return;
        }
        SkPath contour = RestoreAnalyticSkPath(builder.detach());
        if (!contour.isEmpty()) {
            outContours->push_back(std::move(contour));
        }
        builder = SkPathBuilder();
        builder.setFillType(path.getFillType());
        verbCount = 0;
    };

    for (SkPathVerb verb : verbs) {
        switch (verb) {
            case SkPathVerb::kMove:
                flush();
                builder.moveTo(points[pointIndex]);
                ++pointIndex;
                ++verbCount;
                break;
            case SkPathVerb::kLine:
                builder.lineTo(points[pointIndex]);
                ++pointIndex;
                ++verbCount;
                break;
            case SkPathVerb::kQuad:
                builder.quadTo(points[pointIndex], points[pointIndex + 1]);
                pointIndex += 2;
                ++verbCount;
                break;
            case SkPathVerb::kConic:
                builder.conicTo(points[pointIndex], points[pointIndex + 1], conics[conicIndex]);
                pointIndex += 2;
                ++conicIndex;
                ++verbCount;
                break;
            case SkPathVerb::kCubic:
                builder.cubicTo(points[pointIndex], points[pointIndex + 1], points[pointIndex + 2]);
                pointIndex += 3;
                ++verbCount;
                break;
            case SkPathVerb::kClose:
                builder.close();
                ++verbCount;
                break;
            default:
                break;
        }
    }

    flush();
}

static bool flatten_skpath_to_points(const SkPath& contourPath,
                                     float tolerance,
                                     std::vector<Vec2>* outPoints,
                                     bool* outClosed) {
    if (!outPoints || !outClosed) {
        return false;
    }

    outPoints->clear();
    *outClosed = false;

    const auto verbs = contourPath.verbs();
    const auto points = contourPath.points();
    const auto conics = contourPath.conicWeights();
    const float toleranceSq = tolerance * tolerance;

    size_t pointIndex = 0;
    size_t conicIndex = 0;
    Vec2 current{};
    Vec2 start{};
    bool hasCurrent = false;

    for (SkPathVerb verb : verbs) {
        switch (verb) {
            case SkPathVerb::kMove:
                current = {points[pointIndex].x(), points[pointIndex].y()};
                start = current;
                hasCurrent = true;
                push_unique_point(outPoints, current);
                ++pointIndex;
                break;
            case SkPathVerb::kLine:
                if (hasCurrent) {
                    current = {points[pointIndex].x(), points[pointIndex].y()};
                    push_unique_point(outPoints, current);
                }
                ++pointIndex;
                break;
            case SkPathVerb::kQuad:
                if (hasCurrent) {
                    std::vector<Vec2> flat;
                    flat.push_back(current);
                    flatten_quad_recursive(current,
                                           {points[pointIndex].x(), points[pointIndex].y()},
                                           {points[pointIndex + 1].x(), points[pointIndex + 1].y()},
                                           toleranceSq,
                                           0,
                                           &flat);
                    for (size_t i = 1; i < flat.size(); ++i) {
                        push_unique_point(outPoints, flat[i]);
                    }
                    current = {points[pointIndex + 1].x(), points[pointIndex + 1].y()};
                }
                pointIndex += 2;
                break;
            case SkPathVerb::kConic:
                if (hasCurrent) {
                    std::vector<Vec2> flat;
                    flat.push_back(current);
                    flatten_conic(current,
                                  {points[pointIndex].x(), points[pointIndex].y()},
                                  {points[pointIndex + 1].x(), points[pointIndex + 1].y()},
                                  conics[conicIndex],
                                  toleranceSq,
                                  &flat);
                    for (size_t i = 1; i < flat.size(); ++i) {
                        push_unique_point(outPoints, flat[i]);
                    }
                    current = {points[pointIndex + 1].x(), points[pointIndex + 1].y()};
                }
                pointIndex += 2;
                ++conicIndex;
                break;
            case SkPathVerb::kCubic:
                if (hasCurrent) {
                    std::vector<Vec2> flat;
                    flat.push_back(current);
                    flatten_cubic_recursive(current,
                                            {points[pointIndex].x(), points[pointIndex].y()},
                                            {points[pointIndex + 1].x(), points[pointIndex + 1].y()},
                                            {points[pointIndex + 2].x(), points[pointIndex + 2].y()},
                                            toleranceSq,
                                            0,
                                            &flat);
                    for (size_t i = 1; i < flat.size(); ++i) {
                        push_unique_point(outPoints, flat[i]);
                    }
                    current = {points[pointIndex + 2].x(), points[pointIndex + 2].y()};
                }
                pointIndex += 3;
                break;
            case SkPathVerb::kClose:
                *outClosed = true;
                if (!outPoints->empty() && nearly_equal(outPoints->front(), outPoints->back())) {
                    outPoints->pop_back();
                }
                current = start;
                break;
            default:
                break;
        }
    }

    return outPoints->size() >= 2;
}

static SkPath make_poly_path(const std::vector<SkPoint>& points, bool closed) {
    SkPathBuilder builder;
    if (points.empty()) {
        return builder.detach();
    }
    builder.moveTo(points.front());
    for (size_t i = 1; i < points.size(); ++i) {
        builder.lineTo(points[i]);
    }
    if (closed) {
        builder.close();
    }
    return builder.detach();
}

static SkSVGLength parse_length_or(const SkDOM& dom,
                                   const SkDOM::Node* node,
                                   const char* attr,
                                   float fallbackValue = 0.0f,
                                   SkSVGLength::Unit fallbackUnit = SkSVGLength::Unit::kNumber) {
    return parse_length_attr(dom, node, attr).value_or(SkSVGLength(fallbackValue, fallbackUnit));
}

static float resolve_attr_length(const SkDOM& dom,
                                 const SkDOM::Node* node,
                                 const char* attr,
                                 const LengthContext& lengths,
                                 LengthContext::LengthType type,
                                 float fallbackValue = 0.0f,
                                 SkSVGLength::Unit fallbackUnit = SkSVGLength::Unit::kNumber) {
    return lengths.resolve(parse_length_or(dom, node, attr, fallbackValue, fallbackUnit), type);
}

static bool build_line_shape_path(const SkDOM& dom,
                                  const SkDOM::Node* node,
                                  const LengthContext& lengths,
                                  SkPath* outPath) {
    if (!outPath) {
        return false;
    }
    *outPath = SkPath::Line(
            SkPoint::Make(resolve_attr_length(dom, node, "x1", lengths, LengthContext::LengthType::kHorizontal),
                          resolve_attr_length(dom, node, "y1", lengths, LengthContext::LengthType::kVertical)),
            SkPoint::Make(resolve_attr_length(dom, node, "x2", lengths, LengthContext::LengthType::kHorizontal),
                          resolve_attr_length(dom, node, "y2", lengths, LengthContext::LengthType::kVertical)));
    return !outPath->isEmpty();
}

static bool build_rect_shape_path(const SkDOM& dom,
                                  const SkDOM::Node* node,
                                  const LengthContext& lengths,
                                  SkPath* outPath) {
    if (!outPath) {
        return false;
    }
    const SkRect rect = lengths.resolve_rect(parse_length_or(dom, node, "x"),
                                             parse_length_or(dom, node, "y"),
                                             parse_length_or(dom, node, "width"),
                                             parse_length_or(dom, node, "height"));
    if (rect.width() <= 0.0f || rect.height() <= 0.0f) {
        return false;
    }
    const auto [rx, ry] =
            resolve_optional_radii(parse_length_attr(dom, node, "rx"), parse_length_attr(dom, node, "ry"), lengths);
    *outPath =
            SkPath::RRect(SkRRect::MakeRectXY(rect, std::min(rx, rect.width() * 0.5f), std::min(ry, rect.height() * 0.5f)));
    return !outPath->isEmpty();
}

static bool build_circle_shape_path(const SkDOM& dom,
                                    const SkDOM::Node* node,
                                    const LengthContext& lengths,
                                    SkPath* outPath) {
    if (!outPath) {
        return false;
    }
    const float radius = resolve_attr_length(dom, node, "r", lengths, LengthContext::LengthType::kOther);
    if (radius <= 0.0f) {
        return false;
    }
    *outPath = SkPath::Circle(resolve_attr_length(dom, node, "cx", lengths, LengthContext::LengthType::kHorizontal),
                              resolve_attr_length(dom, node, "cy", lengths, LengthContext::LengthType::kVertical),
                              radius);
    return !outPath->isEmpty();
}

static bool build_ellipse_shape_path(const SkDOM& dom,
                                     const SkDOM::Node* node,
                                     const LengthContext& lengths,
                                     SkPath* outPath) {
    if (!outPath) {
        return false;
    }
    const float cx = resolve_attr_length(dom, node, "cx", lengths, LengthContext::LengthType::kHorizontal);
    const float cy = resolve_attr_length(dom, node, "cy", lengths, LengthContext::LengthType::kVertical);
    const auto [rx, ry] =
            resolve_optional_radii(parse_length_attr(dom, node, "rx"), parse_length_attr(dom, node, "ry"), lengths);
    if (rx <= 0.0f || ry <= 0.0f) {
        return false;
    }
    *outPath = SkPath::Oval(SkRect::MakeXYWH(cx - rx, cy - ry, rx * 2.0f, ry * 2.0f));
    return !outPath->isEmpty();
}

static bool build_poly_shape_path(const SkDOM& dom,
                                  const SkDOM::Node* node,
                                  bool closed,
                                  SkPath* outPath) {
    if (!outPath) {
        return false;
    }
    const char* pointsAttr = dom.findAttr(node, "points");
    auto points = parse_svg_value<SkSVGPointsType>(pointsAttr);
    if (!points.has_value() || points->empty()) {
        return false;
    }
    *outPath = make_poly_path(*points, closed);
    return !outPath->isEmpty();
}

static bool build_shape_path(const SkDOM& dom,
                             const SkDOM::Node* node,
                             std::string_view name,
                             const LengthContext& lengths,
                             const ComputedStyle& style,
                             SkPath* outPath) {
    if (!outPath) {
        return false;
    }

    SkPath path;
    if (name == "path") {
        const char* d = dom.findAttr(node, "d");
        if (!d) {
            return false;
        }
        auto parsed = SkParsePath::FromSVGString(d);
        if (!parsed.has_value()) {
            return false;
        }
        path = *parsed;
    } else if (name == "line") {
        if (!build_line_shape_path(dom, node, lengths, &path)) {
            return false;
        }
    } else if (name == "rect") {
        if (!build_rect_shape_path(dom, node, lengths, &path)) {
            return false;
        }
    } else if (name == "circle") {
        if (!build_circle_shape_path(dom, node, lengths, &path)) {
            return false;
        }
    } else if (name == "ellipse") {
        if (!build_ellipse_shape_path(dom, node, lengths, &path)) {
            return false;
        }
    } else if (name == "polygon" || name == "polyline") {
        if (!build_poly_shape_path(dom, node, name == "polygon", &path)) {
            return false;
        }
    } else {
        return false;
    }

    apply_fill_type(style, &path);
    *outPath = path;
    return !path.isEmpty();
}

static void append_fill_shape(const SkPath& path,
                              const ComputedStyle& style,
                              const SkMatrix& nodeTransform,
                              const SvgNodeMetadata& nodeMeta,
                              std::vector<SvgFillShape>* outShapes) {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
    if (!resolve_fill_paint(style, &r, &g, &b, &a)) {
        return;
    }
    SvgFillShape shape;
    initialize_svg_path_output(path, nodeMeta, &shape);
    write_node_paint_info(style, nodeTransform, r, g, b, a, &shape.paint);
    write_rgba_fields(r, g, b, a, &shape);
    outShapes->push_back(std::move(shape));
}

static void append_marker_draw_defs(const SkPath& path,
                                    const ComputedStyle& style,
                                    const LengthContext& lengths,
                                    std::vector<MarkerFillDef>* outFills,
                                    std::vector<MarkerStrokeDef>* outStrokes) {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
    if (outFills && resolve_fill_paint(style, &r, &g, &b, &a)) {
        MarkerFillDef fill;
        fill.path = path;
        write_marker_style_info(style, r, g, b, a, &fill);
        outFills->push_back(std::move(fill));
    }

    r = 0.0f;
    g = 0.0f;
    b = 0.0f;
    a = 1.0f;
    if (outStrokes && resolve_stroke_paint(style, &r, &g, &b, &a)) {
        MarkerStrokeDef stroke;
        stroke.path = path;
        write_marker_style_info(style, r, g, b, a, &stroke);
        write_stroke_style_fields(style, lengths, &stroke);
        outStrokes->push_back(std::move(stroke));
    }
}

static bool is_shape_name(std::string_view name) {
    return name == "path" || name == "line" || name == "rect" || name == "circle" || name == "ellipse" ||
           name == "polygon" || name == "polyline";
}

static void collect_marker_draw_defs_recursive(const SkDOM& dom,
                                               const SkDOM::Node* node,
                                               const TraversalContext& parentCtx,
                                               const ComputedStyle& parentStyle,
                                               std::vector<MarkerFillDef>* outFills,
                                               std::vector<MarkerStrokeDef>* outStrokes);

static void recurse_marker_draw_defs(const SkDOM& dom,
                                     const SkDOM::Node* node,
                                     const TraversalContext& ctx,
                                     const ComputedStyle& style,
                                     std::vector<MarkerFillDef>* outFills,
                                     std::vector<MarkerStrokeDef>* outStrokes) {
    for (const SkDOM::Node* child = dom.getFirstChild(node); child; child = dom.getNextSibling(child)) {
        collect_marker_draw_defs_recursive(dom, child, ctx, style, outFills, outStrokes);
    }
}

static void collect_marker_draw_defs_recursive(const SkDOM& dom,
                                               const SkDOM::Node* node,
                                               const TraversalContext& parentCtx,
                                               const ComputedStyle& parentStyle,
                                               std::vector<MarkerFillDef>* outFills,
                                               std::vector<MarkerStrokeDef>* outStrokes) {
    if (dom.getType(node) != SkDOM::kElement_Type) {
        return;
    }

    const std::string_view name = local_name(dom.getName(node));
    if (name == "metadata" || name == "title" || name == "desc") {
        return;
    }

    TraversalContext ctx = parentCtx;
    const ComputedStyle style = compute_style(dom, node, parentStyle, parentCtx.lengths);
    if (!is_renderable(style)) {
        return;
    }
    if (const auto transform = parse_transform_attr(dom, node)) {
        ctx.matrix = compose_matrix(parentCtx.matrix, *transform);
    }

    if (!is_shape_name(name)) {
        recurse_marker_draw_defs(dom, node, ctx, style, outFills, outStrokes);
        return;
    }

    SkPath path;
    if (!build_shape_path(dom, node, name, ctx.lengths, style, &path)) {
        return;
    }
    if (!ctx.matrix.isIdentity()) {
        path = path.makeTransform(ctx.matrix);
    }
    append_marker_draw_defs(path, style, ctx.lengths, outFills, outStrokes);
}

static bool parse_marker_orient(const char* value,
                                MarkerDefinition::OrientMode* outMode,
                                float* outDegrees) {
    if (!outMode || !outDegrees) {
        return false;
    }
    const std::string text = to_lower(trim(value ? value : ""));
    if (text.empty()) {
        return false;
    }
    if (text == "auto") {
        *outMode = MarkerDefinition::OrientMode::kAuto;
        *outDegrees = 0.0f;
        return true;
    }
    if (text == "auto-start-reverse") {
        *outMode = MarkerDefinition::OrientMode::kAutoStartReverse;
        *outDegrees = 0.0f;
        return true;
    }

    char* end = nullptr;
    const float degrees = std::strtof(text.c_str(), &end);
    if (end == text.c_str()) {
        return false;
    }
    while (end && std::isspace(static_cast<unsigned char>(*end)) != 0) {
        ++end;
    }
    if (end && *end != '\0' && std::strcmp(end, "deg") != 0) {
        return false;
    }
    *outMode = MarkerDefinition::OrientMode::kAngle;
    *outDegrees = degrees;
    return true;
}

static void resolve_marker_dimensions(const SkDOM& dom,
                                      const SkDOM::Node* markerNode,
                                      float* outMarkerWidth,
                                      float* outMarkerHeight) {
    if (!outMarkerWidth || !outMarkerHeight) {
        return;
    }
    LengthContext provisional;
    const auto parsedMarkerWidth = parse_length_attr(dom, markerNode, "markerWidth");
    const auto parsedMarkerHeight = parse_length_attr(dom, markerNode, "markerHeight");
    *outMarkerWidth = parsedMarkerWidth.has_value()
                              ? provisional.resolve(*parsedMarkerWidth, LengthContext::LengthType::kHorizontal)
                              : 3.0f;
    *outMarkerHeight = parsedMarkerHeight.has_value()
                               ? provisional.resolve(*parsedMarkerHeight, LengthContext::LengthType::kVertical)
                               : 3.0f;
    if (!(*outMarkerWidth > 0.0f)) {
        *outMarkerWidth = 3.0f;
    }
    if (!(*outMarkerHeight > 0.0f)) {
        *outMarkerHeight = 3.0f;
    }
}

static void initialize_marker_definition_geometry(const SkDOM& dom,
                                                  const SkDOM::Node* markerNode,
                                                  float markerWidth,
                                                  float markerHeight,
                                                  MarkerDefinition* outDef,
                                                  LengthContext* outLengths) {
    if (!outDef || !outLengths) {
        return;
    }
    outLengths->viewport = SkSize::Make(3.0f, 3.0f);
    if (const auto viewBox = parse_viewbox_value(dom.findAttr(markerNode, "viewBox"));
        viewBox.has_value() && !viewBox->isEmpty()) {
        outLengths->viewport = SkSize::Make(viewBox->width(), viewBox->height());
        outDef->contentMatrix = compute_viewbox_matrix(
                *viewBox,
                SkRect::MakeXYWH(0.0f, 0.0f, markerWidth, markerHeight),
                parse_preserve_aspect_ratio_value(dom.findAttr(markerNode, "preserveAspectRatio"))
                        .value_or(SkSVGPreserveAspectRatio()));
    } else {
        outLengths->viewport = SkSize::Make(markerWidth, markerHeight);
        outDef->contentMatrix = SkMatrix::I();
    }

    if (const auto refX = parse_length_attr(dom, markerNode, "refX")) {
        outDef->refX = outLengths->resolve(*refX, LengthContext::LengthType::kHorizontal);
    }
    if (const auto refY = parse_length_attr(dom, markerNode, "refY")) {
        outDef->refY = outLengths->resolve(*refY, LengthContext::LengthType::kVertical);
    }
}

static void read_marker_definition_attributes(const SkDOM& dom,
                                              const SkDOM::Node* markerNode,
                                              MarkerDefinition* outDef) {
    if (!outDef) {
        return;
    }
    if (const char* markerUnits = dom.findAttr(markerNode, "markerUnits")) {
        outDef->useStrokeWidthUnits = to_lower(trim(markerUnits)) != "userspaceonuse";
    }
    if (const char* orient = dom.findAttr(markerNode, "orient")) {
        parse_marker_orient(orient, &outDef->orient, &outDef->orientDegrees);
    }
}

static void collect_marker_definition_draw_defs(const SkDOM& dom,
                                                const SkDOM::Node* markerNode,
                                                const LengthContext& lengths,
                                                MarkerDefinition* outDef) {
    if (!outDef) {
        return;
    }
    TraversalContext ctx;
    ctx.lengths = lengths;
    const ComputedStyle markerStyle = compute_style(dom, markerNode, ComputedStyle{}, lengths);
    for (const SkDOM::Node* child = dom.getFirstChild(markerNode); child; child = dom.getNextSibling(child)) {
        collect_marker_draw_defs_recursive(dom, child, ctx, markerStyle, &outDef->fills, &outDef->strokes);
    }
}

static std::optional<MarkerDefinition> parse_marker_definition(const SkDOM& dom, const SkDOM::Node* markerNode) {
    if (!markerNode || local_name(dom.getName(markerNode)) != "marker") {
        return {};
    }

    MarkerDefinition def;
    LengthContext lengths;
    float markerWidth = 3.0f;
    float markerHeight = 3.0f;
    resolve_marker_dimensions(dom, markerNode, &markerWidth, &markerHeight);
    initialize_marker_definition_geometry(dom, markerNode, markerWidth, markerHeight, &def, &lengths);
    read_marker_definition_attributes(dom, markerNode, &def);
    collect_marker_definition_draw_defs(dom, markerNode, lengths, &def);

    return (def.fills.empty() && def.strokes.empty()) ? std::optional<MarkerDefinition>()
                                                      : std::optional<MarkerDefinition>(std::move(def));
}

static bool should_skip_shape_index_subtree(std::string_view name) {
    return name == "defs" || name == "marker" || name == "metadata" || name == "title" || name == "desc" ||
           name == "namedview" || name == "RDF" || name == "Work" || name == "format";
}

template <typename T>
static void ensure_marker_index(std::vector<T>* items, uint32_t index) {
    if (items && items->size() <= index) {
        items->resize(index + 1);
    }
}

static void record_marker_shape_metadata(const SkDOM& dom,
                                         const SkDOM::Node* node,
                                         uint32_t shapeIndex,
                                         const MarkerFlags& flags,
                                         const MarkerRefs& refs,
                                         const MarkerContourSet& authoredContours,
                                         MarkerCatalog* catalog) {
    if (!catalog) {
        return;
    }

    ensure_marker_index(&catalog->flagsByNodeIndex, shapeIndex);
    catalog->flagsByNodeIndex[shapeIndex] = flags;

    ensure_marker_index(&catalog->refsByNodeIndex, shapeIndex);
    catalog->refsByNodeIndex[shapeIndex] = refs;

    const char* id = dom.findAttr(node, "id");
    if (!id || id[0] == '\0') {
        return;
    }

    ensure_marker_index(&catalog->idsByNodeIndex, shapeIndex);
    catalog->idsByNodeIndex[shapeIndex] = id;

    if (refs.hasAny()) {
        catalog->refsByNodeId[id] = refs;
    }
    if (flags.start || flags.mid || flags.end) {
        catalog->flagsByNodeId[id] = flags;
    }
    if (!authoredContours.empty()) {
        ensure_marker_index(&catalog->authoredMarkerContoursByNodeIndex, shapeIndex);
        catalog->authoredMarkerContoursByNodeIndex[shapeIndex] = authoredContours;
        catalog->authoredMarkerContoursByNodeId[id] = authoredContours;
    }
}

static void collect_marker_catalog_recursive(const SkDOM& dom,
                                             const SkDOM::Node* node,
                                             bool collectShapeMetadata,
                                             uint32_t* ioShapeIndex,
                                             MarkerCatalog* catalog) {
    if (!node || dom.getType(node) != SkDOM::kElement_Type || !ioShapeIndex || !catalog) {
        return;
    }

    const std::string_view name = local_name(dom.getName(node));
    if (name == "marker") {
        if (const char* id = dom.findAttr(node, "id"); id && id[0] != '\0') {
            if (auto def = parse_marker_definition(dom, node)) {
                catalog->definitionsById[id] = std::move(*def);
            }
        }
        return;
    }

    if (name == "defs") {
        for (const SkDOM::Node* child = dom.getFirstChild(node); child; child = dom.getNextSibling(child)) {
            collect_marker_catalog_recursive(dom, child, false, ioShapeIndex, catalog);
        }
        return;
    }

    if (should_skip_shape_index_subtree(name)) {
        return;
    }

    if (collectShapeMetadata && is_shape_name(name)) {
        MarkerFlags flags;
        MarkerRefs refs;
        parse_marker_info(dom, node, &flags, &refs);
        MarkerContourSet authoredContours;
        if (name == "path") {
            if (const char* d = dom.findAttr(node, "d")) {
                parse_svg_path_marker_contours(d, &authoredContours);
            }
        }
        record_marker_shape_metadata(dom, node, *ioShapeIndex, flags, refs, authoredContours, catalog);
        ++(*ioShapeIndex);
    }

    for (const SkDOM::Node* child = dom.getFirstChild(node); child; child = dom.getNextSibling(child)) {
        collect_marker_catalog_recursive(dom, child, collectShapeMetadata, ioShapeIndex, catalog);
    }
}

static MarkerCatalog build_marker_catalog(const std::string& xml) {
    MarkerCatalog catalog;
    StringStream stream(xml);
    SkDOM dom;
    const SkDOM::Node* root = dom.build(stream);
    if (!root) {
        return catalog;
    }

    uint32_t shapeIndex = 0;
    collect_marker_catalog_recursive(dom, root, true, &shapeIndex, &catalog);
    return catalog;
}

static Vec2 vec_add(const Vec2& a, const Vec2& b) {
    return Vec2{a.x + b.x, a.y + b.y};
}

static Vec2 vec_sub(const Vec2& a, const Vec2& b) {
    return Vec2{a.x - b.x, a.y - b.y};
}

static Vec2 vec_mul(const Vec2& v, float s) {
    return Vec2{v.x * s, v.y * s};
}

static float vec_length(const Vec2& v) {
    return std::sqrt(v.x * v.x + v.y * v.y);
}

static Vec2 vec_perp_left(const Vec2& v) {
    return Vec2{-v.y, v.x};
}

static Vec2 vec_normalize(const Vec2& v) {
    const float len = vec_length(v);
    if (len <= 1e-6f) {
        return Vec2{};
    }
    return vec_mul(v, 1.0f / len);
}

static Vec2 vec_from_skpoint(const SkPoint& p) {
    return Vec2{p.x(), p.y()};
}

static Vec2 first_non_zero_vector(const Vec2& a, const Vec2& b, const Vec2& c) {
    if (vec_length(a) > 1e-6f) {
        return a;
    }
    if (vec_length(b) > 1e-6f) {
        return b;
    }
    if (vec_length(c) > 1e-6f) {
        return c;
    }
    return {};
}

static Vec2 marker_mid_direction(const SvgMarkerVertex& vertex) {
    const Vec2 incoming = vec_normalize(vertex.incomingDirection);
    const Vec2 outgoing = vec_normalize(vertex.outgoingDirection);
    const Vec2 bisector = vec_add(incoming, outgoing);
    if (vec_length(bisector) > 1e-6f) {
        return bisector;
    }
    if (vec_length(outgoing) > 1e-6f) {
        return outgoing;
    }
    return incoming;
}

struct MarkerSegment {
    Vec2 start{};
    Vec2 end{};
    Vec2 startDirection{};
    Vec2 endDirection{};
};

static bool build_marker_vertices_from_segments(const std::vector<MarkerSegment>& segments,
                                                bool closed,
                                                std::vector<SvgMarkerVertex>* outVertices) {
    if (!outVertices) {
        return false;
    }
    outVertices->clear();
    if (segments.empty()) {
        return false;
    }

    if (closed) {
        const size_t count = segments.size();
        outVertices->reserve(count);
        for (size_t i = 0; i < count; ++i) {
            SvgMarkerVertex vertex;
            vertex.point = segments[i].start;
            vertex.incomingDirection = segments[(i + count - 1) % count].endDirection;
            vertex.outgoingDirection = segments[i].startDirection;
            outVertices->push_back(vertex);
        }
    } else {
        outVertices->reserve(segments.size() + 1);

        SvgMarkerVertex startVertex;
        startVertex.point = segments.front().start;
        startVertex.outgoingDirection = segments.front().startDirection;
        outVertices->push_back(startVertex);

        for (size_t i = 0; i + 1 < segments.size(); ++i) {
            SvgMarkerVertex vertex;
            vertex.point = segments[i].end;
            vertex.incomingDirection = segments[i].endDirection;
            vertex.outgoingDirection = segments[i + 1].startDirection;
            outVertices->push_back(vertex);
        }

        SvgMarkerVertex endVertex;
        endVertex.point = segments.back().end;
        endVertex.incomingDirection = segments.back().endDirection;
        outVertices->push_back(endVertex);
    }

    return outVertices->size() >= 2;
}

static bool push_marker_segment(std::vector<MarkerSegment>* segments,
                                Vec2* ioCurrent,
                                Vec2 end,
                                Vec2 startDirection,
                                Vec2 endDirection) {
    if (!segments || !ioCurrent) {
        return false;
    }
    const Vec2 chord = vec_sub(end, *ioCurrent);
    if (vec_length(chord) <= 1e-6f) {
        *ioCurrent = end;
        return false;
    }

    MarkerSegment segment;
    segment.start = *ioCurrent;
    segment.end = end;
    segment.startDirection = first_non_zero_vector(startDirection, chord, {});
    segment.endDirection = first_non_zero_vector(endDirection, chord, {});
    segments->push_back(segment);
    *ioCurrent = end;
    return true;
}

static bool extract_path_endpoint_tangents(const SkPath& path, Vec2* outStartDirection, Vec2* outEndDirection) {
    if (!outStartDirection || !outEndDirection) {
        return false;
    }
    *outStartDirection = {};
    *outEndDirection = {};

    const auto verbs = path.verbs();
    const auto points = path.points();
    const auto conics = path.conicWeights();
    size_t pointIndex = 0;
    size_t conicIndex = 0;
    Vec2 current{};
    Vec2 start{};
    bool hasCurrent = false;
    bool hasSegment = false;

    auto record = [&](Vec2 end, Vec2 startDirection, Vec2 endDirection) {
        const Vec2 chord = vec_sub(end, current);
        if (vec_length(chord) <= 1e-6f) {
            current = end;
            return;
        }
        const Vec2 resolvedStart = first_non_zero_vector(startDirection, chord, {});
        const Vec2 resolvedEnd = first_non_zero_vector(endDirection, chord, {});
        if (!hasSegment) {
            *outStartDirection = resolvedStart;
            hasSegment = true;
        }
        *outEndDirection = resolvedEnd;
        current = end;
    };

    for (SkPathVerb verb : verbs) {
        switch (verb) {
            case SkPathVerb::kMove:
                current = vec_from_skpoint(points[pointIndex]);
                start = current;
                hasCurrent = true;
                ++pointIndex;
                break;
            case SkPathVerb::kLine: {
                if (!hasCurrent) {
                    return false;
                }
                const Vec2 end = vec_from_skpoint(points[pointIndex]);
                ++pointIndex;
                const Vec2 direction = vec_sub(end, current);
                record(end, direction, direction);
                break;
            }
            case SkPathVerb::kQuad: {
                if (!hasCurrent) {
                    return false;
                }
                const Vec2 control = vec_from_skpoint(points[pointIndex]);
                const Vec2 end = vec_from_skpoint(points[pointIndex + 1]);
                pointIndex += 2;
                record(end, vec_sub(control, current), vec_sub(end, control));
                break;
            }
            case SkPathVerb::kConic: {
                if (!hasCurrent) {
                    return false;
                }
                const Vec2 control = vec_from_skpoint(points[pointIndex]);
                const Vec2 end = vec_from_skpoint(points[pointIndex + 1]);
                pointIndex += 2;
                ++conicIndex;
                record(end, vec_sub(control, current), vec_sub(end, control));
                break;
            }
            case SkPathVerb::kCubic: {
                if (!hasCurrent) {
                    return false;
                }
                const Vec2 c1 = vec_from_skpoint(points[pointIndex]);
                const Vec2 c2 = vec_from_skpoint(points[pointIndex + 1]);
                const Vec2 end = vec_from_skpoint(points[pointIndex + 2]);
                pointIndex += 3;
                record(end,
                       first_non_zero_vector(vec_sub(c1, current), vec_sub(c2, current), vec_sub(end, current)),
                       first_non_zero_vector(vec_sub(end, c2), vec_sub(end, c1), vec_sub(end, current)));
                break;
            }
            case SkPathVerb::kClose:
                if (hasCurrent && vec_length(vec_sub(start, current)) > 1e-6f) {
                    const Vec2 direction = vec_sub(start, current);
                    record(start, direction, direction);
                }
                current = start;
                break;
            default:
                break;
        }
    }

    return hasSegment;
}

static inline bool svg_is_between(int c, int min, int max) {
    return static_cast<unsigned>(c - min) <= static_cast<unsigned>(max - min);
}

static inline bool svg_is_ws(int c) {
    return svg_is_between(c, 1, 32);
}

static inline bool svg_is_digit(int c) {
    return svg_is_between(c, '0', '9');
}

static inline bool svg_is_sep(int c) {
    return svg_is_ws(c) || c == ',';
}

static inline bool svg_is_lower(int c) {
    return svg_is_between(c, 'a', 'z');
}

static inline int svg_to_upper(int c) {
    return c - 'a' + 'A';
}

static const char* svg_skip_ws(const char str[]) {
    while (str && svg_is_ws(*str)) {
        ++str;
    }
    return str;
}

static const char* svg_skip_sep(const char str[]) {
    while (str && svg_is_sep(*str)) {
        ++str;
    }
    return str;
}

static const char* svg_find_points(const char str[], SkPoint value[], int count, bool isRelative, SkPoint* relative) {
    str = SkParse::FindScalars(str, &value[0].fX, count * 2);
    if (str && isRelative && relative) {
        for (int index = 0; index < count; ++index) {
            value[index].fX += relative->fX;
            value[index].fY += relative->fY;
        }
    }
    return str;
}

static const char* svg_find_scalar(const char str[], SkScalar* value, bool isRelative, SkScalar relative) {
    str = SkParse::FindScalar(str, value);
    if (!str) {
        return nullptr;
    }
    if (isRelative) {
        *value += relative;
    }
    return svg_skip_sep(str);
}

static const char* svg_find_flag(const char str[], bool* value) {
    if (!str) {
        return nullptr;
    }
    if (str[0] != '0' && str[0] != '1') {
        return nullptr;
    }
    *value = str[0] != '0';
    return svg_skip_sep(str + 1);
}

static bool append_marker_vertices_contour(const std::vector<MarkerSegment>& segments,
                                           bool closed,
                                           MarkerContourSet* outContours) {
    if (!outContours) {
        return false;
    }
    std::vector<SvgMarkerVertex> vertices;
    if (!build_marker_vertices_from_segments(segments, closed, &vertices)) {
        return false;
    }
    outContours->push_back(std::move(vertices));
    return true;
}

static Vec2 map_vec2(const SkMatrix& matrix, const Vec2& v) {
    SkPoint mapped = matrix.mapPoint(SkPoint::Make(v.x, v.y));
    return Vec2{mapped.x(), mapped.y()};
}

static void transform_marker_vertices(const SkMatrix& matrix, std::vector<SvgMarkerVertex>* vertices) {
    if (!vertices || matrix.isIdentity()) {
        return;
    }

    for (SvgMarkerVertex& vertex : *vertices) {
        const Vec2 p = vertex.point;
        const Vec2 pIn = vec_add(p, vertex.incomingDirection);
        const Vec2 pOut = vec_add(p, vertex.outgoingDirection);
        const Vec2 mappedPoint = map_vec2(matrix, p);
        vertex.point = mappedPoint;
        vertex.incomingDirection = vec_sub(map_vec2(matrix, pIn), mappedPoint);
        vertex.outgoingDirection = vec_sub(map_vec2(matrix, pOut), mappedPoint);
    }
}

static MarkerContourSet transform_marker_contours(const MarkerContourSet& contours, const SkMatrix& matrix) {
    if (matrix.isIdentity()) {
        return contours;
    }

    MarkerContourSet transformed = contours;
    for (auto& contour : transformed) {
        transform_marker_vertices(matrix, &contour);
    }
    return transformed;
}

static bool parse_svg_path_marker_contours(const char data[], MarkerContourSet* outContours) {
    if (!outContours) {
        return false;
    }
    outContours->clear();
    if (!data) {
        return false;
    }

    std::vector<MarkerSegment> contourSegments;
    auto flush_contour = [&](bool closed) {
        append_marker_vertices_contour(contourSegments, closed, outContours);
        contourSegments.clear();
    };

    SkPoint first = {0, 0};
    SkPoint current = {0, 0};
    SkPoint lastControl = {0, 0};
    SkPoint points[3] = {};
    SkScalar scratch = 0;
    char op = '\0';
    char previousOp = '\0';
    bool relative = false;
    bool hasCurrent = false;

    for (;;) {
        data = svg_skip_ws(data);
        if (!data) {
            return false;
        }
        if (data[0] == '\0') {
            break;
        }

        char ch = data[0];
        if (svg_is_digit(ch) || ch == '-' || ch == '+' || ch == '.') {
            if (op == '\0' || op == 'Z') {
                return false;
            }
        } else if (svg_is_sep(ch)) {
            data = svg_skip_sep(data);
        } else {
            op = ch;
            relative = false;
            if (svg_is_lower(op)) {
                op = static_cast<char>(svg_to_upper(op));
                relative = true;
            }
            ++data;
            data = svg_skip_sep(data);
        }

        switch (op) {
            case 'M':
                if (!contourSegments.empty()) {
                    flush_contour(false);
                }
                data = svg_find_points(data, points, 1, relative, &current);
                if (!data) {
                    return false;
                }
                first = points[0];
                current = points[0];
                hasCurrent = true;
                previousOp = '\0';
                op = 'L';
                break;
            case 'L': {
                data = svg_find_points(data, points, 1, relative, &current);
                if (!data || !hasCurrent) {
                    return false;
                }
                Vec2 currentVec = vec_from_skpoint(current);
                const Vec2 end = vec_from_skpoint(points[0]);
                const Vec2 direction = vec_sub(end, currentVec);
                push_marker_segment(&contourSegments, &currentVec, end, direction, direction);
                current = points[0];
                break;
            }
            case 'H': {
                data = svg_find_scalar(data, &scratch, relative, current.fX);
                if (!data || !hasCurrent) {
                    return false;
                }
                Vec2 currentVec = vec_from_skpoint(current);
                const Vec2 end = Vec2{scratch, current.fY};
                const Vec2 direction = vec_sub(end, currentVec);
                push_marker_segment(&contourSegments, &currentVec, end, direction, direction);
                current.fX = scratch;
                break;
            }
            case 'V': {
                data = svg_find_scalar(data, &scratch, relative, current.fY);
                if (!data || !hasCurrent) {
                    return false;
                }
                Vec2 currentVec = vec_from_skpoint(current);
                const Vec2 end = Vec2{current.fX, scratch};
                const Vec2 direction = vec_sub(end, currentVec);
                push_marker_segment(&contourSegments, &currentVec, end, direction, direction);
                current.fY = scratch;
                break;
            }
            case 'C':
                data = svg_find_points(data, points, 3, relative, &current);
                if (!data || !hasCurrent) {
                    return false;
                }
                goto cubic_common;
            case 'S':
                data = svg_find_points(data, &points[1], 2, relative, &current);
                if (!data || !hasCurrent) {
                    return false;
                }
                points[0] = current;
                if (previousOp == 'C' || previousOp == 'S') {
                    points[0].fX -= lastControl.fX - current.fX;
                    points[0].fY -= lastControl.fY - current.fY;
                }
            cubic_common: {
                Vec2 currentVec = vec_from_skpoint(current);
                const Vec2 c1 = vec_from_skpoint(points[0]);
                const Vec2 c2 = vec_from_skpoint(points[1]);
                const Vec2 end = vec_from_skpoint(points[2]);
                push_marker_segment(&contourSegments,
                                    &currentVec,
                                    end,
                                    first_non_zero_vector(vec_sub(c1, currentVec),
                                                          vec_sub(c2, currentVec),
                                                          vec_sub(end, currentVec)),
                                    first_non_zero_vector(vec_sub(end, c2),
                                                          vec_sub(end, c1),
                                                          vec_sub(end, currentVec)));
                lastControl = points[1];
                current = points[2];
                break;
            }
            case 'Q':
                data = svg_find_points(data, points, 2, relative, &current);
                if (!data || !hasCurrent) {
                    return false;
                }
                goto quad_common;
            case 'T':
                data = svg_find_points(data, &points[1], 1, relative, &current);
                if (!data || !hasCurrent) {
                    return false;
                }
                points[0] = current;
                if (previousOp == 'Q' || previousOp == 'T') {
                    points[0].fX -= lastControl.fX - current.fX;
                    points[0].fY -= lastControl.fY - current.fY;
                }
            quad_common: {
                Vec2 currentVec = vec_from_skpoint(current);
                const Vec2 control = vec_from_skpoint(points[0]);
                const Vec2 end = vec_from_skpoint(points[1]);
                push_marker_segment(&contourSegments,
                                    &currentVec,
                                    end,
                                    vec_sub(control, currentVec),
                                    vec_sub(end, control));
                lastControl = points[0];
                current = points[1];
                break;
            }
            case 'A': {
                SkPoint radii;
                SkScalar angle = 0;
                bool largeArc = false;
                bool sweep = false;
                if (!(data = svg_find_points(data, &radii, 1, false, nullptr)) ||
                    !(data = svg_skip_sep(data)) ||
                    !(data = svg_find_scalar(data, &angle, false, 0)) ||
                    !(data = svg_skip_sep(data)) ||
                    !(data = svg_find_flag(data, &largeArc)) ||
                    !(data = svg_skip_sep(data)) ||
                    !(data = svg_find_flag(data, &sweep)) ||
                    !(data = svg_skip_sep(data)) ||
                    !(data = svg_find_points(data, &points[0], 1, relative, &current)) ||
                    !hasCurrent) {
                    return false;
                }

                Vec2 currentVec = vec_from_skpoint(current);
                const Vec2 end = vec_from_skpoint(points[0]);
                SkPathBuilder builder;
                builder.moveTo(current);
                builder.arcTo(radii,
                              angle,
                              static_cast<SkPathBuilder::ArcSize>(largeArc),
                              static_cast<SkPathDirection>(!sweep),
                              points[0]);
                Vec2 startDirection{};
                Vec2 endDirection{};
                if (!extract_path_endpoint_tangents(builder.detach(), &startDirection, &endDirection)) {
                    const Vec2 chord = vec_sub(end, currentVec);
                    startDirection = chord;
                    endDirection = chord;
                }
                push_marker_segment(&contourSegments, &currentVec, end, startDirection, endDirection);
                current = points[0];
                break;
            }
            case 'Z': {
                if (!hasCurrent) {
                    return false;
                }
                Vec2 currentVec = vec_from_skpoint(current);
                const Vec2 firstVec = vec_from_skpoint(first);
                if (vec_length(vec_sub(firstVec, currentVec)) > 1e-6f) {
                    const Vec2 direction = vec_sub(firstVec, currentVec);
                    push_marker_segment(&contourSegments, &currentVec, firstVec, direction, direction);
                }
                flush_contour(true);
                current = first;
                hasCurrent = false;
                previousOp = 'Z';
                continue;
            }
            default:
                return false;
        }

        if (previousOp == '\0') {
            first = current;
        }
        previousOp = op;
    }

    if (!contourSegments.empty()) {
        flush_contour(false);
    }

    return !outContours->empty();
}

static bool extract_marker_vertices(const SkPath& contourPath,
                                    std::vector<SvgMarkerVertex>* outVertices,
                                    bool* outClosed) {
    if (!outVertices || !outClosed) {
        return false;
    }

    outVertices->clear();
    *outClosed = false;

    std::vector<MarkerSegment> segments;
    const auto verbs = contourPath.verbs();
    const auto points = contourPath.points();
    size_t pointIndex = 0;
    Vec2 current{};
    Vec2 start{};
    bool hasCurrent = false;

    auto push_segment = [&](Vec2 end, Vec2 startDirection, Vec2 endDirection) {
        const Vec2 chord = vec_sub(end, current);
        if (vec_length(chord) <= 1e-6f) {
            current = end;
            return;
        }
        MarkerSegment segment;
        segment.start = current;
        segment.end = end;
        segment.startDirection = first_non_zero_vector(startDirection, chord, {});
        segment.endDirection = first_non_zero_vector(endDirection, chord, {});
        segments.push_back(segment);
        current = end;
    };

    for (SkPathVerb verb : verbs) {
        switch (verb) {
            case SkPathVerb::kMove:
                current = vec_from_skpoint(points[pointIndex]);
                start = current;
                hasCurrent = true;
                ++pointIndex;
                break;
            case SkPathVerb::kLine: {
                if (!hasCurrent) {
                    return false;
                }
                const Vec2 end = vec_from_skpoint(points[pointIndex]);
                ++pointIndex;
                const Vec2 direction = vec_sub(end, current);
                push_segment(end, direction, direction);
                break;
            }
            case SkPathVerb::kQuad: {
                if (!hasCurrent) {
                    return false;
                }
                const Vec2 control = vec_from_skpoint(points[pointIndex]);
                const Vec2 end = vec_from_skpoint(points[pointIndex + 1]);
                pointIndex += 2;
                push_segment(end, vec_sub(control, current), vec_sub(end, control));
                break;
            }
            case SkPathVerb::kConic: {
                if (!hasCurrent) {
                    return false;
                }
                const Vec2 control = vec_from_skpoint(points[pointIndex]);
                const Vec2 end = vec_from_skpoint(points[pointIndex + 1]);
                pointIndex += 2;
                push_segment(end, vec_sub(control, current), vec_sub(end, control));
                break;
            }
            case SkPathVerb::kCubic: {
                if (!hasCurrent) {
                    return false;
                }
                const Vec2 c1 = vec_from_skpoint(points[pointIndex]);
                const Vec2 c2 = vec_from_skpoint(points[pointIndex + 1]);
                const Vec2 end = vec_from_skpoint(points[pointIndex + 2]);
                pointIndex += 3;
                push_segment(end,
                             first_non_zero_vector(vec_sub(c1, current), vec_sub(c2, current), vec_sub(end, current)),
                             first_non_zero_vector(vec_sub(end, c2), vec_sub(end, c1), vec_sub(end, current)));
                break;
            }
            case SkPathVerb::kClose: {
                *outClosed = true;
                if (hasCurrent && vec_length(vec_sub(start, current)) > 1e-6f) {
                    const Vec2 direction = vec_sub(start, current);
                    push_segment(start, direction, direction);
                }
                current = start;
                break;
            }
            default:
                break;
        }
    }

    return build_marker_vertices_from_segments(segments, *outClosed, outVertices);
}

static bool make_arrow_marker_path(const Vec2& tip, Vec2 direction, float strokeWidth, SkPath* outPath) {
    if (!outPath) {
        return false;
    }
    direction = vec_normalize(direction);
    if (vec_length(direction) <= 1e-6f) {
        return false;
    }

    const Vec2 n = vec_perp_left(direction);
    const float length = std::max(4.0f, strokeWidth * 4.0f);
    const float halfBase = std::max(2.0f, strokeWidth * 1.8f);
    const Vec2 baseCenter = vec_sub(tip, vec_mul(direction, length));
    const Vec2 p1 = vec_add(baseCenter, vec_mul(n, halfBase));
    const Vec2 p2 = vec_sub(baseCenter, vec_mul(n, halfBase));

    SkPathBuilder builder;
    builder.moveTo(tip.x, tip.y);
    builder.lineTo(p1.x, p1.y);
    builder.lineTo(p2.x, p2.y);
    builder.close();
    *outPath = builder.detach();
    return !outPath->isEmpty();
}

static void append_marker_fill_shape(const SvgStrokePath& stroke,
                                     const SkPath& markerPath,
                                     const MarkerFillDef& fillDef,
                                     std::vector<SvgFillShape>* outShapes) {
    if (!outShapes) {
        return;
    }

    SvgFillShape shape;
    if (!initialize_marker_output_base(stroke, markerPath, fillDef, &shape)) {
        return;
    }
    outShapes->push_back(std::move(shape));
}

static void append_marker_stroke_shape(const SvgStrokePath& hostStroke,
                                       const SkPath& markerPath,
                                       const MarkerStrokeDef& strokeDef,
                                       float widthScale,
                                       std::vector<SvgStrokePath>* outPaths) {
    if (!outPaths) {
        return;
    }

    SvgStrokePath stroke;
    if (!initialize_marker_output_base(hostStroke, markerPath, strokeDef, &stroke)) {
        return;
    }
    stroke.width = strokeDef.width * widthScale;
    stroke.miterLimit = strokeDef.miterLimit;
    stroke.lineCap = strokeDef.lineCap;
    stroke.lineJoin = strokeDef.lineJoin;
    assign_scaled_dash_array(strokeDef, widthScale, &stroke);
    stroke.markerStart = false;
    stroke.markerMid = false;
    stroke.markerEnd = false;
    if (!flatten_skpath_to_points(markerPath, 0.15f, &stroke.points, &stroke.closed)) {
        return;
    }
    outPaths->push_back(std::move(stroke));
}

static SkMatrix make_marker_placement_matrix(const MarkerDefinition& def,
                                             const Vec2& tip,
                                             Vec2 direction,
                                             float strokeWidth,
                                             bool isStart) {
    direction = vec_normalize(direction);
    float degrees = def.orientDegrees;
    if (def.orient != MarkerDefinition::OrientMode::kAngle) {
        degrees = std::atan2(direction.y, direction.x) * (180.0f / 3.14159265358979323846f);
        if (def.orient == MarkerDefinition::OrientMode::kAutoStartReverse && isStart) {
            degrees += 180.0f;
        }
    }

    SkMatrix placement = SkMatrix::Translate(tip.x, tip.y);
    placement.preConcat(SkMatrix::RotateDeg(degrees));
    if (def.useStrokeWidthUnits) {
        placement.preConcat(SkMatrix::Scale(strokeWidth, strokeWidth));
    }
    placement.preConcat(def.contentMatrix);
    placement.preConcat(SkMatrix::Translate(-def.refX, -def.refY));
    return placement;
}

static size_t append_transformed_marker_fills(const SvgStrokePath& stroke,
                                              const MarkerDefinition& def,
                                              const SkMatrix& placement,
                                              std::vector<SvgFillShape>* outFillShapes) {
    if (!outFillShapes) {
        return 0;
    }

    size_t emitted = 0;
    for (const MarkerFillDef& fill : def.fills) {
        const SkPath markerPath = fill.path.makeTransform(placement);
        if (!markerPath.isEmpty()) {
            append_marker_fill_shape(stroke, markerPath, fill, outFillShapes);
            ++emitted;
        }
    }
    return emitted;
}

static size_t append_transformed_marker_strokes(const SvgStrokePath& stroke,
                                                const MarkerDefinition& def,
                                                const SkMatrix& placement,
                                                float widthScale,
                                                std::vector<SvgStrokePath>* outStrokePaths) {
    if (!outStrokePaths) {
        return 0;
    }

    size_t emitted = 0;
    for (const MarkerStrokeDef& strokeDef : def.strokes) {
        const SkPath markerPath = strokeDef.path.makeTransform(placement);
        if (!markerPath.isEmpty()) {
            append_marker_stroke_shape(stroke, markerPath, strokeDef, widthScale, outStrokePaths);
            ++emitted;
        }
    }
    return emitted;
}

static bool append_resolved_marker_definition(const SvgStrokePath& stroke,
                                              const MarkerDefinition& def,
                                              const Vec2& tip,
                                              Vec2 direction,
                                              bool isStart,
                                              std::vector<SvgFillShape>* outFillShapes,
                                              std::vector<SvgStrokePath>* outStrokePaths) {
    if ((!outFillShapes && !outStrokePaths) || (def.fills.empty() && def.strokes.empty())) {
        return false;
    }

    direction = vec_normalize(direction);
    if (vec_length(direction) <= 1e-6f) {
        return false;
    }

    const SkMatrix placement = make_marker_placement_matrix(def, tip, direction, stroke.width, isStart);
    const float widthScale = def.useStrokeWidthUnits ? stroke.width : 1.0f;
    size_t emitted = 0;
    emitted += append_transformed_marker_fills(stroke, def, placement, outFillShapes);
    emitted += append_transformed_marker_strokes(stroke, def, placement, widthScale, outStrokePaths);
    return emitted > 0;
}

static bool append_fallback_arrow_marker(const SvgStrokePath& stroke,
                                         const Vec2& tip,
                                         Vec2 direction,
                                         std::vector<SvgFillShape>* outFillShapes) {
    if (!outFillShapes) {
        return false;
    }
    SkPath markerPath;
    if (!make_arrow_marker_path(tip, direction, stroke.width, &markerPath)) {
        return false;
    }
    append_marker_fill_shape(stroke, markerPath, make_fallback_marker_fill(stroke), outFillShapes);
    return true;
}

static void append_marker_at_point(const SvgStrokePath& stroke,
                                   std::string_view markerId,
                                   bool enabled,
                                   const Vec2& tip,
                                   Vec2 direction,
                                   bool isStart,
                                   const MarkerCatalog* markerCatalog,
                                   std::vector<SvgFillShape>* outFillShapes,
                                   std::vector<SvgStrokePath>* outMarkerStrokePaths) {
    if (!enabled && markerId.empty()) {
        return;
    }

    bool emitted = false;
    if (markerCatalog) {
        if (const MarkerDefinition* def = markerCatalog->findDefinition(markerId)) {
            emitted = append_resolved_marker_definition(
                    stroke, *def, tip, direction, isStart, outFillShapes, outMarkerStrokePaths);
        }
    }
    if (!emitted && enabled) {
        append_fallback_arrow_marker(stroke, tip, direction, outFillShapes);
    }
}

static void append_marker_mid_points(const SvgStrokePath& stroke,
                                     std::string_view markerId,
                                     bool enabled,
                                     const MarkerCatalog* markerCatalog,
                                     std::vector<SvgFillShape>* outFillShapes,
                                     std::vector<SvgStrokePath>* outMarkerStrokePaths) {
    if (!enabled && markerId.empty()) {
        return;
    }

    const size_t pointCount = stroke.markerVertices.size();
    const size_t startIndex = stroke.closed ? 0 : 1;
    const size_t endIndex = stroke.closed ? pointCount : (pointCount - 1);
    for (size_t i = startIndex; i < endIndex; ++i) {
        append_marker_at_point(stroke,
                               markerId,
                               enabled,
                               stroke.markerVertices[i].point,
                               marker_mid_direction(stroke.markerVertices[i]),
                               false,
                               markerCatalog,
                               outFillShapes,
                               outMarkerStrokePaths);
    }
}

static void append_marker_fill_shapes(const SvgStrokePath& stroke,
                                      const MarkerFlags& markers,
                                      const MarkerRefs& refs,
                                      const MarkerCatalog* markerCatalog,
                                      std::vector<SvgFillShape>* outFillShapes,
                                      std::vector<SvgStrokePath>* outMarkerStrokePaths) {
    if ((!outFillShapes && !outMarkerStrokePaths) || stroke.markerVertices.size() < 2) {
        return;
    }

    const size_t pointCount = stroke.markerVertices.size();
    if (stroke.markerStart || !refs.startId.empty()) {
        append_marker_at_point(stroke,
                               refs.startId,
                               stroke.markerStart,
                               stroke.markerVertices[0].point,
                               vec_mul(stroke.markerVertices[0].outgoingDirection, -1.0f),
                               true,
                               markerCatalog,
                               outFillShapes,
                               outMarkerStrokePaths);
    }
    if (stroke.markerEnd || !refs.endId.empty()) {
        const SvgMarkerVertex& endVertex = stroke.closed ? stroke.markerVertices[0]
                                                         : stroke.markerVertices[pointCount - 1];
        append_marker_at_point(stroke,
                               refs.endId,
                               stroke.markerEnd,
                               endVertex.point,
                               endVertex.incomingDirection,
                               false,
                               markerCatalog,
                               outFillShapes,
                               outMarkerStrokePaths);
    }
    append_marker_mid_points(
            stroke, refs.midId, stroke.markerMid, markerCatalog, outFillShapes, outMarkerStrokePaths);
}

static bool populate_stroke_marker_vertices(const SkPath& contour,
                                            size_t contourIndex,
                                            const MarkerContourSet* authoredMarkerContours,
                                            std::vector<SvgMarkerVertex>* outVertices,
                                            bool* outClosed) {
    if (!outVertices || !outClosed) {
        return false;
    }

    outVertices->clear();
    *outClosed = false;
    if (authoredMarkerContours && contourIndex < authoredMarkerContours->size() &&
        !(*authoredMarkerContours)[contourIndex].empty()) {
        *outVertices = (*authoredMarkerContours)[contourIndex];
        *outClosed = contour.isLastContourClosed();
        return true;
    }

    return extract_marker_vertices(contour, outVertices, outClosed);
}

static bool build_stroke_contour_output(const SkPath& contour,
                                        size_t contourIndex,
                                        const ComputedStyle& style,
                                        const MarkerFlags& markers,
                                        const MarkerContourSet* authoredMarkerContours,
                                        const LengthContext& lengths,
                                        const SkMatrix& nodeTransform,
                                        const SvgNodeMetadata& nodeMeta,
                                        float r,
                                        float g,
                                        float b,
                                        float a,
                                        SvgStrokePath* outStroke) {
    if (!outStroke) {
        return false;
    }

    initialize_svg_path_output(contour, nodeMeta, outStroke);
    write_node_paint_info(style, nodeTransform, r, g, b, a, &outStroke->paint);
    outStroke->node.contourIndex = static_cast<uint32_t>(contourIndex);
    write_stroke_style_fields(style, lengths, outStroke);
    outStroke->markerStart = markers.start;
    outStroke->markerMid = markers.mid;
    outStroke->markerEnd = markers.end;
    write_rgba_fields(r, g, b, a, outStroke);

    bool markerClosed = false;
    if (!populate_stroke_marker_vertices(
                contour, contourIndex, authoredMarkerContours, &outStroke->markerVertices, &markerClosed)) {
        outStroke->markerVertices.clear();
    }

    constexpr float kStrokeFlattenTolerance = 0.15f;
    if (!flatten_skpath_to_points(contour, kStrokeFlattenTolerance, &outStroke->points, &outStroke->closed)) {
        return false;
    }
    outStroke->closed = outStroke->closed || markerClosed;
    return true;
}

static void append_stroke_outputs(const SkPath& path,
                                  const ComputedStyle& style,
                                  const MarkerFlags& markers,
                                  const MarkerRefs& markerRefs,
                                  const MarkerCatalog* markerCatalog,
                                  const MarkerContourSet* authoredMarkerContours,
                                  const LengthContext& lengths,
                                  const SkMatrix& nodeTransform,
                                  const SvgNodeMetadata& nodeMeta,
                                  std::vector<SvgStrokePath>* outPaths,
                                  std::vector<SvgFillShape>* outMarkerShapes) {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
    if (!resolve_stroke_paint(style, &r, &g, &b, &a)) {
        return;
    }

    std::vector<SkPath> contours;
    split_path_into_contours(path, &contours);
    for (size_t contourIndex = 0; contourIndex < contours.size(); ++contourIndex) {
        const SkPath& contour = contours[contourIndex];
        SvgStrokePath stroke;
        if (!build_stroke_contour_output(contour,
                                         contourIndex,
                                         style,
                                         markers,
                                         authoredMarkerContours,
                                         lengths,
                                         nodeTransform,
                                         nodeMeta,
                                         r,
                                         g,
                                         b,
                                         a,
                                         &stroke)) {
            continue;
        }
        const SvgStrokePath markerHost = stroke;
        if (outPaths) {
            outPaths->push_back(std::move(stroke));
        }
        append_marker_fill_shapes(markerHost, markers, markerRefs, markerCatalog, outMarkerShapes, outPaths);
    }
}

static SkSize compute_initial_viewport(const SkDOM& dom, const SkDOM::Node* root) {
    const auto viewBox = parse_viewbox_value(dom.findAttr(root, "viewBox"));
    const SkSize fallback = viewBox.has_value() && !viewBox->isEmpty()
                                ? SkSize::Make(viewBox->width(), viewBox->height())
                                : SkSize::Make(300.0f, 150.0f);
    LengthContext provisional;
    provisional.viewport = fallback;

    float width = fallback.width();
    float height = fallback.height();
    if (const auto parsedWidth = parse_length_attr(dom, root, "width")) {
        width = provisional.resolve(*parsedWidth, LengthContext::LengthType::kHorizontal);
    }
    if (const auto parsedHeight = parse_length_attr(dom, root, "height")) {
        height = provisional.resolve(*parsedHeight, LengthContext::LengthType::kVertical);
    }
    if (!(width > 0.0f)) {
        width = fallback.width();
    }
    if (!(height > 0.0f)) {
        height = fallback.height();
    }
    return SkSize::Make(width, height);
}

// SECTION: traversal

static SkMatrix compute_viewbox_matrix(const SkRect& viewBox,
                                       const SkRect& viewPort,
                                       SkSVGPreserveAspectRatio par) {
    if (viewBox.isEmpty() || viewPort.isEmpty()) {
        return SkMatrix::Scale(0.0f, 0.0f);
    }

    const float sx = viewPort.width() / viewBox.width();
    const float sy = viewPort.height() / viewBox.height();
    float scaleX = sx;
    float scaleY = sy;
    if (par.fAlign != SkSVGPreserveAspectRatio::kNone) {
        const float s = par.fScale == SkSVGPreserveAspectRatio::kMeet ? std::min(sx, sy) : std::max(sx, sy);
        scaleX = s;
        scaleY = s;
    }

    static constexpr float kAlignCoeffs[] = {0.0f, 0.5f, 1.0f};
    const size_t xIndex = static_cast<size_t>((par.fAlign >> 0) & 0x03);
    const size_t yIndex = static_cast<size_t>((par.fAlign >> 2) & 0x03);
    const float tx = -viewBox.x() * scaleX +
                     (viewPort.width() - viewBox.width() * scaleX) * kAlignCoeffs[xIndex];
    const float ty = -viewBox.y() * scaleY +
                     (viewPort.height() - viewBox.height() * scaleY) * kAlignCoeffs[yIndex];

    return SkMatrix::Translate(tx, ty) * SkMatrix::Scale(scaleX, scaleY);
}

static void traverse_node(const SkDOM& dom,
                          const SkDOM::Node* node,
                          const TraversalContext& parentCtx,
                          bool isRootSvg,
                          const ComputedStyle& parentStyle,
                          const MarkerCatalog* markerCatalog,
                          uint32_t* ioNodeIndex,
                          std::vector<SvgFillShape>* outFillShapes,
                          std::vector<SvgStrokePath>* outStrokePaths);

static void traverse_children(const SkDOM& dom,
                              const SkDOM::Node* node,
                              const TraversalContext& ctx,
                              const ComputedStyle& style,
                              const MarkerCatalog* markerCatalog,
                              uint32_t* ioNodeIndex,
                              std::vector<SvgFillShape>* outFillShapes,
                              std::vector<SvgStrokePath>* outStrokePaths) {
    for (const SkDOM::Node* child = dom.getFirstChild(node); child; child = dom.getNextSibling(child)) {
        if (dom.getType(child) != SkDOM::kElement_Type) {
            continue;
        }
        traverse_node(dom,
                      child,
                      ctx,
                      false,
                      style,
                      markerCatalog,
                      ioNodeIndex,
                      outFillShapes,
                      outStrokePaths);
    }
}

static void traverse_svg_node(const SkDOM& dom,
                              const SkDOM::Node* node,
                              const TraversalContext& parentCtx,
                              bool isRootSvg,
                              const ComputedStyle& parentStyle,
                              const MarkerCatalog* markerCatalog,
                              uint32_t* ioNodeIndex,
                              std::vector<SvgFillShape>* outFillShapes,
                              std::vector<SvgStrokePath>* outStrokePaths) {
    TraversalContext ctx = parentCtx;
    const ComputedStyle style = compute_style(dom, node, parentStyle, parentCtx.lengths);
    if (!is_renderable(style)) {
        return;
    }

    const auto viewBox = parse_viewbox_value(dom.findAttr(node, "viewBox"));
    const SkSVGPreserveAspectRatio par =
        parse_preserve_aspect_ratio_value(dom.findAttr(node, "preserveAspectRatio"))
            .value_or(SkSVGPreserveAspectRatio());

    SkRect viewPortRect = SkRect::MakeXYWH(0.0f, 0.0f, parentCtx.lengths.viewport.width(), parentCtx.lengths.viewport.height());
    if (isRootSvg) {
        viewPortRect = SkRect::MakeXYWH(0.0f, 0.0f, ctx.lengths.viewport.width(), ctx.lengths.viewport.height());
    } else {
        const auto x = parse_length_attr(dom, node, "x").value_or(SkSVGLength(0.0f));
        const auto y = parse_length_attr(dom, node, "y").value_or(SkSVGLength(0.0f));
        const auto w = parse_length_attr(dom, node, "width").value_or(SkSVGLength(100.0f, SkSVGLength::Unit::kPercentage));
        const auto h = parse_length_attr(dom, node, "height").value_or(SkSVGLength(100.0f, SkSVGLength::Unit::kPercentage));
        viewPortRect = parentCtx.lengths.resolve_rect(x, y, w, h);
    }

    if (viewPortRect.width() <= 0.0f || viewPortRect.height() <= 0.0f) {
        return;
    }

    SkMatrix localMatrix = SkMatrix::Translate(viewPortRect.x(), viewPortRect.y());
    SkSize childViewport = SkSize::Make(viewPortRect.width(), viewPortRect.height());
    if (viewBox.has_value()) {
        if (viewBox->isEmpty()) {
            return;
        }
        childViewport = SkSize::Make(viewBox->width(), viewBox->height());
        localMatrix.preConcat(compute_viewbox_matrix(*viewBox, viewPortRect, par));
    }
    if (const auto transform = parse_transform_attr(dom, node)) {
        localMatrix.preConcat(*transform);
    }

    ctx.matrix = compose_matrix(parentCtx.matrix, localMatrix);
    ctx.lengths.viewport = childViewport;
    traverse_children(dom, node, ctx, style, markerCatalog, ioNodeIndex, outFillShapes, outStrokePaths);
}

static void traverse_group_node(const SkDOM& dom,
                                const SkDOM::Node* node,
                                const TraversalContext& parentCtx,
                                const ComputedStyle& parentStyle,
                                const MarkerCatalog* markerCatalog,
                                uint32_t* ioNodeIndex,
                                std::vector<SvgFillShape>* outFillShapes,
                                std::vector<SvgStrokePath>* outStrokePaths) {
    TraversalContext ctx = parentCtx;
    const ComputedStyle style = compute_style(dom, node, parentStyle, parentCtx.lengths);
    if (!is_renderable(style)) {
        return;
    }
    if (const auto transform = parse_transform_attr(dom, node)) {
        ctx.matrix = compose_matrix(parentCtx.matrix, *transform);
    }
    traverse_children(dom, node, ctx, style, markerCatalog, ioNodeIndex, outFillShapes, outStrokePaths);
}

static void traverse_shape_node(const SkDOM& dom,
                                const SkDOM::Node* node,
                                std::string_view name,
                                const TraversalContext& parentCtx,
                                const ComputedStyle& parentStyle,
                                const MarkerCatalog* markerCatalog,
                                uint32_t* ioNodeIndex,
                                std::vector<SvgFillShape>* outFillShapes,
                                std::vector<SvgStrokePath>* outStrokePaths) {
    const uint32_t nodeIndex = ioNodeIndex ? (*ioNodeIndex)++ : 0;
    SvgNodeMetadata nodeMeta;
    nodeMeta.nodeTag = std::string(name);
    nodeMeta.nodeIndex = nodeIndex;
    if (const char* id = dom.findAttr(node, "id"); id && id[0] != '\0') {
        nodeMeta.nodeId = id;
    } else if (markerCatalog) {
        nodeMeta.nodeId = markerCatalog->nodeIdForNodeIndex(nodeIndex);
    }

    TraversalContext ctx = parentCtx;
    const ComputedStyle style = compute_style(dom, node, parentStyle, parentCtx.lengths);
    if (!is_renderable(style)) {
        return;
    }
    if (const auto transform = parse_transform_attr(dom, node)) {
        ctx.matrix = compose_matrix(parentCtx.matrix, *transform);
    }

    SkPath path;
    if (!build_shape_path(dom, node, name, ctx.lengths, style, &path)) {
        return;
    }
    if (!ctx.matrix.isIdentity()) {
        path = path.makeTransform(ctx.matrix);
    }

    if (outFillShapes) {
        append_fill_shape(path, style, ctx.matrix, nodeMeta, outFillShapes);
    }
    if (outFillShapes || outStrokePaths) {
        MarkerFlags markerFlags;
        MarkerRefs markerRefs;
        if (markerCatalog) {
            markerFlags = markerCatalog->flagsForNode(nodeMeta);
            markerRefs = markerCatalog->refsForNode(nodeMeta);
        } else {
            parse_marker_info(dom, node, &markerFlags, &markerRefs);
        }
        const MarkerContourSet* authoredMarkerContours =
                markerCatalog ? markerCatalog->authoredMarkerContoursForNode(nodeMeta) : nullptr;
        MarkerContourSet transformedMarkerContours;
        if (authoredMarkerContours && !ctx.matrix.isIdentity()) {
            transformedMarkerContours = transform_marker_contours(*authoredMarkerContours, ctx.matrix);
            authoredMarkerContours = &transformedMarkerContours;
        }
        append_stroke_outputs(path,
                              style,
                              markerFlags,
                              markerRefs,
                              markerCatalog,
                              authoredMarkerContours,
                              ctx.lengths,
                              ctx.matrix,
                              nodeMeta,
                              outStrokePaths,
                              outFillShapes);
    }
}

static void traverse_node(const SkDOM& dom,
                          const SkDOM::Node* node,
                          const TraversalContext& parentCtx,
                          bool isRootSvg,
                          const ComputedStyle& parentStyle,
                          const MarkerCatalog* markerCatalog,
                          uint32_t* ioNodeIndex,
                          std::vector<SvgFillShape>* outFillShapes,
                          std::vector<SvgStrokePath>* outStrokePaths) {
    const std::string_view name = local_name(dom.getName(node));
    if (name == "svg") {
        traverse_svg_node(
                dom, node, parentCtx, isRootSvg, parentStyle, markerCatalog, ioNodeIndex, outFillShapes, outStrokePaths);
    } else if (name == "g") {
        traverse_group_node(dom, node, parentCtx, parentStyle, markerCatalog, ioNodeIndex, outFillShapes, outStrokePaths);
    } else if (name == "path" || name == "line" || name == "rect" || name == "circle" || name == "ellipse" ||
               name == "polygon" || name == "polyline") {
        traverse_shape_node(
                dom, node, name, parentCtx, parentStyle, markerCatalog, ioNodeIndex, outFillShapes, outStrokePaths);
    } else if (name == "defs" || name == "marker" || name == "metadata" || name == "title" || name == "desc" ||
               name == "namedview" || name == "RDF" || name == "Work" || name == "format") {
        return;
    } else {
        return;
    }
}

static bool collect_svg_outputs(const std::string& svgPath,
                                std::vector<SvgFillShape>* outFillShapes,
                                std::vector<SvgStrokePath>* outStrokePaths,
                                std::string* error) {
    const std::string xml = load_file_text(svgPath);
    if (xml.empty()) {
        if (error) {
            *error = "failed to read SVG file";
        }
        return false;
    }

    StringStream stream(xml);
    SkDOM dom;
    const SkDOM::Node* root = dom.build(stream);
    if (!root || dom.getType(root) != SkDOM::kElement_Type || local_name(dom.getName(root)) != "svg") {
        if (error) {
            *error = "SkDOM::build failed";
        }
        return false;
    }
    if (!validate_supported_svg_node_recursive(dom, root, false, error)) {
        return false;
    }
    const MarkerCatalog markerCatalog = build_marker_catalog(xml);

    if (outFillShapes) {
        outFillShapes->clear();
    }
    if (outStrokePaths) {
        outStrokePaths->clear();
    }

    TraversalContext rootCtx;
    rootCtx.lengths.viewport = compute_initial_viewport(dom, root);
    uint32_t nodeIndex = 0;
    traverse_node(
            dom, root, rootCtx, true, ComputedStyle{}, &markerCatalog, &nodeIndex, outFillShapes, outStrokePaths);
    return true;
}

}  // namespace

bool LoadSvgFileToFillShapes(const std::string& svgPath,
                             std::vector<SvgFillShape>* outShapes,
                             std::string* error) {
    if (!outShapes) {
        if (error) {
            *error = "outShapes is null";
        }
        return false;
    }
    if (!collect_svg_outputs(svgPath, outShapes, nullptr, error)) {
        return false;
    }
    if (outShapes->empty()) {
        if (error) {
            *error = "SVG has no visible filled path contours";
        }
        return false;
    }
    return true;
}

bool LoadSvgFileToPath(const std::string& svgPath, SkPath* outPath, std::string* error) {
    if (!outPath) {
        if (error) {
            *error = "outPath is null";
        }
        return false;
    }

    std::vector<SvgFillShape> fillShapes;
    if (!LoadSvgFileToFillShapes(svgPath, &fillShapes, error)) {
        return false;
    }

    SkPathBuilder builder;
    bool fillTypeAssigned = false;
    int verbCount = 0;
    for (const SvgFillShape& fillShape : fillShapes) {
        if (!fillTypeAssigned) {
            builder.setFillType(fillShape.skPath.getFillType());
            fillTypeAssigned = true;
        }
        builder.addPath(fillShape.skPath);
        verbCount += std::max(fillShape.skPath.countVerbs(), 0);
    }
    if (verbCount == 0) {
        if (error) {
            *error = "SVG has no visible filled path contours";
        }
        return false;
    }

    *outPath = builder.detach();
    return true;
}

bool LoadSvgFileToStrokePaths(const std::string& svgPath,
                              std::vector<SvgStrokePath>* outPaths,
                              std::string* error) {
    if (!outPaths) {
        if (error) {
            *error = "outPaths is null";
        }
        return false;
    }
    return collect_svg_outputs(svgPath, nullptr, outPaths, error);
}

}  // namespace skia_port
