#pragma once

#include "SkiaPathMeshPort.h"

#include <string>
#include <vector>

namespace skia_port {

struct SvgNodeMetadata {
    std::string nodeTag;
    std::string nodeId;
    uint32_t nodeIndex = 0;
    uint32_t contourIndex = 0;
};

struct SvgNodePaintInfo {
    Mat3 nodeTransform{};
    float currentColor[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    float resolvedColor[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    float opacity = 1.0f;
    float fillOpacity = 1.0f;
    float strokeOpacity = 1.0f;
};

struct SvgFillShape {
    // Authoritative path for tessellation/capture main chain.
    SkPath skPath;
    // Legacy debug/demo copy retained for local contour extraction helpers.
    Path path;
    SvgNodeMetadata node;
    SvgNodePaintInfo paint;
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
};

enum class SvgLineCap {
    kButt,
    kRound,
    kSquare,
};

enum class SvgLineJoin {
    kMiter,
    kRound,
    kBevel,
};

struct SvgMarkerVertex {
    Vec2 point{};
    Vec2 incomingDirection{};
    Vec2 outgoingDirection{};
};

struct SvgStrokePath {
    // Authoritative path for tessellation/capture main chain.
    SkPath skPath;
    // Legacy adapter copy of the original curve path for Path -> SkPath comparison tools.
    Path path;
    SvgNodeMetadata node;
    SvgNodePaintInfo paint;
    // Flattened polyline retained only for local CPU stroke mesh / marker overlay helpers.
    std::vector<Vec2> points;
    // Marker anchors track authored path vertices and tangents, not flattened polyline samples.
    std::vector<SvgMarkerVertex> markerVertices;
    bool closed = false;
    float width = 1.0f;
    float miterLimit = 4.0f;
    SvgLineCap lineCap = SvgLineCap::kButt;
    SvgLineJoin lineJoin = SvgLineJoin::kMiter;
    std::vector<float> dashArray;
    float dashOffset = 0.0f;
    bool markerStart = false;
    bool markerMid = false;
    bool markerEnd = false;
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
};

// Parses an SVG file and returns visible, solid-filled shapes as independent paths with RGBA color.
// Marker arrowheads attached to visible strokes are emitted as additional filled paths so the
// tessellation main chain can render them without a separate marker overlay pass.
// Returns false if the file uses SVG features outside the current minimal subset.
bool LoadSvgFileToFillShapes(const std::string& svgPath,
                             std::vector<SvgFillShape>* outShapes,
                             std::string* error = nullptr);

// Parses an SVG file and returns visible, solid-color stroke centerlines with style metadata.
// Marker flags are parsed from marker-start/mid/end attributes (or style entries) by shape id.
// Returns false if the file uses SVG features outside the current minimal subset.
bool LoadSvgFileToStrokePaths(const std::string& svgPath,
                              std::vector<SvgStrokePath>* outPaths,
                                 std::string* error = nullptr);

// Parses an SVG file and converts visible filled SVG paths into a single SkPath.
// Returns false if the file uses SVG features outside the current minimal subset.
bool LoadSvgFileToPath(const std::string& svgPath,
                       SkPath* outPath,
                       std::string* error = nullptr);

}  // namespace skia_port
