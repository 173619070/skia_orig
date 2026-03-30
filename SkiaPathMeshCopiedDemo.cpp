#include <wx/wx.h>
#include <wx/panel.h>
#include <wx/filedlg.h>

#include <vulkan/vulkan.h>
#include <vulkan/vulkan_win32.h>

#include "SkiaPathMeshPort.h"
#include "SkiaVkTessPlanExecutor.h"
#include "SkiaSvgPathLoader.h"
#include "include/core/SkPaint.h"
#include <ported_skia/src/gpu/tessellate/Tessellation.h>
#include "generated_shaders/mesh_frag_spv.h"
#include "generated_shaders/mesh_vert_spv.h"
#include "generated_shaders/patch_frag_spv.h"
#include "generated_shaders/patch_tesc_spv.h"
#include "generated_shaders/patch_tese_spv.h"
#include "generated_shaders/patch_vert_spv.h"
#include "generated_shaders/patch_fan_vert_spv.h"
#include "generated_shaders/bbox_vert_spv.h"
#include "generated_shaders/hull_vert_spv.h"
#include "generated_shaders/stroke_vert_spv.h"
#include "generated_shaders/stroke_frag_spv.h"
#include "generated_shaders/tess_fill_vert_spv.h"
#include "generated_shaders/tess_fill_frag_spv.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

constexpr bool kDrawTriangulationEdges = false;
constexpr bool kSnapStrokeVerticesToPixelCenter = false;
constexpr bool kEnableCoverageAA = true;
constexpr bool kEnableDebugMeshOverlay = false;
// Coverage AA fringe in device pixels (applied per side on stroke outer edge).
constexpr float kCoverageAARadiusPx = 0.5f;
constexpr bool kEnableDebugAATestDiagonalRays = false;

struct Vertex {
    float x;
    float y;
    float r;
    float g;
    float b;
    float a;
    float coverage;
};

struct PatchInstance {
    float p0x;
    float p0y;
    float p1x;
    float p1y;
    float p2x;
    float p2y;
    float p3x;
    float p3y;
    float curveType;
};
static_assert(sizeof(PatchInstance) == sizeof(float) * 9, "PatchInstance layout must match patch vertex format.");

struct PatchDrawBatch {
    uint32_t firstInstance = 0;
    uint32_t instanceCount = 0;
    int requiredResolveLevel = 1;
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
};

struct PatchPushConstants {
    float viewportScaleX = 1.0f;
    float viewportScaleY = 1.0f;
    float maxResolveLevel = 1.0f;
    float _pad0 = 0.0f;
    float fillColor[4] = {0.0f, 0.0f, 0.0f, 1.0f};
};

struct QueueFamilyIndices {
    std::optional<uint32_t> graphics;
    std::optional<uint32_t> present;
    bool complete() const { return graphics.has_value() && present.has_value(); }
};

struct SwapchainSupport {
    VkSurfaceCapabilitiesKHR caps{};
    std::vector<VkSurfaceFormatKHR> formats;
    std::vector<VkPresentModeKHR> presentModes;
};

struct StrokeSubpath {
    std::vector<skia_port::Vec2> points;
    bool closed = false;
};

struct FillContour {
    std::vector<skia_port::Vec2> points;
    bool closed = false;
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
};

static skia_port::Vec2 VecAdd(const skia_port::Vec2& a, const skia_port::Vec2& b) {
    return {a.x + b.x, a.y + b.y};
}

static skia_port::Vec2 VecSub(const skia_port::Vec2& a, const skia_port::Vec2& b) {
    return {a.x - b.x, a.y - b.y};
}

static skia_port::Vec2 VecMul(const skia_port::Vec2& v, float s) {
    return {v.x * s, v.y * s};
}

static float VecDot(const skia_port::Vec2& a, const skia_port::Vec2& b) {
    return a.x * b.x + a.y * b.y;
}

static float VecCross(const skia_port::Vec2& a, const skia_port::Vec2& b) {
    return a.x * b.y - a.y * b.x;
}

static float VecLength(const skia_port::Vec2& v) {
    return std::sqrt(VecDot(v, v));
}

static skia_port::Vec2 VecNormalize(const skia_port::Vec2& v) {
    const float len = VecLength(v);
    if (len <= 1e-7f) {
        return {0.0f, 0.0f};
    }
    return {v.x / len, v.y / len};
}

static skia_port::Vec2 VecPerpLeft(const skia_port::Vec2& v) {
    return {-v.y, v.x};
}

static skia_port::Vec2 VecLerp(const skia_port::Vec2& a, const skia_port::Vec2& b, float t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t};
}

static bool VecNearlyEqual(const skia_port::Vec2& a, const skia_port::Vec2& b, float eps = 1e-5f) {
    return std::fabs(a.x - b.x) <= eps && std::fabs(a.y - b.y) <= eps;
}

static void FlattenQuadRecursive(const skia_port::Vec2& p0,
                                 const skia_port::Vec2& p1,
                                 const skia_port::Vec2& p2,
                                 float toleranceSq,
                                 int depth,
                                 std::vector<skia_port::Vec2>* outPoints) {
    const skia_port::Vec2 d = VecSub(p2, p0);
    const float lenSq = VecDot(d, d);
    float distSq = VecDot(VecSub(p1, p0), VecSub(p1, p0));
    if (lenSq > 1e-12f) {
        float t = VecDot(VecSub(p1, p0), d) / lenSq;
        if (t < 0.0f) t = 0.0f;
        if (t > 1.0f) t = 1.0f;
        const skia_port::Vec2 proj = VecAdd(p0, VecMul(d, t));
        const skia_port::Vec2 delta = VecSub(p1, proj);
        distSq = VecDot(delta, delta);
    }
    if (depth >= 10 || distSq <= toleranceSq) {
        outPoints->push_back(p2);
        return;
    }

    const skia_port::Vec2 p01 = VecMul(VecAdd(p0, p1), 0.5f);
    const skia_port::Vec2 p12 = VecMul(VecAdd(p1, p2), 0.5f);
    const skia_port::Vec2 mid = VecMul(VecAdd(p01, p12), 0.5f);

    FlattenQuadRecursive(p0, p01, mid, toleranceSq, depth + 1, outPoints);
    FlattenQuadRecursive(mid, p12, p2, toleranceSq, depth + 1, outPoints);
}

static void FlattenCubicRecursive(const skia_port::Vec2& p0,
                                  const skia_port::Vec2& p1,
                                  const skia_port::Vec2& p2,
                                  const skia_port::Vec2& p3,
                                  float toleranceSq,
                                  int depth,
                                  std::vector<skia_port::Vec2>* outPoints) {
    const skia_port::Vec2 d = VecSub(p3, p0);
    const float lenSq = VecDot(d, d);
    float d1 = VecDot(VecSub(p1, p0), VecSub(p1, p0));
    float d2 = VecDot(VecSub(p2, p0), VecSub(p2, p0));
    if (lenSq > 1e-12f) {
        float t1 = VecDot(VecSub(p1, p0), d) / lenSq;
        if (t1 < 0.0f) t1 = 0.0f;
        if (t1 > 1.0f) t1 = 1.0f;
        float t2 = VecDot(VecSub(p2, p0), d) / lenSq;
        if (t2 < 0.0f) t2 = 0.0f;
        if (t2 > 1.0f) t2 = 1.0f;
        const skia_port::Vec2 proj1 = VecAdd(p0, VecMul(d, t1));
        const skia_port::Vec2 proj2 = VecAdd(p0, VecMul(d, t2));
        const skia_port::Vec2 delta1 = VecSub(p1, proj1);
        const skia_port::Vec2 delta2 = VecSub(p2, proj2);
        d1 = VecDot(delta1, delta1);
        d2 = VecDot(delta2, delta2);
    }
    if (depth >= 12 || (d1 <= toleranceSq && d2 <= toleranceSq)) {
        outPoints->push_back(p3);
        return;
    }

    const skia_port::Vec2 p01 = VecMul(VecAdd(p0, p1), 0.5f);
    const skia_port::Vec2 p12 = VecMul(VecAdd(p1, p2), 0.5f);
    const skia_port::Vec2 p23 = VecMul(VecAdd(p2, p3), 0.5f);
    const skia_port::Vec2 p012 = VecMul(VecAdd(p01, p12), 0.5f);
    const skia_port::Vec2 p123 = VecMul(VecAdd(p12, p23), 0.5f);
    const skia_port::Vec2 mid = VecMul(VecAdd(p012, p123), 0.5f);

    FlattenCubicRecursive(p0, p01, p012, mid, toleranceSq, depth + 1, outPoints);
    FlattenCubicRecursive(mid, p123, p23, p3, toleranceSq, depth + 1, outPoints);
}

static void FlattenConicRecursive(const skia_port::Vec2& p0,
                                  const skia_port::Vec2& p1,
                                  const skia_port::Vec2& p2,
                                  float w,
                                  float toleranceSq,
                                  std::vector<skia_port::Vec2>* outPoints) {
    SkPoint quads[33];
    const int quadCount = SkPath::ConvertConicToQuads(SkPoint::Make(p0.x, p0.y),
                                                      SkPoint::Make(p1.x, p1.y),
                                                      SkPoint::Make(p2.x, p2.y),
                                                      w,
                                                      quads,
                                                      1.0f);
    const int pointCount = 2 * quadCount + 1;
    for (int i = 0; i + 2 < pointCount; i += 2) {
        std::vector<skia_port::Vec2> flat;
        flat.reserve(12);
        flat.push_back({quads[i].x(), quads[i].y()});
        FlattenQuadRecursive({quads[i].x(), quads[i].y()},
                             {quads[i + 1].x(), quads[i + 1].y()},
                             {quads[i + 2].x(), quads[i + 2].y()},
                             toleranceSq,
                             0,
                             &flat);
        for (size_t j = 1; j < flat.size(); ++j) {
            outPoints->push_back(flat[j]);
        }
    }
}

static void ExtractPathContours(const skia_port::Path& path,
                                float flattenTolerance,
                                std::vector<StrokeSubpath>* outContours) {
    if (!outContours) {
        return;
    }
    outContours->clear();

    const float tol = std::max(1e-4f, flattenTolerance);
    const float tolSq = tol * tol;

    std::vector<skia_port::Vec2> contour;
    skia_port::Vec2 current{};
    skia_port::Vec2 start{};
    bool hasCurrent = false;

    auto append_point = [&](const skia_port::Vec2& p) {
        if (contour.empty() || !VecNearlyEqual(contour.back(), p)) {
            contour.push_back(p);
        }
    };
    auto flush = [&](bool closed) {
        if (contour.size() >= 2) {
            if (closed && VecNearlyEqual(contour.front(), contour.back())) {
                contour.pop_back();
            }
            if (contour.size() >= 2) {
                outContours->push_back({contour, closed});
            }
        }
        contour.clear();
    };

    for (const auto& cmd : path.commands()) {
        switch (cmd.verb) {
            case skia_port::Path::Verb::kMove: {
                flush(false);
                start = cmd.p0;
                current = cmd.p0;
                hasCurrent = true;
                contour.push_back(current);
                break;
            }
            case skia_port::Path::Verb::kLine: {
                if (!hasCurrent) {
                    start = cmd.p0;
                    current = cmd.p0;
                    hasCurrent = true;
                    contour.push_back(current);
                    break;
                }
                append_point(cmd.p0);
                current = cmd.p0;
                break;
            }
            case skia_port::Path::Verb::kQuad: {
                if (!hasCurrent) {
                    break;
                }
                std::vector<skia_port::Vec2> flat;
                flat.reserve(16);
                flat.push_back(current);
                FlattenQuadRecursive(current, cmd.p0, cmd.p1, tolSq, 0, &flat);
                for (size_t i = 1; i < flat.size(); ++i) {
                    append_point(flat[i]);
                }
                current = cmd.p1;
                break;
            }
            case skia_port::Path::Verb::kConic: {
                if (!hasCurrent) {
                    break;
                }
                std::vector<skia_port::Vec2> flat;
                flat.reserve(20);
                flat.push_back(current);
                FlattenConicRecursive(current, cmd.p0, cmd.p1, cmd.w, tolSq, &flat);
                for (size_t i = 1; i < flat.size(); ++i) {
                    append_point(flat[i]);
                }
                current = cmd.p1;
                break;
            }
            case skia_port::Path::Verb::kCubic: {
                if (!hasCurrent) {
                    break;
                }
                std::vector<skia_port::Vec2> flat;
                flat.reserve(20);
                flat.push_back(current);
                FlattenCubicRecursive(current, cmd.p0, cmd.p1, cmd.p2, tolSq, 0, &flat);
                for (size_t i = 1; i < flat.size(); ++i) {
                    append_point(flat[i]);
                }
                current = cmd.p2;
                break;
            }
            case skia_port::Path::Verb::kClose: {
                if (!hasCurrent) {
                    break;
                }
                append_point(start);
                flush(true);
                hasCurrent = false;
                break;
            }
        }
    }

    flush(false);
}

static void ExpandBoundsWithPoint(const skia_port::Vec2& p,
                                  float* minX,
                                  float* minY,
                                  float* maxX,
                                  float* maxY,
                                  bool* hasAny) {
    if (p.x < *minX) *minX = p.x;
    if (p.y < *minY) *minY = p.y;
    if (p.x > *maxX) *maxX = p.x;
    if (p.y > *maxY) *maxY = p.y;
    *hasAny = true;
}

static bool ComputeSvgSourceBounds(const std::vector<skia_port::SvgFillShape>& fillShapes,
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
        if (!bounds.isEmpty()) {
            ExpandBoundsWithPoint({bounds.left(), bounds.top()}, minX, minY, maxX, maxY, &hasAny);
            ExpandBoundsWithPoint({bounds.right(), bounds.bottom()},
                                  minX,
                                  minY,
                                  maxX,
                                  maxY,
                                  &hasAny);
        }
    }

    for (const auto& stroke : strokePaths) {
        const SkRect bounds = stroke.skPath.getBounds();
        if (!bounds.isEmpty()) {
            ExpandBoundsWithPoint({bounds.left(), bounds.top()}, minX, minY, maxX, maxY, &hasAny);
            ExpandBoundsWithPoint({bounds.right(), bounds.bottom()},
                                  minX,
                                  minY,
                                  maxX,
                                  maxY,
                                  &hasAny);
        }
    }

    return hasAny;
}

static void AppendAATestDiagonalRays(const std::vector<skia_port::SvgFillShape>& fillShapes,
                                     std::vector<skia_port::SvgStrokePath>* strokePaths) {
    if (!strokePaths || !kEnableDebugAATestDiagonalRays) {
        return;
    }

    float minX = 0.0f;
    float minY = 0.0f;
    float maxX = 0.0f;
    float maxY = 0.0f;
    if (!ComputeSvgSourceBounds(fillShapes, *strokePaths, &minX, &minY, &maxX, &maxY)) {
        return;
    }

    const float w = std::max(1.0f, maxX - minX);
    const float h = std::max(1.0f, maxY - minY);
    const float len = std::max(24.0f, std::min(w, h) * 0.12f);
    const skia_port::Vec2 center{minX + w * 0.78f, minY + h * 0.78f};

    const float invSqrt2 = 0.7071067811865476f;
    const std::array<skia_port::Vec2, 4> dirs = {{
        {invSqrt2, invSqrt2},
        {-invSqrt2, invSqrt2},
        {-invSqrt2, -invSqrt2},
        {invSqrt2, -invSqrt2},
    }};

    for (const auto& d : dirs) {
        skia_port::SvgStrokePath ray;
        ray.closed = false;
        ray.width = 1.0f;
        ray.miterLimit = 4.0f;
        ray.lineCap = skia_port::SvgLineCap::kButt;
        ray.lineJoin = skia_port::SvgLineJoin::kMiter;
        ray.r = 0.85f;
        ray.g = 0.10f;
        ray.b = 0.10f;
        ray.a = 1.0f;
        ray.points.push_back(center);
        ray.points.push_back({center.x + d.x * len, center.y + d.y * len});
        skia_port::Path rayPath;
        rayPath.moveTo(ray.points[0].x, ray.points[0].y);
        rayPath.lineTo(ray.points[1].x, ray.points[1].y);
        ray.skPath = skia_port::ToSkPath(rayPath);
        strokePaths->push_back(std::move(ray));
    }
}

static float GetAspectScaleX(const wxWindow* window) {
    if (!window) {
        return 1.0f;
    }
    int w = 0;
    int h = 0;
    const_cast<wxWindow*>(window)->GetClientSize(&w, &h);
    if (w <= 0 || h <= 0) {
        return 1.0f;
    }
    return static_cast<float>(h) / static_cast<float>(w);
}

static void AppendTriangle(std::vector<Vertex>* vertices,
                           std::vector<uint32_t>* indices,
                           const skia_port::Vec2& p0,
                           const skia_port::Vec2& p1,
                           const skia_port::Vec2& p2,
                           float r,
                           float g,
                           float b,
                           float a) {
    const float cov = 1.0f;
    const uint32_t base = static_cast<uint32_t>(vertices->size());
    Vertex v0{p0.x, p0.y, r, g, b, a, cov};
    Vertex v1{p1.x, p1.y, r, g, b, a, cov};
    Vertex v2{p2.x, p2.y, r, g, b, a, cov};
    vertices->push_back(v0);
    vertices->push_back(v1);
    vertices->push_back(v2);
    indices->push_back(base + 0);
    indices->push_back(base + 1);
    indices->push_back(base + 2);
}

static void AppendTriangleWithCoverage(std::vector<Vertex>* vertices,
                                       std::vector<uint32_t>* indices,
                                       const skia_port::Vec2& p0,
                                       const skia_port::Vec2& p1,
                                       const skia_port::Vec2& p2,
                                       float r,
                                       float g,
                                       float b,
                                       float a,
                                       float cov0,
                                       float cov1,
                                       float cov2) {
    const uint32_t base = static_cast<uint32_t>(vertices->size());
    Vertex v0{p0.x, p0.y, r, g, b, a, cov0};
    Vertex v1{p1.x, p1.y, r, g, b, a, cov1};
    Vertex v2{p2.x, p2.y, r, g, b, a, cov2};
    vertices->push_back(v0);
    vertices->push_back(v1);
    vertices->push_back(v2);
    indices->push_back(base + 0);
    indices->push_back(base + 1);
    indices->push_back(base + 2);
}

static void AppendQuad(std::vector<Vertex>* vertices,
                       std::vector<uint32_t>* indices,
                       const skia_port::Vec2& p0,
                       const skia_port::Vec2& p1,
                       const skia_port::Vec2& p2,
                       const skia_port::Vec2& p3,
                       float r,
                       float g,
                       float b,
                       float a) {
    AppendTriangle(vertices, indices, p0, p1, p2, r, g, b, a);
    AppendTriangle(vertices, indices, p0, p2, p3, r, g, b, a);
}

static void AppendQuadWithCoverage(std::vector<Vertex>* vertices,
                                   std::vector<uint32_t>* indices,
                                   const skia_port::Vec2& p0,
                                   const skia_port::Vec2& p1,
                                   const skia_port::Vec2& p2,
                                   const skia_port::Vec2& p3,
                                   float r,
                                   float g,
                                   float b,
                                   float a,
                                   float cov0,
                                   float cov1,
                                   float cov2,
                                   float cov3) {
    AppendTriangleWithCoverage(vertices, indices, p0, p1, p2, r, g, b, a, cov0, cov1, cov2);
    AppendTriangleWithCoverage(vertices, indices, p0, p2, p3, r, g, b, a, cov0, cov2, cov3);
}

static void AppendFillContourAA(const std::vector<skia_port::Vec2>& points,
                                bool closed,
                                float aaRadius,
                                float r,
                                float g,
                                float b,
                                float a,
                                std::vector<Vertex>* vertices,
                                std::vector<uint32_t>* indices) {
    if (aaRadius <= 1e-6f || points.size() < 2) {
        return;
    }

    const size_t n = points.size();
    const size_t segCount = closed ? n : (n - 1);
    for (size_t i = 0; i < segCount; ++i) {
        const skia_port::Vec2 p0 = points[i];
        const skia_port::Vec2 p1 = points[(i + 1) % n];
        const skia_port::Vec2 d = VecSub(p1, p0);
        const float len = VecLength(d);
        if (len <= 1e-6f) {
            continue;
        }
        const skia_port::Vec2 dir = VecMul(d, 1.0f / len);
        const skia_port::Vec2 nrm = VecPerpLeft(dir);
        const skia_port::Vec2 off = VecMul(nrm, aaRadius);

        const skia_port::Vec2 p0Plus = VecAdd(p0, off);
        const skia_port::Vec2 p1Plus = VecAdd(p1, off);
        const skia_port::Vec2 p0Minus = VecSub(p0, off);
        const skia_port::Vec2 p1Minus = VecSub(p1, off);

        AppendQuadWithCoverage(
            vertices, indices, p0, p1, p1Plus, p0Plus, r, g, b, a, 1.0f, 1.0f, 0.0f, 0.0f);
        AppendQuadWithCoverage(
            vertices, indices, p0, p0Minus, p1Minus, p1, r, g, b, a, 1.0f, 0.0f, 0.0f, 1.0f);
    }
}

static bool LineLineIntersection(const skia_port::Vec2& p,
                                 const skia_port::Vec2& r,
                                 const skia_port::Vec2& q,
                                 const skia_port::Vec2& s,
                                 skia_port::Vec2* out) {
    const float rxs = VecCross(r, s);
    if (std::fabs(rxs) <= 1e-7f) {
        return false;
    }
    const skia_port::Vec2 qp = VecSub(q, p);
    const float t = VecCross(qp, s) / rxs;
    *out = VecAdd(p, VecMul(r, t));
    return true;
}

static void AppendArcFan(std::vector<Vertex>* vertices,
                         std::vector<uint32_t>* indices,
                         const skia_port::Vec2& center,
                         const skia_port::Vec2& fromVec,
                         const skia_port::Vec2& toVec,
                         bool ccw,
                         float radius,
                         float r,
                         float g,
                         float b,
                         float a) {
    constexpr float kPi = 3.14159265358979323846f;
    float a0 = std::atan2(fromVec.y, fromVec.x);
    float a1 = std::atan2(toVec.y, toVec.x);
    if (ccw) {
        while (a1 <= a0) {
            a1 += 2.0f * kPi;
        }
    } else {
        while (a1 >= a0) {
            a1 -= 2.0f * kPi;
        }
    }
    const float sweep = a1 - a0;
    const int steps = std::max(1, static_cast<int>(std::ceil(std::fabs(sweep) / (kPi / 12.0f))));
    for (int i = 0; i < steps; ++i) {
        const float t0 = static_cast<float>(i) / static_cast<float>(steps);
        const float t1 = static_cast<float>(i + 1) / static_cast<float>(steps);
        const float aa = a0 + sweep * t0;
        const float bb = a0 + sweep * t1;
        const skia_port::Vec2 p0{center.x + std::cos(aa) * radius, center.y + std::sin(aa) * radius};
        const skia_port::Vec2 p1{center.x + std::cos(bb) * radius, center.y + std::sin(bb) * radius};
        AppendTriangle(vertices, indices, center, p0, p1, r, g, b, a);
    }
}

static std::vector<StrokeSubpath> BuildDashedSubpaths(const skia_port::SvgStrokePath& stroke) {
    std::vector<StrokeSubpath> out;
    if (stroke.points.size() < 2) {
        return out;
    }

    std::vector<float> pattern;
    pattern.reserve(stroke.dashArray.size());
    for (float d : stroke.dashArray) {
        if (d > 1e-4f) {
            pattern.push_back(d);
        }
    }
    if (pattern.empty()) {
        out.push_back({stroke.points, stroke.closed});
        return out;
    }

    if ((pattern.size() % 2) != 0) {
        const size_t n = pattern.size();
        pattern.reserve(n * 2);
        for (size_t i = 0; i < n; ++i) {
            pattern.push_back(pattern[i]);
        }
    }

    float total = 0.0f;
    for (float d : pattern) {
        total += d;
    }
    if (total <= 1e-4f) {
        out.push_back({stroke.points, stroke.closed});
        return out;
    }

    float offset = std::fmod(stroke.dashOffset, total);
    if (offset < 0.0f) {
        offset += total;
    }

    size_t patternIndex = 0;
    bool draw = true;
    float remaining = pattern[0];
    while (offset > remaining + 1e-5f) {
        offset -= remaining;
        patternIndex = (patternIndex + 1) % pattern.size();
        draw = !draw;
        remaining = pattern[patternIndex];
    }
    remaining -= offset;
    if (remaining <= 1e-5f) {
        patternIndex = (patternIndex + 1) % pattern.size();
        draw = !draw;
        remaining = pattern[patternIndex];
    }

    std::vector<skia_port::Vec2> current;
    auto flush_current = [&]() {
        if (current.size() >= 2) {
            out.push_back({current, false});
        }
        current.clear();
    };
    auto append_current = [&](const skia_port::Vec2& p) {
        if (current.empty() || !VecNearlyEqual(current.back(), p)) {
            current.push_back(p);
        }
    };

    const size_t segCount = stroke.closed ? stroke.points.size() : stroke.points.size() - 1;
    for (size_t i = 0; i < segCount; ++i) {
        const skia_port::Vec2 a = stroke.points[i];
        const skia_port::Vec2 b = stroke.points[(i + 1) % stroke.points.size()];
        const skia_port::Vec2 delta = VecSub(b, a);
        const float segLen = VecLength(delta);
        if (segLen <= 1e-6f) {
            continue;
        }

        float consumed = 0.0f;
        while (consumed < segLen - 1e-5f) {
            const float step = std::min(remaining, segLen - consumed);
            const skia_port::Vec2 p0 = VecLerp(a, b, consumed / segLen);
            const skia_port::Vec2 p1 = VecLerp(a, b, (consumed + step) / segLen);

            if (draw) {
                append_current(p0);
                append_current(p1);
            } else {
                flush_current();
            }

            consumed += step;
            remaining -= step;
            if (remaining <= 1e-5f) {
                if (!draw) {
                    flush_current();
                }
                patternIndex = (patternIndex + 1) % pattern.size();
                draw = !draw;
                remaining = pattern[patternIndex];
                if (!draw) {
                    flush_current();
                }
            }
        }
    }
    flush_current();
    return out;
}

static void AppendStrokeSubpathMesh(const StrokeSubpath& subpath,
                                    const skia_port::SvgStrokePath& style,
                                    float aaRadius,
                                    std::vector<Vertex>* vertices,
                                    std::vector<uint32_t>* indices) {
    std::vector<skia_port::Vec2> pts;
    pts.reserve(subpath.points.size());
    for (const auto& p : subpath.points) {
        if (pts.empty() || !VecNearlyEqual(pts.back(), p)) {
            pts.push_back(p);
        }
    }
    if (subpath.closed && pts.size() >= 3 && VecNearlyEqual(pts.front(), pts.back())) {
        pts.pop_back();
    }
    if (pts.size() < 2 || style.width <= 1e-4f) {
        return;
    }

    struct Segment {
        skia_port::Vec2 p0{};
        skia_port::Vec2 p1{};
        skia_port::Vec2 dir{};
        skia_port::Vec2 n{};
    };

    std::vector<Segment> segs;
    const size_t segCount = subpath.closed ? pts.size() : pts.size() - 1;
    segs.reserve(segCount);
    for (size_t i = 0; i < segCount; ++i) {
        const skia_port::Vec2 p0 = pts[i];
        const skia_port::Vec2 p1 = pts[(i + 1) % pts.size()];
        const skia_port::Vec2 d = VecSub(p1, p0);
        const float len = VecLength(d);
        if (len <= 1e-6f) {
            continue;
        }
        const skia_port::Vec2 dir = VecMul(d, 1.0f / len);
        segs.push_back({p0, p1, dir, VecPerpLeft(dir)});
    }
    if (segs.empty()) {
        return;
    }

    const float hw = style.width * 0.5f;
    const float fringe = std::max(0.0f, aaRadius);
    const float coreHW = std::max(0.0f, hw - fringe);
    const float outerHW = hw + fringe;

    for (size_t i = 0; i < segs.size(); ++i) {
        skia_port::Vec2 start = segs[i].p0;
        skia_port::Vec2 end = segs[i].p1;
        if (!subpath.closed) {
            if (i == 0 && style.lineCap == skia_port::SvgLineCap::kSquare) {
                start = VecSub(start, VecMul(segs[i].dir, coreHW));
            } else if (i == 0 && style.lineCap == skia_port::SvgLineCap::kButt) {
                // Center the AA transition around the butt cap edge.
                start = VecAdd(start, VecMul(segs[i].dir, fringe));
            }
            if (i + 1 == segs.size() && style.lineCap == skia_port::SvgLineCap::kSquare) {
                end = VecAdd(end, VecMul(segs[i].dir, coreHW));
            } else if (i + 1 == segs.size() && style.lineCap == skia_port::SvgLineCap::kButt) {
                end = VecSub(end, VecMul(segs[i].dir, fringe));
            }
        }

        const skia_port::Vec2 off = VecMul(segs[i].n, coreHW);
        const skia_port::Vec2 p0l = VecAdd(start, off);
        const skia_port::Vec2 p0r = VecSub(start, off);
        const skia_port::Vec2 p1l = VecAdd(end, off);
        const skia_port::Vec2 p1r = VecSub(end, off);
        AppendQuad(vertices, indices, p0l, p0r, p1r, p1l, style.r, style.g, style.b, style.a);

        if (fringe > 1e-6f) {
            const skia_port::Vec2 offAA = VecMul(segs[i].n, outerHW);
            const skia_port::Vec2 p0lOut = VecAdd(start, offAA);
            const skia_port::Vec2 p1lOut = VecAdd(end, offAA);
            const skia_port::Vec2 p0rOut = VecSub(start, offAA);
            const skia_port::Vec2 p1rOut = VecSub(end, offAA);

            AppendQuadWithCoverage(vertices,
                                   indices,
                                   p0l,
                                   p1l,
                                   p1lOut,
                                   p0lOut,
                                   style.r,
                                   style.g,
                                   style.b,
                                   style.a,
                                   1.0f,
                                   1.0f,
                                   0.0f,
                                   0.0f);
            AppendQuadWithCoverage(vertices,
                                   indices,
                                   p0r,
                                   p0rOut,
                                   p1rOut,
                                   p1r,
                                   style.r,
                                   style.g,
                                   style.b,
                                   style.a,
                                   1.0f,
                                   0.0f,
                                   0.0f,
                                   1.0f);
        }
    }

    for (size_t i = 0; i < segs.size(); ++i) {
        if (!subpath.closed && i + 1 >= segs.size()) {
            break;
        }
        const size_t j = (i + 1) % segs.size();
        const skia_port::Vec2 joint = segs[i].p1;
        const float turn = VecCross(segs[i].dir, segs[j].dir);
        if (std::fabs(turn) <= 1e-5f) {
            continue;
        }
        const bool leftTurn = turn > 0.0f;
        const skia_port::Vec2 outerPrev =
            VecAdd(joint, VecMul(leftTurn ? segs[i].n : VecMul(segs[i].n, -1.0f), coreHW));
        const skia_port::Vec2 outerNext =
            VecAdd(joint, VecMul(leftTurn ? segs[j].n : VecMul(segs[j].n, -1.0f), coreHW));

        if (style.lineJoin == skia_port::SvgLineJoin::kRound) {
            AppendArcFan(vertices,
                         indices,
                         joint,
                         VecSub(outerPrev, joint),
                         VecSub(outerNext, joint),
                         leftTurn,
                         coreHW,
                         style.r,
                         style.g,
                         style.b,
                         style.a);
            continue;
        }

        if (style.lineJoin == skia_port::SvgLineJoin::kMiter) {
            skia_port::Vec2 miterPoint{};
            if (LineLineIntersection(outerPrev, segs[i].dir, outerNext, segs[j].dir, &miterPoint)) {
                const float miterLen = VecLength(VecSub(miterPoint, joint));
                if (miterLen <= style.miterLimit * coreHW + 1e-4f) {
                    AppendTriangle(
                        vertices, indices, outerPrev, miterPoint, outerNext, style.r, style.g, style.b, style.a);
                    continue;
                }
            }
        }

        AppendTriangle(vertices, indices, joint, outerPrev, outerNext, style.r, style.g, style.b, style.a);
    }

    if (!subpath.closed && style.lineCap == skia_port::SvgLineCap::kRound) {
        const Segment& first = segs.front();
        const Segment& last = segs.back();
        AppendArcFan(vertices,
                     indices,
                     first.p0,
                     VecMul(first.n, -1.0f),
                     first.n,
                     false,
                     coreHW,
                     style.r,
                     style.g,
                     style.b,
                     style.a);
        AppendArcFan(vertices,
                     indices,
                     last.p1,
                     last.n,
                     VecMul(last.n, -1.0f),
                     false,
                     coreHW,
                     style.r,
                     style.g,
                     style.b,
                     style.a);
    }

    if (!subpath.closed && fringe > 1e-6f && style.lineCap != skia_port::SvgLineCap::kRound) {
        const Segment& first = segs.front();
        const Segment& last = segs.back();

        skia_port::Vec2 startCoreEdge = first.p0;
        skia_port::Vec2 startOuterEdge = first.p0;
        skia_port::Vec2 endCoreEdge = last.p1;
        skia_port::Vec2 endOuterEdge = last.p1;
        if (style.lineCap == skia_port::SvgLineCap::kSquare) {
            startCoreEdge = VecSub(first.p0, VecMul(first.dir, coreHW));
            startOuterEdge = VecSub(first.p0, VecMul(first.dir, outerHW));
            endCoreEdge = VecAdd(last.p1, VecMul(last.dir, coreHW));
            endOuterEdge = VecAdd(last.p1, VecMul(last.dir, outerHW));
        } else {
            // Butt caps: AA band straddles the cap edge at p0/p1.
            startCoreEdge = VecAdd(first.p0, VecMul(first.dir, fringe));
            startOuterEdge = VecSub(first.p0, VecMul(first.dir, fringe));
            endCoreEdge = VecSub(last.p1, VecMul(last.dir, fringe));
            endOuterEdge = VecAdd(last.p1, VecMul(last.dir, fringe));
        }

        const skia_port::Vec2 startL = VecAdd(startCoreEdge, VecMul(first.n, coreHW));
        const skia_port::Vec2 startR = VecSub(startCoreEdge, VecMul(first.n, coreHW));
        const skia_port::Vec2 startLOut = VecAdd(startOuterEdge, VecMul(first.n, outerHW));
        const skia_port::Vec2 startROut = VecSub(startOuterEdge, VecMul(first.n, outerHW));
        AppendQuadWithCoverage(vertices,
                               indices,
                               startL,
                               startR,
                               startROut,
                               startLOut,
                               style.r,
                               style.g,
                               style.b,
                               style.a,
                               1.0f,
                               1.0f,
                               0.0f,
                               0.0f);

        const skia_port::Vec2 endL = VecAdd(endCoreEdge, VecMul(last.n, coreHW));
        const skia_port::Vec2 endR = VecSub(endCoreEdge, VecMul(last.n, coreHW));
        const skia_port::Vec2 endLout = VecAdd(endOuterEdge, VecMul(last.n, outerHW));
        const skia_port::Vec2 endRout = VecSub(endOuterEdge, VecMul(last.n, outerHW));
        AppendQuadWithCoverage(vertices,
                               indices,
                               endL,
                               endLout,
                               endRout,
                               endR,
                               style.r,
                               style.g,
                               style.b,
                               style.a,
                               1.0f,
                               0.0f,
                               0.0f,
                               1.0f);
    }
}

static void AppendArrowMarker(std::vector<Vertex>* vertices,
                              std::vector<uint32_t>* indices,
                              const skia_port::Vec2& tip,
                              skia_port::Vec2 direction,
                              float strokeWidth,
                              float r,
                              float g,
                              float b,
                              float a) {
    direction = VecNormalize(direction);
    if (VecLength(direction) <= 1e-6f) {
        return;
    }
    const skia_port::Vec2 n = VecPerpLeft(direction);
    const float length = std::max(4.0f, strokeWidth * 4.0f);
    const float halfBase = std::max(2.0f, strokeWidth * 1.8f);
    const skia_port::Vec2 baseCenter = VecSub(tip, VecMul(direction, length));
    const skia_port::Vec2 p1 = VecAdd(baseCenter, VecMul(n, halfBase));
    const skia_port::Vec2 p2 = VecSub(baseCenter, VecMul(n, halfBase));
    AppendTriangle(vertices, indices, tip, p1, p2, r, g, b, a);
}

static void AppendStrokeMarkers(const skia_port::SvgStrokePath& stroke,
                                std::vector<Vertex>* vertices,
                                std::vector<uint32_t>* indices) {
    if (stroke.points.size() < 2) {
        return;
    }

    const size_t n = stroke.points.size();
    if (stroke.markerStart) {
        const skia_port::Vec2 dir = VecSub(stroke.points[0], stroke.points[1]);
        AppendArrowMarker(
            vertices, indices, stroke.points[0], dir, stroke.width, stroke.r, stroke.g, stroke.b, stroke.a);
    }
    if (stroke.markerEnd) {
        const skia_port::Vec2 tip = stroke.closed ? stroke.points[0] : stroke.points[n - 1];
        const skia_port::Vec2 prev = stroke.closed ? stroke.points[n - 1] : stroke.points[n - 2];
        const skia_port::Vec2 dir = VecSub(tip, prev);
        AppendArrowMarker(vertices, indices, tip, dir, stroke.width, stroke.r, stroke.g, stroke.b, stroke.a);
    }
    if (stroke.markerMid) {
        if (stroke.closed) {
            for (size_t i = 0; i < n; ++i) {
                const skia_port::Vec2 prev = stroke.points[(i + n - 1) % n];
                const skia_port::Vec2 next = stroke.points[(i + 1) % n];
                AppendArrowMarker(vertices,
                                  indices,
                                  stroke.points[i],
                                  VecSub(next, prev),
                                  stroke.width,
                                  stroke.r,
                                  stroke.g,
                                  stroke.b,
                                  stroke.a);
            }
        } else {
            for (size_t i = 1; i + 1 < n; ++i) {
                AppendArrowMarker(vertices,
                                  indices,
                                  stroke.points[i],
                                  VecSub(stroke.points[i + 1], stroke.points[i - 1]),
                                  stroke.width,
                                  stroke.r,
                                  stroke.g,
                                  stroke.b,
                                  stroke.a);
            }
        }
    }
}

class MeshPanel final : public wxPanel {
public:
    explicit MeshPanel(wxWindow* parent);
    ~MeshPanel() override;

private:
    bool Initialize();
    void Cleanup();

    void BuildMesh();
    bool BuildMeshFromPath(const SkPath& path, std::string* error = nullptr);
    bool BuildMeshFromSvgShapes(const std::vector<skia_port::SvgFillShape>& fillShapes,
                                const std::vector<skia_port::SvgStrokePath>& strokePaths,
                                std::string* error = nullptr);
    bool CaptureTessPlans(const std::vector<skia_port::SvgFillShape>& fillShapes,
                          const std::vector<skia_port::SvgStrokePath>& strokePaths,
                          const skia_port::PatchPrepareOptions& prepareOptions,
                          std::string* error = nullptr);
    bool UploadTessPlans(std::string* error);
    void DestroyTessPlans();
    skia_port::VulkanUploadContext MakeUploadContext() const;
    void RebuildMeshGpuResources();
    bool RebuildSceneForViewport(std::string* error = nullptr);

public:
    bool LoadSvgFile(const std::string& svgPath);

private:

    void CreateInstance();
    void CreateSurface();
    QueueFamilyIndices FindQueueFamilies(VkPhysicalDevice dev);
    SwapchainSupport QuerySwapchainSupport(VkPhysicalDevice dev);
    bool DeviceSuitable(VkPhysicalDevice dev);
    void PickPhysicalDevice();
    void CreateDevice();

    VkSurfaceFormatKHR ChooseSurfaceFormat(const std::vector<VkSurfaceFormatKHR>& formats);
    VkPresentModeKHR ChoosePresentMode(const std::vector<VkPresentModeKHR>& modes);
    VkExtent2D ChooseExtent(const VkSurfaceCapabilitiesKHR& caps);

    void CreateSwapchain();
    void CreateImageViews();
    void CreateRenderPass();
    void CreatePipelineLayout();
    VkShaderModule CreateShaderModule(const uint32_t* data, size_t sizeBytes);
    VkPipeline CreatePipeline(VkPrimitiveTopology topology, float lineWidth);
    VkPipeline CreatePatchPipeline();
    void CreatePipelines();
    void CreateFramebuffers();

    void CreateCommandPool();
    void CreateCommandBuffers();
    void RecordCommandBuffer(VkCommandBuffer cmd, uint32_t imageIndex);
    void CreateSyncObjects();

    uint32_t FindMemoryType(uint32_t typeBits, VkMemoryPropertyFlags props);
    VkFormat FindSupportedFormat(const std::vector<VkFormat>& candidates, VkImageTiling tiling, VkFormatFeatureFlags features);
    VkFormat FindDepthFormat();
    void CreateImage(uint32_t width, uint32_t height, VkSampleCountFlagBits numSamples, VkFormat format, VkImageTiling tiling, VkImageUsageFlags usage, VkMemoryPropertyFlags properties, VkImage& image, VkDeviceMemory& imageMemory);
    VkImageView CreateImageView(VkImage image, VkFormat format, VkImageAspectFlags aspectFlags);
    void CreateBuffer(VkDeviceSize size,
                      VkBufferUsageFlags usage,
                      VkMemoryPropertyFlags props,
                      VkBuffer& outBuffer,
                      VkDeviceMemory& outMemory);
    void UploadBuffer(VkDeviceMemory memory, const void* src, size_t size);
    void CreateMeshBuffers();
    void DestroyBuffer(VkBuffer& b, VkDeviceMemory& m);

    void DestroySwapchainObjects();
    void CreateSwapchainObjects();
    void RecreateSwapchain();
    void DrawFrame();

    void OnPaint(wxPaintEvent&);
    void OnSize(wxSizeEvent& evt);
    void OnEraseBackground(wxEraseEvent&);
    void OnTimer(wxTimerEvent&);

private:
    bool m_initialized = false;
    bool m_framebufferResized = false;

    wxTimer m_timer;

    VkInstance m_instance = VK_NULL_HANDLE;
    VkSurfaceKHR m_surface = VK_NULL_HANDLE;
    VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
    VkDevice m_device = VK_NULL_HANDLE;
    QueueFamilyIndices m_queueFamilies;
    VkQueue m_graphicsQueue = VK_NULL_HANDLE;
    VkQueue m_presentQueue = VK_NULL_HANDLE;

    VkSwapchainKHR m_swapchain = VK_NULL_HANDLE;
    VkFormat m_swapchainFormat = VK_FORMAT_UNDEFINED;
    VkExtent2D m_swapchainExtent{};
    std::vector<VkImage> m_swapchainImages;
    std::vector<VkImageView> m_swapchainImageViews;

    VkRenderPass m_renderPass = VK_NULL_HANDLE;
    VkPipelineLayout m_pipelineLayout = VK_NULL_HANDLE;
    VkPipeline m_pipelineTriangles = VK_NULL_HANDLE;
    VkPipeline m_pipelineLines = VK_NULL_HANDLE;
    std::vector<VkFramebuffer> m_framebuffers;

    VkImage m_msaaColorImage = VK_NULL_HANDLE;
    VkDeviceMemory m_msaaColorMemory = VK_NULL_HANDLE;
    VkImageView m_msaaColorImageView = VK_NULL_HANDLE;

    VkImage m_depthStencilImage = VK_NULL_HANDLE;
    VkDeviceMemory m_depthStencilMemory = VK_NULL_HANDLE;
    VkImageView m_depthStencilImageView = VK_NULL_HANDLE;

    VkSampleCountFlagBits m_msaaSamples = VK_SAMPLE_COUNT_4_BIT;

    std::unique_ptr<skia_port::SkiaVkTessPlanExecutor> m_planExecutor;

    VkCommandPool m_commandPool = VK_NULL_HANDLE;
    std::vector<VkCommandBuffer> m_commandBuffers;

    VkSemaphore m_imageAvailable = VK_NULL_HANDLE;
    VkSemaphore m_renderFinished = VK_NULL_HANDLE;
    VkFence m_inFlightFence = VK_NULL_HANDLE;

    std::vector<Vertex> m_vertices;
    std::vector<uint32_t> m_indices;
    std::vector<uint32_t> m_edgeIndices;
    std::vector<PatchInstance> m_patchInstances;
    std::vector<PatchDrawBatch> m_patchBatches;
    std::vector<skia_port::TessCapturePlan> m_tessPlans;
    std::vector<skia_port::VkTessShapeGpu> m_tessPlanGpu;

    std::vector<skia_port::SvgFillShape> m_cachedFillShapes;
    std::vector<skia_port::SvgStrokePath> m_cachedStrokePaths;
    bool m_hasCachedSvg = false;

    VkBuffer m_vertexBuffer = VK_NULL_HANDLE;
    VkDeviceMemory m_vertexMemory = VK_NULL_HANDLE;
    VkBuffer m_indexBuffer = VK_NULL_HANDLE;
    VkDeviceMemory m_indexMemory = VK_NULL_HANDLE;
    VkBuffer m_edgeIndexBuffer = VK_NULL_HANDLE;
    VkDeviceMemory m_edgeIndexMemory = VK_NULL_HANDLE;
    VkBuffer m_patchBuffer = VK_NULL_HANDLE;
    VkDeviceMemory m_patchMemory = VK_NULL_HANDLE;

    VkPipeline m_pipelinePatches = VK_NULL_HANDLE;
};

MeshPanel::MeshPanel(wxWindow* parent)
    : wxPanel(parent, wxID_ANY) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_PAINT, &MeshPanel::OnPaint, this);
    Bind(wxEVT_SIZE, &MeshPanel::OnSize, this);
    Bind(wxEVT_ERASE_BACKGROUND, &MeshPanel::OnEraseBackground, this);
    Bind(wxEVT_TIMER, &MeshPanel::OnTimer, this);

    m_timer.SetOwner(this);
    m_timer.Start(16);

    CallAfter([this]() {
        if (!Initialize()) {
            wxLogError("PathMeshCopiedSkiaDemo Vulkan initialize failed.");
        }
    });
}

MeshPanel::~MeshPanel() {
    Cleanup();
}

bool MeshPanel::Initialize() {
    if (m_initialized) {
        return true;
    }
    if (!GetHandle()) {
        return false;
    }

    try {
        CreateInstance();
        CreateSurface();
        PickPhysicalDevice();
        CreateDevice();
        CreateCommandPool();
        BuildMesh();
        CreateMeshBuffers();
        CreateSwapchainObjects();
        CreateSyncObjects();
        m_initialized = true;
        return true;
    } catch (const std::exception& e) {
        wxLogError("Initialize exception: %s", e.what());
        Cleanup();
        return false;
    }
}

void MeshPanel::Cleanup() {
    if (m_device != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(m_device);
    }

    if (m_planExecutor) {
        m_planExecutor->cleanup();
        m_planExecutor.reset();
    }

    DestroyTessPlans();
    DestroySwapchainObjects();
    DestroyBuffer(m_edgeIndexBuffer, m_edgeIndexMemory);
    DestroyBuffer(m_indexBuffer, m_indexMemory);
    DestroyBuffer(m_vertexBuffer, m_vertexMemory);
    DestroyBuffer(m_patchBuffer, m_patchMemory);

    if (m_commandPool != VK_NULL_HANDLE) {
        vkDestroyCommandPool(m_device, m_commandPool, nullptr);
        m_commandPool = VK_NULL_HANDLE;
    }

    if (m_imageAvailable != VK_NULL_HANDLE) {
        vkDestroySemaphore(m_device, m_imageAvailable, nullptr);
        m_imageAvailable = VK_NULL_HANDLE;
    }
    if (m_renderFinished != VK_NULL_HANDLE) {
        vkDestroySemaphore(m_device, m_renderFinished, nullptr);
        m_renderFinished = VK_NULL_HANDLE;
    }
    if (m_inFlightFence != VK_NULL_HANDLE) {
        vkDestroyFence(m_device, m_inFlightFence, nullptr);
        m_inFlightFence = VK_NULL_HANDLE;
    }

    if (m_device != VK_NULL_HANDLE) {
        vkDestroyDevice(m_device, nullptr);
        m_device = VK_NULL_HANDLE;
    }

    if (m_surface != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(m_instance, m_surface, nullptr);
        m_surface = VK_NULL_HANDLE;
    }

    if (m_instance != VK_NULL_HANDLE) {
        vkDestroyInstance(m_instance, nullptr);
        m_instance = VK_NULL_HANDLE;
    }

    m_initialized = false;
}

void MeshPanel::BuildMesh() {
    m_hasCachedSvg = false;
    m_cachedFillShapes.clear();
    m_cachedStrokePaths.clear();

    skia_port::Path path;
    path.setFillRule(skia_port::FillRule::kWinding);

    // Builtin fallback path so app still renders before loading external SVG.
    float scale = 0.3f;
    float offsetX = 100;
    float offsetY = 420;

    path.moveTo(offsetX + 100 * scale, offsetY + 30 * scale);
    path.cubicTo(offsetX + 100 * scale,
                    offsetY + 23 * scale,
                    offsetX + 94 * scale,
                    offsetY + 17 * scale,
                    offsetX + 87 * scale,
                    offsetY + 17 * scale);
    path.cubicTo(offsetX + 80 * scale,
                    offsetY + 17 * scale,
                    offsetX + 74 * scale,
                    offsetY + 23 * scale,
                    offsetX + 74 * scale,
                    offsetY + 30 * scale);
    path.cubicTo(offsetX + 74 * scale,
                    offsetY + 37 * scale,
                    offsetX + 80 * scale,
                    offsetY + 43 * scale,
                    offsetX + 87 * scale,
                    offsetY + 43 * scale);
    path.lineTo(offsetX + 100 * scale, offsetY + 56 * scale);
    path.lineTo(offsetX + 113 * scale, offsetY + 43 * scale);
    path.cubicTo(offsetX + 120 * scale,
                    offsetY + 43 * scale,
                    offsetX + 126 * scale,
                    offsetY + 37 * scale,
                    offsetX + 126 * scale,
                    offsetY + 30 * scale);
    path.cubicTo(offsetX + 126 * scale,
                    offsetY + 23 * scale,
                    offsetX + 120 * scale,
                    offsetY + 17 * scale,
                    offsetX + 113 * scale,
                    offsetY + 17 * scale);
    path.cubicTo(offsetX + 106 * scale,
                    offsetY + 17 * scale,
                    offsetX + 100 * scale,
                    offsetY + 23 * scale,
                    offsetX + 100 * scale,
                    offsetY + 30 * scale);
    path.close();

    std::string err;
    if (!BuildMeshFromPath(skia_port::ToSkPath(path), &err)) {
        throw std::runtime_error("BuildPathMeshCopiedSkia failed: " + err);
    }
}

bool MeshPanel::BuildMeshFromPath(const SkPath& path, std::string* error) {
    m_patchInstances.clear();
    m_patchBatches.clear();
    DestroyTessPlans();
    m_vertices.clear();
    m_indices.clear();
    m_edgeIndices.clear();

    SkRect bounds = path.computeTightBounds();
    if (bounds.isEmpty()) {
        bounds = path.getBounds();
    }
    if (bounds.isEmpty()) {
        if (error) *error = "path is empty";
        return false;
    }

    const float minX = bounds.left();
    const float minY = bounds.top();
    const float maxX = bounds.right();
    const float maxY = bounds.bottom();
    const float width = (maxX - minX) > 1e-6f ? (maxX - minX) : 1.0f;
    const float height = (maxY - minY) > 1e-6f ? (maxY - minY) : 1.0f;
    const float scale1 = 1.6f / ((width > height) ? width : height);
    const float cx = (minX + maxX) * 0.5f;
    const float cy = (minY + maxY) * 0.5f;
    const float aspectScaleX = GetAspectScaleX(this);

    const float sxNdc = scale1 * aspectScaleX;
    const float syNdc = scale1;
    const float txNdc = -cx * sxNdc;
    const float tyNdc = -cy * syNdc;
    
    const float viewportWidth = static_cast<float>(m_swapchainExtent.width > 0 ? m_swapchainExtent.width : 1);
    const float viewportHeight = static_cast<float>(m_swapchainExtent.height > 0 ? m_swapchainExtent.height : 1);
    const float sxDev = sxNdc * (0.5f * viewportWidth);
    const float syDev = syNdc * (0.5f * viewportHeight);
    const float txDev = (txNdc + 1.0f) * (0.5f * viewportWidth);
    const float tyDev = (tyNdc + 1.0f) * (0.5f * viewportHeight);

    skia_port::PatchPrepareOptions prepareOptions;
    auto set_matrix = [&](skia_port::Mat3* out, float sx, float sy, float tx, float ty) {
        if (!out) return;
        out->v[0] = sx; out->v[1] = 0.0f; out->v[2] = tx;
        out->v[3] = 0.0f; out->v[4] = sy; out->v[5] = ty;
        out->v[6] = 0.0f; out->v[7] = 0.0f; out->v[8] = 1.0f;
    };
    set_matrix(&prepareOptions.viewMatrix, sxDev, syDev, txDev, tyDev);
    set_matrix(&prepareOptions.shaderMatrix, sxDev, syDev, txDev, tyDev);
    set_matrix(&prepareOptions.pathMatrix, sxDev, syDev, txDev, tyDev);
    prepareOptions.hasClipConservativeBounds = true;
    prepareOptions.clipConservativeBounds = {0.0f, 0.0f, viewportWidth, viewportHeight};
    prepareOptions.infinitySupport = false;
    prepareOptions.preChopCurvesIfNecessary = true;

    skia_port::SvgFillShape shape;
    shape.skPath = path;
    shape.r = 0.13f; shape.g = 0.78f; shape.b = 0.32f; shape.a = 1.0f;

    std::vector<skia_port::SvgFillShape> fillShapes{shape};
    std::vector<skia_port::SvgStrokePath> strokePaths;

    if (!CaptureTessPlans(fillShapes, strokePaths, prepareOptions, error)) {
        return false;
    }
    if (!UploadTessPlans(error)) {
        return false;
    }

    wxLogDebug("Mesh generated via modern tessellation plans");
    return true;
}

bool MeshPanel::BuildMeshFromSvgShapes(const std::vector<skia_port::SvgFillShape>& fillShapes,
                                       const std::vector<skia_port::SvgStrokePath>& strokePaths,
                                       std::string* error) {
    m_patchInstances.clear();
    m_patchBatches.clear();
    DestroyTessPlans();
    m_vertices.clear();
    m_indices.clear();
    m_edgeIndices.clear();

    if (fillShapes.empty() && strokePaths.empty()) {
        if (error) {
            *error = "no SVG fill or stroke shapes";
        }
        return false;
    }

    if (!kEnableDebugMeshOverlay) {
        float minX = 0.0f;
        float minY = 0.0f;
        float maxX = 0.0f;
        float maxY = 0.0f;
        if (!ComputeSvgSourceBounds(fillShapes, strokePaths, &minX, &minY, &maxX, &maxY)) {
            if (error) {
                *error = "SVG produced no bounded geometry";
            }
            return false;
        }

        const float width = (maxX - minX) > 1e-6f ? (maxX - minX) : 1.0f;
        const float height = (maxY - minY) > 1e-6f ? (maxY - minY) : 1.0f;
        const float scale1 = 1.6f / ((width > height) ? width : height);
        const float cx = (minX + maxX) * 0.5f;
        const float cy = (minY + maxY) * 0.5f;
        const float aspectScaleX = GetAspectScaleX(this);

        const float sxNdc = scale1 * aspectScaleX;
        const float syNdc = scale1;
        const float txNdc = -cx * sxNdc;
        const float tyNdc = -cy * syNdc;
        const float viewportWidth =
            static_cast<float>(m_swapchainExtent.width > 0 ? m_swapchainExtent.width : 1);
        const float viewportHeight =
            static_cast<float>(m_swapchainExtent.height > 0 ? m_swapchainExtent.height : 1);
        const float sxDev = sxNdc * (0.5f * viewportWidth);
        const float syDev = syNdc * (0.5f * viewportHeight);
        const float txDev = (txNdc + 1.0f) * (0.5f * viewportWidth);
        const float tyDev = (tyNdc + 1.0f) * (0.5f * viewportHeight);

        skia_port::PatchPrepareOptions prepareOptions;
        auto set_matrix = [&](skia_port::Mat3* out, float sx, float sy, float tx, float ty) {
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
        };
        set_matrix(&prepareOptions.viewMatrix, sxDev, syDev, txDev, tyDev);
        set_matrix(&prepareOptions.shaderMatrix, sxDev, syDev, txDev, tyDev);
        set_matrix(&prepareOptions.pathMatrix, sxDev, syDev, txDev, tyDev);
        prepareOptions.hasClipConservativeBounds = true;
        prepareOptions.clipConservativeBounds = {0.0f, 0.0f, viewportWidth, viewportHeight};
        prepareOptions.infinitySupport = false;
        prepareOptions.preChopCurvesIfNecessary = true;

        if (!CaptureTessPlans(fillShapes, strokePaths, prepareOptions, error)) {
            return false;
        }
        if (!UploadTessPlans(error)) {
            return false;
        }

        wxLogDebug("Scene generated from tessellation plans only: fills=%zu strokePaths=%zu tessPlans=%zu tessPlanGpu=%zu",
                   fillShapes.size(),
                   strokePaths.size(),
                   m_tessPlans.size(),
                   m_tessPlanGpu.size());
        return true;
    }

    skia_port::MeshBuildOptions options;
    options.flattenTolerance = 0.08f;

    std::vector<FillContour> fillContours;

    std::string err;
    for (const auto& shape : fillShapes) {

        std::vector<StrokeSubpath> contours;
        ExtractPathContours(shape.path, options.flattenTolerance, &contours);
        for (auto& contour : contours) {
            if (contour.points.size() < 2) {
                continue;
            }
            fillContours.push_back(FillContour{
                std::move(contour.points),
                contour.closed,
                shape.r,
                shape.g,
                shape.b,
                shape.a,
            });
        }
    }

    if (fillContours.empty() && strokePaths.empty()) {
        if (error) {
            *error = "SVG produced no mesh geometry";
        }
        return false;
    }

    std::vector<Vertex> rawStrokeVertices;
    std::vector<uint32_t> rawStrokeIndices;


    auto build_stroke_geometry = [&](float aaRadius) {
        rawStrokeVertices.clear();
        rawStrokeIndices.clear();
        for (const auto& stroke : strokePaths) {
            const std::vector<StrokeSubpath> subpaths = BuildDashedSubpaths(stroke);
            for (const auto& sub : subpaths) {
                AppendStrokeSubpathMesh(sub, stroke, aaRadius, &rawStrokeVertices, &rawStrokeIndices);
            }
            AppendStrokeMarkers(stroke, &rawStrokeVertices, &rawStrokeIndices);
        }
    };
    build_stroke_geometry(0.0f);

    if ((fillContours.empty()) &&
        (rawStrokeVertices.empty() || rawStrokeIndices.empty())) {
        if (error) {
            *error = "SVG produced no rasterizable triangles";
        }
        return false;
    }

    float minX = std::numeric_limits<float>::max();
    float minY = std::numeric_limits<float>::max();
    float maxX = -std::numeric_limits<float>::max();
    float maxY = -std::numeric_limits<float>::max();
    auto compute_bounds = [&]() -> bool {
        bool has = false;
        minX = std::numeric_limits<float>::max();
        minY = std::numeric_limits<float>::max();
        maxX = -std::numeric_limits<float>::max();
        maxY = -std::numeric_limits<float>::max();
        for (const auto& contour : fillContours) {
            for (const auto& v : contour.points) {
                if (v.x < minX) minX = v.x;
                if (v.y < minY) minY = v.y;
                if (v.x > maxX) maxX = v.x;
                if (v.y > maxY) maxY = v.y;
                has = true;
            }
        }
        for (const auto& v : rawStrokeVertices) {
            if (v.x < minX) minX = v.x;
            if (v.y < minY) minY = v.y;
            if (v.x > maxX) maxX = v.x;
            if (v.y > maxY) maxY = v.y;
            has = true;
        }
        return has;
    };
    if (!compute_bounds()) {
        if (error) {
            *error = "SVG produced no bounded geometry";
        }
        return false;
    }

    auto compute_scale = [&]() -> float {
        const float width = (maxX - minX) > 1e-6f ? (maxX - minX) : 1.0f;
        const float height = (maxY - minY) > 1e-6f ? (maxY - minY) : 1.0f;
        return 1.6f / ((width > height) ? width : height);
    };

    float scale1 = compute_scale();
    if (kEnableCoverageAA) {
        const float shForAA = static_cast<float>(m_swapchainExtent.height > 0 ? m_swapchainExtent.height : 1);
        if (scale1 > 1e-6f && shForAA > 0.0f) {
            const float worldPerPixel = 2.0f / (scale1 * shForAA);
            const float aaRadius = kCoverageAARadiusPx * worldPerPixel;
            if (aaRadius > 1e-6f) {
                if (!strokePaths.empty()) {
                    build_stroke_geometry(aaRadius);
                }
                if (!compute_bounds()) {
                    if (error) {
                        *error = "AA geometry build produced no bounded geometry";
                    }
                    return false;
                }
                scale1 = compute_scale();
            }
        }
    }

    const float cx = (minX + maxX) * 0.5f;
    const float cy = (minY + maxY) * 0.5f;
    const float aspectScaleX = GetAspectScaleX(this);

    auto transform_to_ndc = [&](const Vertex& in) -> Vertex {
        Vertex out = in;
        out.x = (in.x - cx) * scale1 * aspectScaleX;
        out.y = (in.y - cy) * scale1;
        return out;
    };

    const float sxNdc = scale1 * aspectScaleX;
    const float syNdc = scale1;
    const float txNdc = -cx * sxNdc;
    const float tyNdc = -cy * syNdc;
    const float viewportWidth =
        static_cast<float>(m_swapchainExtent.width > 0 ? m_swapchainExtent.width : 1);
    const float viewportHeight =
        static_cast<float>(m_swapchainExtent.height > 0 ? m_swapchainExtent.height : 1);
    const float sxDev = sxNdc * (0.5f * viewportWidth);
    const float syDev = syNdc * (0.5f * viewportHeight);
    const float txDev = (txNdc + 1.0f) * (0.5f * viewportWidth);
    const float tyDev = (tyNdc + 1.0f) * (0.5f * viewportHeight);

    skia_port::PatchPrepareOptions prepareOptions;
    auto set_matrix = [&](skia_port::Mat3* out, float sx, float sy, float tx, float ty) {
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
    };
    // Match Skia flow: estimation matrices are in device pixels, while written control points
    // stay in clip/NDC space for our Vulkan shaders.
    set_matrix(&prepareOptions.viewMatrix, sxDev, syDev, txDev, tyDev);
    set_matrix(&prepareOptions.shaderMatrix, sxDev, syDev, txDev, tyDev);
    set_matrix(&prepareOptions.pathMatrix, sxDev, syDev, txDev, tyDev);
    prepareOptions.hasClipConservativeBounds = true;
    prepareOptions.clipConservativeBounds = {0.0f, 0.0f, viewportWidth, viewportHeight};
    prepareOptions.infinitySupport = false;
    prepareOptions.preChopCurvesIfNecessary = true;

    if (!CaptureTessPlans(fillShapes, strokePaths, prepareOptions, error)) {
        return false;
    }
    if (!UploadTessPlans(error)) {
        return false;
    }

    m_vertices.reserve(rawStrokeVertices.size());
    m_indices.reserve(rawStrokeIndices.size());

    const uint32_t strokeBase = static_cast<uint32_t>(m_vertices.size());
    const float sw = static_cast<float>(m_swapchainExtent.width > 0 ? m_swapchainExtent.width : 1);
    const float sh = static_cast<float>(m_swapchainExtent.height > 0 ? m_swapchainExtent.height : 1);
    for (const auto& v : rawStrokeVertices) {
        Vertex out = transform_to_ndc(v);
        if (kSnapStrokeVerticesToPixelCenter) {
            float px = (out.x * 0.5f + 0.5f) * sw;
            float py = (out.y * 0.5f + 0.5f) * sh;
            px = std::round(px - 0.5f) + 0.5f;
            py = std::round(py - 0.5f) + 0.5f;
            out.x = (px / sw - 0.5f) * 2.0f;
            out.y = (py / sh - 0.5f) * 2.0f;
        }
        m_vertices.push_back(out);
    }
    for (uint32_t idx : rawStrokeIndices) {
        m_indices.push_back(strokeBase + idx);
    }

    m_edgeIndices.clear();
    if (kDrawTriangulationEdges) {
        m_edgeIndices.reserve((m_indices.size() / 3) * 6);
        for (size_t i = 0; i + 2 < m_indices.size(); i += 3) {
            const uint32_t a = m_indices[i + 0];
            const uint32_t b = m_indices[i + 1];
            const uint32_t c = m_indices[i + 2];
            m_edgeIndices.push_back(a);
            m_edgeIndices.push_back(b);
            m_edgeIndices.push_back(b);
            m_edgeIndices.push_back(c);
            m_edgeIndices.push_back(c);
            m_edgeIndices.push_back(a);
        }
    }

    wxLogDebug("Mesh generated from SVG debug overlay: fills=%zu strokePaths=%zu vertices=%zu triangles=%zu patchInstances=%zu patchBatches=%zu tessPlans=%zu tessPlanGpu=%zu",
                 fillShapes.size(),
                 strokePaths.size(),
                 m_vertices.size(),
                 m_indices.size() / 3,
                 m_patchInstances.size(),
                 m_patchBatches.size(),
                 m_tessPlans.size(),
                 m_tessPlanGpu.size());
    return true;
}

bool MeshPanel::CaptureTessPlans(const std::vector<skia_port::SvgFillShape>& fillShapes,
                                 const std::vector<skia_port::SvgStrokePath>& strokePaths,
                                 const skia_port::PatchPrepareOptions& prepareOptions,
                                 std::string* error) {
    m_tessPlans.clear();

    const skia_port::AAMode aaType =
            (m_msaaSamples != VK_SAMPLE_COUNT_1_BIT) ? skia_port::AAMode::kMSAA
                                                     : skia_port::AAMode::kNone;

    int captured = 0;
    int shapeIdx = 0;
    auto capture_shape = [&](const SkPath& path,
                             const float color[4],
                             const skia_port::PathDrawOptions& drawOpts) {
        skia_port::TessCapturePlan plan;
          std::string localError;
          if (!skia_port::CapturePathDrawPlanOriginalSkia(path, drawOpts, &plan, &localError)) {
              m_tessPlans.clear();
              if (error) {
                  *error = "CapturePathDrawPlanOriginalSkia failed: " + localError;
            }
            return false;
        }

          plan.color[0] = color[0];
          plan.color[1] = color[1];
          plan.color[2] = color[2];
        plan.color[3] = color[3];
        m_tessPlans.push_back(std::move(plan));
        ++captured;
        ++shapeIdx;
        return true;
    };

    for (const auto& shape : fillShapes) {
        skia_port::PathDrawOptions drawOpts;
        drawOpts.isStroke = false;
        drawOpts.aaType = aaType;
        drawOpts.patchOptions = prepareOptions;
        float color[4] = {shape.r, shape.g, shape.b, shape.a};
        if (!capture_shape(shape.skPath, color, drawOpts)) return false;
    }

    for (const auto& stroke : strokePaths) {
        skia_port::PathDrawOptions drawOpts;
        drawOpts.isStroke = true;
        drawOpts.aaType = aaType;
        
        skia_port::StrokeOptions so;
        so.width = stroke.width;
        so.miterLimit = stroke.miterLimit;
        
        // rudimentary translation of caps/joins for demo
        switch(stroke.lineCap) {
            case skia_port::SvgLineCap::kRound: so.cap = skia_port::StrokeCap::kRound; break;
            case skia_port::SvgLineCap::kSquare: so.cap = skia_port::StrokeCap::kSquare; break;
            default: so.cap = skia_port::StrokeCap::kButt; break;
        }
        
        switch(stroke.lineJoin) {
            case skia_port::SvgLineJoin::kRound: so.join = skia_port::StrokeJoin::kRound; break;
            case skia_port::SvgLineJoin::kBevel: so.join = skia_port::StrokeJoin::kBevel; break;
            default: so.join = skia_port::StrokeJoin::kMiter; break;
        }

        drawOpts.strokeOptions = so;
        drawOpts.patchOptions = prepareOptions;
        float color[4] = {stroke.r, stroke.g, stroke.b, stroke.a};
        if (!capture_shape(stroke.skPath, color, drawOpts)) return false;
    }

    wxLogMessage("Tess plans captured: ok=%d", captured);
    return true;
}

bool MeshPanel::UploadTessPlans(std::string* error) {
    const skia_port::VulkanUploadContext ctx = MakeUploadContext();

    for (auto& gpuShape : m_tessPlanGpu) {
        skia_port::DestroyTessCapturePlanGpu(ctx, &gpuShape);
    }
    m_tessPlanGpu.clear();
    m_tessPlanGpu.reserve(m_tessPlans.size());

    int uploadedCount = 0;
    int failedCount = 0;
    for (const auto& plan : m_tessPlans) {
        skia_port::VkTessShapeGpu gpuShape;
        std::string localError;
        if (!skia_port::UploadTessCapturePlanToGpu(ctx, plan, &gpuShape, &localError)) {
            for (auto& uploaded : m_tessPlanGpu) {
                skia_port::DestroyTessCapturePlanGpu(ctx, &uploaded);
            }
            m_tessPlanGpu.clear();
            if (error) {
                *error = "UploadTessCapturePlanToGpu failed: " + localError;
            }
            return false;
        }
        m_tessPlanGpu.push_back(std::move(gpuShape));
    }

    if (m_planExecutor && !m_tessPlanGpu.empty() && m_pipelineLayout != VK_NULL_HANDLE) {
        VkShaderModule patchVert = CreateShaderModule(kPatchVertSpv, kPatchVertSpvSize);
        VkShaderModule patchFanVert = CreateShaderModule(kPatchFanVertSpv, kPatchFanVertSpvSize);
        VkShaderModule patchTesc = CreateShaderModule(kPatchTescSpv, kPatchTescSpvSize);
        VkShaderModule patchTese = CreateShaderModule(kPatchTeseSpv, kPatchTeseSpvSize);
        VkShaderModule patchFrag = CreateShaderModule(kPatchFragSpv, kPatchFragSpvSize);
        VkShaderModule strokeVert = CreateShaderModule(kStrokeVertSpv, kStrokeVertSpvSize);
        VkShaderModule strokeFrag = CreateShaderModule(kStrokeFragSpv, kStrokeFragSpvSize);
        VkShaderModule bboxVert = CreateShaderModule(kBBoxVertSpv, kBBoxVertSpvSize);
        VkShaderModule hullVert = CreateShaderModule(kHullVertSpv, kHullVertSpvSize);
        VkShaderModule tessFillVert = CreateShaderModule(kTessFillVertSpv, kTessFillVertSpvSize);
        VkShaderModule tessFillFrag = CreateShaderModule(kTessFillFragSpv, kTessFillFragSpvSize);
        skia_port::ExecutorShaderModules shaderModules{};
        shaderModules.patchVert = patchVert;
        shaderModules.patchFanVert = patchFanVert;
        shaderModules.patchTesc = patchTesc;
        shaderModules.patchTese = patchTese;
        shaderModules.patchFrag = patchFrag;
        shaderModules.strokeVert = strokeVert;
        shaderModules.strokeFrag = strokeFrag;
        shaderModules.bboxVert = bboxVert;
        shaderModules.hullVert = hullVert;
        shaderModules.tessFillVert = tessFillVert;
        shaderModules.tessFillFrag = tessFillFrag;
        
        const bool pipelinesReady = m_planExecutor->preparePipelines(m_tessPlanGpu,
                                                                     m_pipelineLayout,
                                                                     shaderModules);
        
        vkDestroyShaderModule(m_device, patchVert, nullptr);
        vkDestroyShaderModule(m_device, patchFanVert, nullptr);
        vkDestroyShaderModule(m_device, patchTesc, nullptr);
        vkDestroyShaderModule(m_device, patchTese, nullptr);
        vkDestroyShaderModule(m_device, patchFrag, nullptr);
        vkDestroyShaderModule(m_device, strokeVert, nullptr);
        vkDestroyShaderModule(m_device, strokeFrag, nullptr);
          vkDestroyShaderModule(m_device, bboxVert, nullptr);
          vkDestroyShaderModule(m_device, hullVert, nullptr);
          vkDestroyShaderModule(m_device, tessFillVert, nullptr);
          vkDestroyShaderModule(m_device, tessFillFrag, nullptr);
          if (!pipelinesReady) {
              if (error) {
                  *error = "preparePipelines failed";
              }
              return false;
          }
    }

    wxLogMessage("Tess plans uploaded: gpuShapes=%zu", m_tessPlanGpu.size());
    return true;
}

void MeshPanel::DestroyTessPlans() {
    const skia_port::VulkanUploadContext ctx = MakeUploadContext();
    for (auto& gpuShape : m_tessPlanGpu) {
        skia_port::DestroyTessCapturePlanGpu(ctx, &gpuShape);
    }
    m_tessPlanGpu.clear();
    m_tessPlans.clear();
}

skia_port::VulkanUploadContext MeshPanel::MakeUploadContext() const {
    skia_port::VulkanUploadContext ctx;
    ctx.instance = m_instance;
    ctx.physicalDevice = m_physicalDevice;
    ctx.device = m_device;
    ctx.queue = m_graphicsQueue;
    ctx.commandPool = m_commandPool;
    return ctx;
}

void MeshPanel::RebuildMeshGpuResources() {
    if (!m_initialized || m_device == VK_NULL_HANDLE) {
        return;
    }

    vkDeviceWaitIdle(m_device);

    DestroyBuffer(m_edgeIndexBuffer, m_edgeIndexMemory);
    DestroyBuffer(m_indexBuffer, m_indexMemory);
    DestroyBuffer(m_vertexBuffer, m_vertexMemory);
    DestroyBuffer(m_patchBuffer, m_patchMemory);
    CreateMeshBuffers();

    if (!m_commandBuffers.empty()) {
        vkFreeCommandBuffers(
            m_device, m_commandPool, static_cast<uint32_t>(m_commandBuffers.size()), m_commandBuffers.data());
        m_commandBuffers.clear();
    }
    CreateCommandBuffers();
}

bool MeshPanel::LoadSvgFile(const std::string& svgPath) {
    std::vector<skia_port::SvgFillShape> fillShapes;
    std::vector<skia_port::SvgStrokePath> strokePaths;
    std::string err;
    if (!skia_port::LoadSvgFileToFillShapes(svgPath, &fillShapes, &err)) {
        wxLogError("LoadSvgFileToFillShapes failed: %s", err.c_str());
    }

    if (!skia_port::LoadSvgFileToStrokePaths(svgPath, &strokePaths, &err)) {
        wxLogError("LoadSvgFileToStrokePaths failed: %s", err.c_str());
        return false;
    }
    AppendAATestDiagonalRays(fillShapes, &strokePaths);

    m_cachedFillShapes = fillShapes;
    m_cachedStrokePaths = strokePaths;
    m_hasCachedSvg = true;

    if (!BuildMeshFromSvgShapes(m_cachedFillShapes, m_cachedStrokePaths, &err)) {
        wxLogError("BuildMeshFromSvgShapes failed: %s", err.c_str());
        return false;
    }

    try {
        RebuildMeshGpuResources();
    } catch (const std::exception& e) {
        wxLogError("Rebuild mesh GPU resources failed: %s", e.what());
        return false;
    }

    wxLogMessage("Loaded SVG: %s", svgPath.c_str());
    Refresh(false);
    return true;
}

void MeshPanel::CreateInstance() {
    const std::array<const char*, 2> exts = {
        VK_KHR_SURFACE_EXTENSION_NAME,
        VK_KHR_WIN32_SURFACE_EXTENSION_NAME,
    };

    VkApplicationInfo appInfo{};
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName = "PathMeshCopiedSkiaDemo";
    appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.pEngineName = "None";
    appInfo.engineVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.apiVersion = VK_API_VERSION_1_1;

    VkInstanceCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ci.pApplicationInfo = &appInfo;
    ci.enabledExtensionCount = static_cast<uint32_t>(exts.size());
    ci.ppEnabledExtensionNames = exts.data();

    if (vkCreateInstance(&ci, nullptr, &m_instance) != VK_SUCCESS) {
        throw std::runtime_error("vkCreateInstance failed");
    }
}

void MeshPanel::CreateSurface() {
#ifdef _WIN32
    VkWin32SurfaceCreateInfoKHR ci{};
    ci.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
    ci.hinstance = GetModuleHandle(nullptr);
    ci.hwnd = static_cast<HWND>(GetHandle());
    if (vkCreateWin32SurfaceKHR(m_instance, &ci, nullptr, &m_surface) != VK_SUCCESS) {
        throw std::runtime_error("vkCreateWin32SurfaceKHR failed");
    }
#else
    throw std::runtime_error("Win32 only");
#endif
}

QueueFamilyIndices MeshPanel::FindQueueFamilies(VkPhysicalDevice dev) {
    QueueFamilyIndices out;
    uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(dev, &count, nullptr);
    std::vector<VkQueueFamilyProperties> props(count);
    vkGetPhysicalDeviceQueueFamilyProperties(dev, &count, props.data());

    for (uint32_t i = 0; i < count; ++i) {
        if (props[i].queueCount > 0 && (props[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) {
            out.graphics = i;
        }
        VkBool32 present = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(dev, i, m_surface, &present);
        if (props[i].queueCount > 0 && present) {
            out.present = i;
        }
        if (out.complete()) {
            break;
        }
    }
    return out;
}

SwapchainSupport MeshPanel::QuerySwapchainSupport(VkPhysicalDevice dev) {
    SwapchainSupport out;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(dev, m_surface, &out.caps);

    uint32_t formatCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(dev, m_surface, &formatCount, nullptr);
    if (formatCount > 0) {
        out.formats.resize(formatCount);
        vkGetPhysicalDeviceSurfaceFormatsKHR(dev, m_surface, &formatCount, out.formats.data());
    }

    uint32_t pmCount = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(dev, m_surface, &pmCount, nullptr);
    if (pmCount > 0) {
        out.presentModes.resize(pmCount);
        vkGetPhysicalDeviceSurfacePresentModesKHR(dev, m_surface, &pmCount, out.presentModes.data());
    }

    return out;
}

bool MeshPanel::DeviceSuitable(VkPhysicalDevice dev) {
    QueueFamilyIndices q = FindQueueFamilies(dev);
    if (!q.complete()) {
        return false;
    }

    uint32_t extCount = 0;
    vkEnumerateDeviceExtensionProperties(dev, nullptr, &extCount, nullptr);
    std::vector<VkExtensionProperties> exts(extCount);
    vkEnumerateDeviceExtensionProperties(dev, nullptr, &extCount, exts.data());

    bool hasSwapchain = false;
    for (const auto& ext : exts) {
        if (std::strcmp(ext.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0) {
            hasSwapchain = true;
            break;
        }
    }
    if (!hasSwapchain) {
        return false;
    }


    const SwapchainSupport sc = QuerySwapchainSupport(dev);
    return !sc.formats.empty() && !sc.presentModes.empty();
}

void MeshPanel::PickPhysicalDevice() {
    uint32_t count = 0;
    vkEnumeratePhysicalDevices(m_instance, &count, nullptr);
    if (count == 0) {
        throw std::runtime_error("No Vulkan physical device");
    }
    std::vector<VkPhysicalDevice> devices(count);
    vkEnumeratePhysicalDevices(m_instance, &count, devices.data());

    for (VkPhysicalDevice d : devices) {
        if (DeviceSuitable(d)) {
            m_physicalDevice = d;
            break;
        }
    }

    if (m_physicalDevice == VK_NULL_HANDLE) {
        throw std::runtime_error("No suitable Vulkan device");
    }
    m_queueFamilies = FindQueueFamilies(m_physicalDevice);
}

void MeshPanel::CreateDevice() {
    const float priority = 1.0f;
    std::vector<VkDeviceQueueCreateInfo> qcis;

    const uint32_t g = m_queueFamilies.graphics.value();
    const uint32_t p = m_queueFamilies.present.value();
    if (g == p) {
        VkDeviceQueueCreateInfo q{};
        q.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        q.queueFamilyIndex = g;
        q.queueCount = 1;
        q.pQueuePriorities = &priority;
        qcis.push_back(q);
    } else {
        VkDeviceQueueCreateInfo q0{};
        q0.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        q0.queueFamilyIndex = g;
        q0.queueCount = 1;
        q0.pQueuePriorities = &priority;
        qcis.push_back(q0);

        VkDeviceQueueCreateInfo q1{};
        q1.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        q1.queueFamilyIndex = p;
        q1.queueCount = 1;
        q1.pQueuePriorities = &priority;
        qcis.push_back(q1);
    }

    const std::array<const char*, 1> exts = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkPhysicalDeviceFeatures features{};

    VkDeviceCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    ci.queueCreateInfoCount = static_cast<uint32_t>(qcis.size());
    ci.pQueueCreateInfos = qcis.data();
    ci.enabledExtensionCount = static_cast<uint32_t>(exts.size());
    ci.ppEnabledExtensionNames = exts.data();
    ci.pEnabledFeatures = &features;

    if (vkCreateDevice(m_physicalDevice, &ci, nullptr, &m_device) != VK_SUCCESS) {
        throw std::runtime_error("vkCreateDevice failed");
    }

    vkGetDeviceQueue(m_device, g, 0, &m_graphicsQueue);
    vkGetDeviceQueue(m_device, p, 0, &m_presentQueue);
}

VkSurfaceFormatKHR MeshPanel::ChooseSurfaceFormat(const std::vector<VkSurfaceFormatKHR>& formats) {
    for (const auto& f : formats) {
        if (f.format == VK_FORMAT_B8G8R8A8_UNORM && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            return f;
        }
    }
    return formats.front();
}

VkPresentModeKHR MeshPanel::ChoosePresentMode(const std::vector<VkPresentModeKHR>& modes) {
    for (VkPresentModeKHR m : modes) {
        if (m == VK_PRESENT_MODE_MAILBOX_KHR) {
            return m;
        }
    }
    return VK_PRESENT_MODE_FIFO_KHR;
}

VkExtent2D MeshPanel::ChooseExtent(const VkSurfaceCapabilitiesKHR& caps) {
    if (caps.currentExtent.width != UINT32_MAX) {
        return caps.currentExtent;
    }

    int w = 0;
    int h = 0;
    GetClientSize(&w, &h);

    VkExtent2D out{};
    out.width = static_cast<uint32_t>(w > 0 ? w : 1);
    out.height = static_cast<uint32_t>(h > 0 ? h : 1);

    if (out.width < caps.minImageExtent.width) out.width = caps.minImageExtent.width;
    if (out.width > caps.maxImageExtent.width) out.width = caps.maxImageExtent.width;
    if (out.height < caps.minImageExtent.height) out.height = caps.minImageExtent.height;
    if (out.height > caps.maxImageExtent.height) out.height = caps.maxImageExtent.height;

    return out;
}

void MeshPanel::CreateSwapchain() {
    const SwapchainSupport sc = QuerySwapchainSupport(m_physicalDevice);
    const VkSurfaceFormatKHR sf = ChooseSurfaceFormat(sc.formats);
    const VkPresentModeKHR pm = ChoosePresentMode(sc.presentModes);
    const VkExtent2D ex = ChooseExtent(sc.caps);

    uint32_t imageCount = sc.caps.minImageCount + 1;
    if (sc.caps.maxImageCount > 0 && imageCount > sc.caps.maxImageCount) {
        imageCount = sc.caps.maxImageCount;
    }

    VkSwapchainCreateInfoKHR ci{};
    ci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    ci.surface = m_surface;
    ci.minImageCount = imageCount;
    ci.imageFormat = sf.format;
    ci.imageColorSpace = sf.colorSpace;
    ci.imageExtent = ex;
    ci.imageArrayLayers = 1;
    ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;

    uint32_t fams[] = {m_queueFamilies.graphics.value(), m_queueFamilies.present.value()};
    if (m_queueFamilies.graphics != m_queueFamilies.present) {
        ci.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
        ci.queueFamilyIndexCount = 2;
        ci.pQueueFamilyIndices = fams;
    } else {
        ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    }

    ci.preTransform = sc.caps.currentTransform;
    ci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    ci.presentMode = pm;
    ci.clipped = VK_TRUE;

    if (vkCreateSwapchainKHR(m_device, &ci, nullptr, &m_swapchain) != VK_SUCCESS) {
        throw std::runtime_error("vkCreateSwapchainKHR failed");
    }

    vkGetSwapchainImagesKHR(m_device, m_swapchain, &imageCount, nullptr);
    m_swapchainImages.resize(imageCount);
    vkGetSwapchainImagesKHR(m_device, m_swapchain, &imageCount, m_swapchainImages.data());

    m_swapchainFormat = sf.format;
    m_swapchainExtent = ex;
}

void MeshPanel::CreateImageViews() {
    m_swapchainImageViews.resize(m_swapchainImages.size());

    for (size_t i = 0; i < m_swapchainImages.size(); ++i) {
        VkImageViewCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ci.image = m_swapchainImages[i];
        ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ci.format = m_swapchainFormat;
        ci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        ci.subresourceRange.baseMipLevel = 0;
        ci.subresourceRange.levelCount = 1;
        ci.subresourceRange.baseArrayLayer = 0;
        ci.subresourceRange.layerCount = 1;

        if (vkCreateImageView(m_device, &ci, nullptr, &m_swapchainImageViews[i]) != VK_SUCCESS) {
            throw std::runtime_error("vkCreateImageView failed");
        }
    }
}

void MeshPanel::CreateRenderPass() {
    VkAttachmentDescription color{};
    color.format = m_swapchainFormat;
    color.samples = m_msaaSamples;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    color.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentDescription depthStencil{};
    depthStencil.format = FindDepthFormat();
    depthStencil.samples = m_msaaSamples;
    depthStencil.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depthStencil.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depthStencil.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depthStencil.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depthStencil.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    depthStencil.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkAttachmentDescription colorResolve{};
    colorResolve.format = m_swapchainFormat;
    colorResolve.samples = VK_SAMPLE_COUNT_1_BIT;
    colorResolve.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    colorResolve.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colorResolve.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    colorResolve.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    colorResolve.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    colorResolve.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

    VkAttachmentReference cref{};
    cref.attachment = 0;
    cref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentReference dref{};
    dref.attachment = 1;
    dref.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkAttachmentReference rref{};
    rref.attachment = 2;
    rref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &cref;
    sub.pDepthStencilAttachment = &dref;
    sub.pResolveAttachments = &rref;

    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

    std::array<VkAttachmentDescription, 3> attachments = {color, depthStencil, colorResolve};

    VkRenderPassCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    ci.attachmentCount = static_cast<uint32_t>(attachments.size());
    ci.pAttachments = attachments.data();
    ci.subpassCount = 1;
    ci.pSubpasses = &sub;
    ci.dependencyCount = 1;
    ci.pDependencies = &dep;

    if (vkCreateRenderPass(m_device, &ci, nullptr, &m_renderPass) != VK_SUCCESS) {
        throw std::runtime_error("vkCreateRenderPass failed");
    }
}

void MeshPanel::CreatePipelineLayout() {
    VkPipelineLayoutCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    VkPushConstantRange range{};
    range.stageFlags = VK_SHADER_STAGE_VERTEX_BIT |
                       VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT |
                       VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT |
                       VK_SHADER_STAGE_FRAGMENT_BIT;
    range.offset = 0;
    range.size = static_cast<uint32_t>(sizeof(skia_port::TessPushConstants));
    ci.pushConstantRangeCount = 1;
    ci.pPushConstantRanges = &range;
    if (vkCreatePipelineLayout(m_device, &ci, nullptr, &m_pipelineLayout) != VK_SUCCESS) {
        throw std::runtime_error("vkCreatePipelineLayout failed");
    }
}

bool MeshPanel::RebuildSceneForViewport(std::string* error) {
    if (m_hasCachedSvg) {
        return BuildMeshFromSvgShapes(m_cachedFillShapes, m_cachedStrokePaths, error);
    }

    BuildMesh();
    return true;
}

VkShaderModule MeshPanel::CreateShaderModule(const uint32_t* data, size_t sizeBytes) {
    VkShaderModuleCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    ci.codeSize = sizeBytes;
    ci.pCode = data;

    VkShaderModule mod = VK_NULL_HANDLE;
    if (vkCreateShaderModule(m_device, &ci, nullptr, &mod) != VK_SUCCESS) {
        throw std::runtime_error("vkCreateShaderModule failed");
    }
    return mod;
}

VkPipeline MeshPanel::CreatePipeline(VkPrimitiveTopology topology, float lineWidth) {
    VkShaderModule vs = CreateShaderModule(kMeshVertSpv, kMeshVertSpvSize);
    VkShaderModule fs = CreateShaderModule(kMeshFragSpv, kMeshFragSpvSize);

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fs;
    stages[1].pName = "main";

    VkVertexInputBindingDescription binding{};
    binding.binding = 0;
    binding.stride = sizeof(Vertex);
    binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

    std::array<VkVertexInputAttributeDescription, 3> attrs{};
    attrs[0] = {0, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, x)};
    attrs[1] = {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, r)};
    attrs[2] = {2, 0, VK_FORMAT_R32_SFLOAT, offsetof(Vertex, coverage)};

    VkPipelineVertexInputStateCreateInfo vin{};
    vin.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vin.vertexBindingDescriptionCount = 1;
    vin.pVertexBindingDescriptions = &binding;
    vin.vertexAttributeDescriptionCount = static_cast<uint32_t>(attrs.size());
    vin.pVertexAttributeDescriptions = attrs.data();

    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = topology;

    VkViewport vp{};
    vp.width = static_cast<float>(m_swapchainExtent.width);
    vp.height = static_cast<float>(m_swapchainExtent.height);
    vp.minDepth = 0.0f;
    vp.maxDepth = 1.0f;

    VkRect2D sc{};
    sc.extent = m_swapchainExtent;

    VkPipelineViewportStateCreateInfo vpState{};
    vpState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vpState.viewportCount = 1;
    vpState.pViewports = &vp;
    vpState.scissorCount = 1;
    vpState.pScissors = &sc;

    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = lineWidth;

    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = m_msaaSamples;

    VkPipelineDepthStencilStateCreateInfo ds{};
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.depthTestEnable = VK_FALSE;
    ds.depthWriteEnable = VK_FALSE;
    ds.depthCompareOp = VK_COMPARE_OP_ALWAYS;
    ds.stencilTestEnable = VK_FALSE;

    VkPipelineColorBlendAttachmentState cba{};
    cba.blendEnable = VK_TRUE;
    cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cba.colorBlendOp = VK_BLEND_OP_ADD;
    cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cba.alphaBlendOp = VK_BLEND_OP_ADD;
    cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                         VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 1;
    cb.pAttachments = &cba;

    VkGraphicsPipelineCreateInfo pi{};
    pi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pi.stageCount = 2;
    pi.pStages = stages;
    pi.pVertexInputState = &vin;
    pi.pInputAssemblyState = &ia;
    pi.pViewportState = &vpState;
    pi.pRasterizationState = &rs;
    pi.pMultisampleState = &ms;
    pi.pDepthStencilState = &ds;
    pi.pColorBlendState = &cb;
    pi.layout = m_pipelineLayout;
    pi.renderPass = m_renderPass;

    VkPipeline out = VK_NULL_HANDLE;
    const VkResult ok = vkCreateGraphicsPipelines(m_device, VK_NULL_HANDLE, 1, &pi, nullptr, &out);

    vkDestroyShaderModule(m_device, vs, nullptr);
    vkDestroyShaderModule(m_device, fs, nullptr);

    if (ok != VK_SUCCESS) {
        throw std::runtime_error("vkCreateGraphicsPipelines failed");
    }

    return out;
}

VkPipeline MeshPanel::CreatePatchPipeline() {
    VkShaderModule vs = CreateShaderModule(kPatchVertSpv, kPatchVertSpvSize);
    VkShaderModule tcs = CreateShaderModule(kPatchTescSpv, kPatchTescSpvSize);
    VkShaderModule tes = CreateShaderModule(kPatchTeseSpv, kPatchTeseSpvSize);
    VkShaderModule fs = CreateShaderModule(kPatchFragSpv, kPatchFragSpvSize);

    VkPipelineShaderStageCreateInfo stages[4]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT;
    stages[1].module = tcs;
    stages[1].pName = "main";
    stages[2].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[2].stage = VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT;
    stages[2].module = tes;
    stages[2].pName = "main";
    stages[3].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[3].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[3].module = fs;
    stages[3].pName = "main";

    VkVertexInputBindingDescription binding{};
    binding.binding = 0;
    binding.stride = sizeof(PatchInstance);
    binding.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;

    std::array<VkVertexInputAttributeDescription, 5> attrs{};
    attrs[0] = {0, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(PatchInstance, p0x)};
    attrs[1] = {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(PatchInstance, p1x)};
    attrs[2] = {2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(PatchInstance, p2x)};
    attrs[3] = {3, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(PatchInstance, p3x)};
    attrs[4] = {4, 0, VK_FORMAT_R32_SFLOAT, offsetof(PatchInstance, curveType)};

    VkPipelineVertexInputStateCreateInfo vin{};
    vin.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vin.vertexBindingDescriptionCount = 1;
    vin.pVertexBindingDescriptions = &binding;
    vin.vertexAttributeDescriptionCount = static_cast<uint32_t>(attrs.size());
    vin.pVertexAttributeDescriptions = attrs.data();

    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_PATCH_LIST;

    VkPipelineTessellationStateCreateInfo ts{};
    ts.sType = VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO;
    ts.patchControlPoints = 4;

    VkViewport vp{};
    vp.width = static_cast<float>(m_swapchainExtent.width);
    vp.height = static_cast<float>(m_swapchainExtent.height);
    vp.minDepth = 0.0f;
    vp.maxDepth = 1.0f;

    VkRect2D sc{};
    sc.extent = m_swapchainExtent;

    VkPipelineViewportStateCreateInfo vpState{};
    vpState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vpState.viewportCount = 1;
    vpState.pViewports = &vp;
    vpState.scissorCount = 1;
    vpState.pScissors = &sc;

    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = m_msaaSamples;

    VkPipelineDepthStencilStateCreateInfo ds{};
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.depthTestEnable = VK_FALSE;
    ds.depthWriteEnable = VK_FALSE;
    ds.depthCompareOp = VK_COMPARE_OP_ALWAYS;
    ds.stencilTestEnable = VK_FALSE;

    VkPipelineColorBlendAttachmentState cba{};
    cba.blendEnable = VK_TRUE;
    cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cba.colorBlendOp = VK_BLEND_OP_ADD;
    cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cba.alphaBlendOp = VK_BLEND_OP_ADD;
    cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                         VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 1;
    cb.pAttachments = &cba;

    VkGraphicsPipelineCreateInfo pi{};
    pi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pi.stageCount = 4;
    pi.pStages = stages;
    pi.pVertexInputState = &vin;
    pi.pInputAssemblyState = &ia;
    pi.pTessellationState = &ts;
    pi.pViewportState = &vpState;
    pi.pRasterizationState = &rs;
    pi.pMultisampleState = &ms;
    pi.pDepthStencilState = &ds;
    pi.pColorBlendState = &cb;
    pi.layout = m_pipelineLayout;
    pi.renderPass = m_renderPass;

    VkPipeline out = VK_NULL_HANDLE;
    const VkResult ok = vkCreateGraphicsPipelines(m_device, VK_NULL_HANDLE, 1, &pi, nullptr, &out);

    vkDestroyShaderModule(m_device, vs, nullptr);
    vkDestroyShaderModule(m_device, tcs, nullptr);
    vkDestroyShaderModule(m_device, tes, nullptr);
    vkDestroyShaderModule(m_device, fs, nullptr);

    if (ok != VK_SUCCESS) {
        throw std::runtime_error("vkCreateGraphicsPipelines (patch) failed");
    }

    return out;
}

void MeshPanel::CreatePipelines() {
    CreatePipelineLayout();
    m_pipelineTriangles = CreatePipeline(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 1.0f);
    if (kDrawTriangulationEdges) {
        m_pipelineLines = CreatePipeline(VK_PRIMITIVE_TOPOLOGY_LINE_LIST, 1.0f);
    }
}

void MeshPanel::CreateFramebuffers() {
    VkFormat depthFormat = FindDepthFormat();
    
    CreateImage(m_swapchainExtent.width, m_swapchainExtent.height, m_msaaSamples, m_swapchainFormat, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, m_msaaColorImage, m_msaaColorMemory);
    m_msaaColorImageView = CreateImageView(m_msaaColorImage, m_swapchainFormat, VK_IMAGE_ASPECT_COLOR_BIT);

    CreateImage(m_swapchainExtent.width, m_swapchainExtent.height, m_msaaSamples, depthFormat, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, m_depthStencilImage, m_depthStencilMemory);
    m_depthStencilImageView = CreateImageView(m_depthStencilImage, depthFormat, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);

    m_framebuffers.resize(m_swapchainImageViews.size());
    for (size_t i = 0; i < m_swapchainImageViews.size(); ++i) {
        std::array<VkImageView, 3> atts = {m_msaaColorImageView, m_depthStencilImageView, m_swapchainImageViews[i]};
        VkFramebufferCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        ci.renderPass = m_renderPass;
        ci.attachmentCount = static_cast<uint32_t>(atts.size());
        ci.pAttachments = atts.data();
        ci.width = m_swapchainExtent.width;
        ci.height = m_swapchainExtent.height;
        ci.layers = 1;
        if (vkCreateFramebuffer(m_device, &ci, nullptr, &m_framebuffers[i]) != VK_SUCCESS) {
            throw std::runtime_error("vkCreateFramebuffer failed");
        }
    }
}

void MeshPanel::CreateCommandPool() {
    VkCommandPoolCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    ci.queueFamilyIndex = m_queueFamilies.graphics.value();
    ci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    if (vkCreateCommandPool(m_device, &ci, nullptr, &m_commandPool) != VK_SUCCESS) {
        throw std::runtime_error("vkCreateCommandPool failed");
    }
}

void MeshPanel::CreateCommandBuffers() {
    m_commandBuffers.resize(m_framebuffers.size());

    VkCommandBufferAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    ai.commandPool = m_commandPool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = static_cast<uint32_t>(m_commandBuffers.size());

    if (vkAllocateCommandBuffers(m_device, &ai, m_commandBuffers.data()) != VK_SUCCESS) {
        throw std::runtime_error("vkAllocateCommandBuffers failed");
    }

    for (size_t i = 0; i < m_commandBuffers.size(); ++i) {
        RecordCommandBuffer(m_commandBuffers[i], static_cast<uint32_t>(i));
    }
}

void MeshPanel::RecordCommandBuffer(VkCommandBuffer cmd, uint32_t imageIndex) {
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    if (vkBeginCommandBuffer(cmd, &bi) != VK_SUCCESS) {
        throw std::runtime_error("vkBeginCommandBuffer failed");
    }

    VkClearValue clear{};
    clear.color = {{0.94f, 0.94f, 0.94f, 1.0f}};

    VkRenderPassBeginInfo rp{};
    rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rp.renderPass = m_renderPass;
    rp.framebuffer = m_framebuffers[imageIndex];
    rp.renderArea.extent = m_swapchainExtent;

    std::array<VkClearValue, 3> clearValues{};
    clearValues[0].color = {{0.94f, 0.94f, 0.94f, 1.0f}};
    clearValues[1].depthStencil = {1.0f, 0};
    clearValues[2].color = {{0.94f, 0.94f, 0.94f, 1.0f}};

    rp.clearValueCount = static_cast<uint32_t>(clearValues.size());
    rp.pClearValues = clearValues.data();

    vkCmdBeginRenderPass(cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);

    if (m_planExecutor) {
        const float viewportWidth = static_cast<float>(m_swapchainExtent.width > 0 ? m_swapchainExtent.width : 1);
        const float viewportHeight = static_cast<float>(m_swapchainExtent.height > 0 ? m_swapchainExtent.height : 1);
        skia_port::TessPushConstants pc;
        pc.viewportScaleX = 2.0f / viewportWidth;
        pc.viewportScaleY = 2.0f / viewportHeight;
        pc.maxResolveLevel = static_cast<float>(skgpu::tess::kMaxResolveLevel);
        pc.pad0 = 0.0f;
        m_planExecutor->execute(cmd, m_tessPlanGpu, m_pipelineLayout, pc);
    }


    if (kEnableDebugMeshOverlay) {
        VkBuffer vb = m_vertexBuffer;
        VkDeviceSize off = 0;

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipelineTriangles);
        vkCmdBindVertexBuffers(cmd, 0, 1, &vb, &off);
        vkCmdBindIndexBuffer(cmd, m_indexBuffer, 0, VK_INDEX_TYPE_UINT32);
        if (!m_indices.empty()) {
            vkCmdDrawIndexed(cmd, static_cast<uint32_t>(m_indices.size()), 1, 0, 0, 0);
        }

        if (m_pipelineLines != VK_NULL_HANDLE && !m_edgeIndices.empty()) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipelineLines);
            vkCmdBindVertexBuffers(cmd, 0, 1, &vb, &off);
            vkCmdBindIndexBuffer(cmd, m_edgeIndexBuffer, 0, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexed(cmd, static_cast<uint32_t>(m_edgeIndices.size()), 1, 0, 0, 0);
        }
    }

    vkCmdEndRenderPass(cmd);

    if (vkEndCommandBuffer(cmd) != VK_SUCCESS) {
        throw std::runtime_error("vkEndCommandBuffer failed");
    }
}

void MeshPanel::CreateSyncObjects() {
    VkSemaphoreCreateInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

    VkFenceCreateInfo fi{};
    fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;

    if (vkCreateSemaphore(m_device, &si, nullptr, &m_imageAvailable) != VK_SUCCESS ||
        vkCreateSemaphore(m_device, &si, nullptr, &m_renderFinished) != VK_SUCCESS ||
        vkCreateFence(m_device, &fi, nullptr, &m_inFlightFence) != VK_SUCCESS) {
        throw std::runtime_error("CreateSyncObjects failed");
    }
}

uint32_t MeshPanel::FindMemoryType(uint32_t typeBits, VkMemoryPropertyFlags props) {
    VkPhysicalDeviceMemoryProperties mp{};
    vkGetPhysicalDeviceMemoryProperties(m_physicalDevice, &mp);

    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) {
        if ((typeBits & (1u << i)) && ((mp.memoryTypes[i].propertyFlags & props) == props)) {
            return i;
        }
    }
    throw std::runtime_error("No suitable memory type");
}

void MeshPanel::CreateBuffer(VkDeviceSize size,
                             VkBufferUsageFlags usage,
                             VkMemoryPropertyFlags props,
                             VkBuffer& outBuffer,
                             VkDeviceMemory& outMemory) {
    VkBufferCreateInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bi.size = size;
    bi.usage = usage;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    if (vkCreateBuffer(m_device, &bi, nullptr, &outBuffer) != VK_SUCCESS) {
        throw std::runtime_error("vkCreateBuffer failed");
    }

    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(m_device, outBuffer, &req);

    VkMemoryAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = FindMemoryType(req.memoryTypeBits, props);

    if (vkAllocateMemory(m_device, &ai, nullptr, &outMemory) != VK_SUCCESS) {
        throw std::runtime_error("vkAllocateMemory failed");
    }

    if (vkBindBufferMemory(m_device, outBuffer, outMemory, 0) != VK_SUCCESS) {
        throw std::runtime_error("vkBindBufferMemory failed");
    }
}

VkFormat MeshPanel::FindSupportedFormat(const std::vector<VkFormat>& candidates, VkImageTiling tiling, VkFormatFeatureFlags features) {
    for (VkFormat format : candidates) {
        VkFormatProperties props;
        vkGetPhysicalDeviceFormatProperties(m_physicalDevice, format, &props);
        if (tiling == VK_IMAGE_TILING_LINEAR && (props.linearTilingFeatures & features) == features) {
            return format;
        } else if (tiling == VK_IMAGE_TILING_OPTIMAL && (props.optimalTilingFeatures & features) == features) {
            return format;
        }
    }
    throw std::runtime_error("failed to find supported format!");
}

VkFormat MeshPanel::FindDepthFormat() {
    return FindSupportedFormat(
        {VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT},
        VK_IMAGE_TILING_OPTIMAL,
        VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT
    );
}

void MeshPanel::CreateImage(uint32_t width, uint32_t height, VkSampleCountFlagBits numSamples, VkFormat format, VkImageTiling tiling, VkImageUsageFlags usage, VkMemoryPropertyFlags properties, VkImage& image, VkDeviceMemory& imageMemory) {
    VkImageCreateInfo imageInfo{};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.extent.width = width;
    imageInfo.extent.height = height;
    imageInfo.extent.depth = 1;
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.format = format;
    imageInfo.tiling = tiling;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    imageInfo.usage = usage;
    imageInfo.samples = numSamples;
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    if (vkCreateImage(m_device, &imageInfo, nullptr, &image) != VK_SUCCESS) {
        throw std::runtime_error("failed to create image!");
    }

    VkMemoryRequirements memRequirements;
    vkGetImageMemoryRequirements(m_device, image, &memRequirements);

    VkMemoryAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocInfo.allocationSize = memRequirements.size;
    allocInfo.memoryTypeIndex = FindMemoryType(memRequirements.memoryTypeBits, properties);

    if (vkAllocateMemory(m_device, &allocInfo, nullptr, &imageMemory) != VK_SUCCESS) {
        throw std::runtime_error("failed to allocate image memory!");
    }

    vkBindImageMemory(m_device, image, imageMemory, 0);
}

VkImageView MeshPanel::CreateImageView(VkImage image, VkFormat format, VkImageAspectFlags aspectFlags) {
    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = format;
    viewInfo.subresourceRange.aspectMask = aspectFlags;
    viewInfo.subresourceRange.baseMipLevel = 0;
    viewInfo.subresourceRange.levelCount = 1;
    viewInfo.subresourceRange.baseArrayLayer = 0;
    viewInfo.subresourceRange.layerCount = 1;

    VkImageView imageView;
    if (vkCreateImageView(m_device, &viewInfo, nullptr, &imageView) != VK_SUCCESS) {
        throw std::runtime_error("failed to create texture image view!");
    }

    return imageView;
}

void MeshPanel::UploadBuffer(VkDeviceMemory memory, const void* src, size_t size) {
    void* dst = nullptr;
    if (vkMapMemory(m_device, memory, 0, size, 0, &dst) != VK_SUCCESS) {
        throw std::runtime_error("vkMapMemory failed");
    }
    std::memcpy(dst, src, size);
    vkUnmapMemory(m_device, memory);
}

void MeshPanel::CreateMeshBuffers() {
    const VkDeviceSize vbSize = m_vertices.empty() ? sizeof(Vertex)
                                                   : static_cast<VkDeviceSize>(m_vertices.size() * sizeof(Vertex));
    const VkDeviceSize ibSize = m_indices.empty() ? sizeof(uint32_t)
                                                  : static_cast<VkDeviceSize>(m_indices.size() * sizeof(uint32_t));
    const VkDeviceSize ebSize = m_edgeIndices.empty() ? sizeof(uint32_t)
                                                       : static_cast<VkDeviceSize>(m_edgeIndices.size() * sizeof(uint32_t));
    const VkDeviceSize pbSize = m_patchInstances.empty()
                                    ? sizeof(PatchInstance)
                                    : static_cast<VkDeviceSize>(m_patchInstances.size() * sizeof(PatchInstance));

    CreateBuffer(vbSize,
                 VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                 m_vertexBuffer,
                 m_vertexMemory);
    if (!m_vertices.empty()) {
        UploadBuffer(m_vertexMemory, m_vertices.data(), static_cast<size_t>(vbSize));
    } else {
        const Vertex zero{};
        UploadBuffer(m_vertexMemory, &zero, sizeof(zero));
    }

    CreateBuffer(ibSize,
                 VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                 m_indexBuffer,
                 m_indexMemory);
    if (!m_indices.empty()) {
        UploadBuffer(m_indexMemory, m_indices.data(), static_cast<size_t>(ibSize));
    } else {
        const uint32_t zero = 0;
        UploadBuffer(m_indexMemory, &zero, sizeof(zero));
    }

    CreateBuffer(ebSize,
                 VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                 m_edgeIndexBuffer,
                 m_edgeIndexMemory);
    if (!m_edgeIndices.empty()) {
        UploadBuffer(m_edgeIndexMemory, m_edgeIndices.data(), static_cast<size_t>(ebSize));
    } else {
        const uint32_t zero = 0;
        UploadBuffer(m_edgeIndexMemory, &zero, sizeof(zero));
    }

    CreateBuffer(pbSize,
                 VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                 m_patchBuffer,
                 m_patchMemory);
    if (!m_patchInstances.empty()) {
        UploadBuffer(m_patchMemory, m_patchInstances.data(), static_cast<size_t>(pbSize));
    } else {
        const PatchInstance zero{};
        UploadBuffer(m_patchMemory, &zero, sizeof(zero));
    }
}

void MeshPanel::DestroyBuffer(VkBuffer& b, VkDeviceMemory& m) {
    if (b != VK_NULL_HANDLE) {
        vkDestroyBuffer(m_device, b, nullptr);
        b = VK_NULL_HANDLE;
    }
    if (m != VK_NULL_HANDLE) {
        vkFreeMemory(m_device, m, nullptr);
        m = VK_NULL_HANDLE;
    }
}

void MeshPanel::DestroySwapchainObjects() {
    if (m_device == VK_NULL_HANDLE) {
        return;
    }

    if (!m_commandBuffers.empty()) {
        vkFreeCommandBuffers(m_device,
                             m_commandPool,
                             static_cast<uint32_t>(m_commandBuffers.size()),
                             m_commandBuffers.data());
        m_commandBuffers.clear();
    }

    for (VkFramebuffer fb : m_framebuffers) {
        vkDestroyFramebuffer(m_device, fb, nullptr);
    }
    m_framebuffers.clear();

    if (m_msaaColorImageView != VK_NULL_HANDLE) {
        vkDestroyImageView(m_device, m_msaaColorImageView, nullptr);
        m_msaaColorImageView = VK_NULL_HANDLE;
    }
    if (m_msaaColorImage != VK_NULL_HANDLE) {
        vkDestroyImage(m_device, m_msaaColorImage, nullptr);
        m_msaaColorImage = VK_NULL_HANDLE;
    }
    if (m_msaaColorMemory != VK_NULL_HANDLE) {
        vkFreeMemory(m_device, m_msaaColorMemory, nullptr);
        m_msaaColorMemory = VK_NULL_HANDLE;
    }

    if (m_depthStencilImageView != VK_NULL_HANDLE) {
        vkDestroyImageView(m_device, m_depthStencilImageView, nullptr);
        m_depthStencilImageView = VK_NULL_HANDLE;
    }
    if (m_depthStencilImage != VK_NULL_HANDLE) {
        vkDestroyImage(m_device, m_depthStencilImage, nullptr);
        m_depthStencilImage = VK_NULL_HANDLE;
    }
    if (m_depthStencilMemory != VK_NULL_HANDLE) {
        vkFreeMemory(m_device, m_depthStencilMemory, nullptr);
        m_depthStencilMemory = VK_NULL_HANDLE;
    }

    if (m_pipelineLines != VK_NULL_HANDLE) {
        vkDestroyPipeline(m_device, m_pipelineLines, nullptr);
        m_pipelineLines = VK_NULL_HANDLE;
    }
    if (m_pipelinePatches != VK_NULL_HANDLE) {
        vkDestroyPipeline(m_device, m_pipelinePatches, nullptr);
        m_pipelinePatches = VK_NULL_HANDLE;
    }
    if (m_pipelineTriangles != VK_NULL_HANDLE) {
        vkDestroyPipeline(m_device, m_pipelineTriangles, nullptr);
        m_pipelineTriangles = VK_NULL_HANDLE;
    }
    if (m_pipelineLayout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(m_device, m_pipelineLayout, nullptr);
        m_pipelineLayout = VK_NULL_HANDLE;
    }
    if (m_renderPass != VK_NULL_HANDLE) {
        vkDestroyRenderPass(m_device, m_renderPass, nullptr);
        m_renderPass = VK_NULL_HANDLE;
    }

    for (VkImageView iv : m_swapchainImageViews) {
        vkDestroyImageView(m_device, iv, nullptr);
    }
    m_swapchainImageViews.clear();

    if (m_swapchain != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(m_device, m_swapchain, nullptr);
        m_swapchain = VK_NULL_HANDLE;
    }

    m_swapchainImages.clear();
}

void MeshPanel::CreateSwapchainObjects() {
    CreateSwapchain();
    CreateImageViews();
    CreateRenderPass();
    CreatePipelines();
    CreateFramebuffers();

    if (!m_planExecutor) {
        m_planExecutor = std::make_unique<skia_port::SkiaVkTessPlanExecutor>();
    }
    skia_port::ExecutorContext exCtx{};
    exCtx.device = m_device;
    exCtx.renderPass = m_renderPass;
    exCtx.msaaExtent = m_swapchainExtent;
    exCtx.msaaSamples = m_msaaSamples;
    m_planExecutor->init(exCtx);

    if (!m_tessPlanGpu.empty() && m_pipelineLayout != VK_NULL_HANDLE) {
        VkShaderModule patchVert = CreateShaderModule(kPatchVertSpv, kPatchVertSpvSize);
        VkShaderModule patchFanVert = CreateShaderModule(kPatchFanVertSpv, kPatchFanVertSpvSize);
        VkShaderModule patchTesc = CreateShaderModule(kPatchTescSpv, kPatchTescSpvSize);
        VkShaderModule patchTese = CreateShaderModule(kPatchTeseSpv, kPatchTeseSpvSize);
        VkShaderModule patchFrag = CreateShaderModule(kPatchFragSpv, kPatchFragSpvSize);
        VkShaderModule strokeVert = CreateShaderModule(kStrokeVertSpv, kStrokeVertSpvSize);
        VkShaderModule strokeFrag = CreateShaderModule(kStrokeFragSpv, kStrokeFragSpvSize);
        VkShaderModule bboxVert = CreateShaderModule(kBBoxVertSpv, kBBoxVertSpvSize);
        VkShaderModule hullVert = CreateShaderModule(kHullVertSpv, kHullVertSpvSize);
        VkShaderModule tessFillVert = CreateShaderModule(kTessFillVertSpv, kTessFillVertSpvSize);
        VkShaderModule tessFillFrag = CreateShaderModule(kTessFillFragSpv, kTessFillFragSpvSize);
        skia_port::ExecutorShaderModules shaderModules{};
        shaderModules.patchVert = patchVert;
        shaderModules.patchFanVert = patchFanVert;
        shaderModules.patchTesc = patchTesc;
        shaderModules.patchTese = patchTese;
        shaderModules.patchFrag = patchFrag;
        shaderModules.strokeVert = strokeVert;
        shaderModules.strokeFrag = strokeFrag;
        shaderModules.bboxVert = bboxVert;
        shaderModules.hullVert = hullVert;
        shaderModules.tessFillVert = tessFillVert;
        shaderModules.tessFillFrag = tessFillFrag;
        const bool pipelinesReady = m_planExecutor->preparePipelines(m_tessPlanGpu,
                                                                     m_pipelineLayout,
                                                                     shaderModules);
        vkDestroyShaderModule(m_device, patchVert, nullptr);
        vkDestroyShaderModule(m_device, patchFanVert, nullptr);
        vkDestroyShaderModule(m_device, patchTesc, nullptr);
        vkDestroyShaderModule(m_device, patchTese, nullptr);
        vkDestroyShaderModule(m_device, patchFrag, nullptr);
        vkDestroyShaderModule(m_device, strokeVert, nullptr);
        vkDestroyShaderModule(m_device, strokeFrag, nullptr);
          vkDestroyShaderModule(m_device, bboxVert, nullptr);
          vkDestroyShaderModule(m_device, hullVert, nullptr);
          vkDestroyShaderModule(m_device, tessFillVert, nullptr);
          vkDestroyShaderModule(m_device, tessFillFrag, nullptr);
          if (!pipelinesReady) {
            throw std::runtime_error("executor preparePipelines failed");
          }
      }

    CreateCommandBuffers();
}

void MeshPanel::RecreateSwapchain() {
    if (m_device == VK_NULL_HANDLE) {
        return;
    }

    int w = 0;
    int h = 0;
    GetClientSize(&w, &h);
    if (w <= 0 || h <= 0) {
        return;
    }

    vkDeviceWaitIdle(m_device);
    DestroySwapchainObjects();
    CreateSwapchainObjects();

    try {
        std::string err;
        if (!RebuildSceneForViewport(&err)) {
            wxLogError("Rebuild scene for viewport failed: %s", err.c_str());
        } else {
            RebuildMeshGpuResources();
        }
    } catch (const std::exception& e) {
        wxLogError("Rebuild scene for viewport exception: %s", e.what());
    }

    m_framebufferResized = false;
}

void MeshPanel::DrawFrame() {
    if (!m_initialized || m_device == VK_NULL_HANDLE) {
        return;
    }

    vkWaitForFences(m_device, 1, &m_inFlightFence, VK_TRUE, UINT64_MAX);

    uint32_t imageIndex = 0;
    const VkResult acquire = vkAcquireNextImageKHR(m_device,
                                                    m_swapchain,
                                                    UINT64_MAX,
                                                    m_imageAvailable,
                                                    VK_NULL_HANDLE,
                                                    &imageIndex);
    if (acquire == VK_ERROR_OUT_OF_DATE_KHR) {
        RecreateSwapchain();
        return;
    }
    if (acquire != VK_SUCCESS && acquire != VK_SUBOPTIMAL_KHR) {
        throw std::runtime_error("vkAcquireNextImageKHR failed");
    }

    vkResetFences(m_device, 1, &m_inFlightFence);

    VkSemaphore waitSem[] = {m_imageAvailable};
    VkPipelineStageFlags waitStages[] = {VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT};
    VkSemaphore signalSem[] = {m_renderFinished};

    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = waitSem;
    submit.pWaitDstStageMask = waitStages;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &m_commandBuffers[imageIndex];
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = signalSem;

    if (vkQueueSubmit(m_graphicsQueue, 1, &submit, m_inFlightFence) != VK_SUCCESS) {
        throw std::runtime_error("vkQueueSubmit failed");
    }

    VkSwapchainKHR sw[] = {m_swapchain};
    VkPresentInfoKHR present{};
    present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = signalSem;
    present.swapchainCount = 1;
    present.pSwapchains = sw;
    present.pImageIndices = &imageIndex;

    const VkResult pres = vkQueuePresentKHR(m_presentQueue, &present);
    if (pres == VK_ERROR_OUT_OF_DATE_KHR || pres == VK_SUBOPTIMAL_KHR || m_framebufferResized) {
        RecreateSwapchain();
        return;
    }
    if (pres != VK_SUCCESS) {
        throw std::runtime_error("vkQueuePresentKHR failed");
    }
}

void MeshPanel::OnPaint(wxPaintEvent&) {
    wxPaintDC dc(this);
    if (!m_initialized) {
        return;
    }

    try {
        DrawFrame();
    } catch (const std::exception& e) {
        wxLogError("DrawFrame exception: %s", e.what());
    }
}

void MeshPanel::OnSize(wxSizeEvent& evt) {
    m_framebufferResized = true;
    evt.Skip();
}

void MeshPanel::OnEraseBackground(wxEraseEvent&) {
}

void MeshPanel::OnTimer(wxTimerEvent&) {
    if (IsShownOnScreen()) {
        Refresh(false);
    }
}

class MeshFrame final : public wxFrame {
public:
    MeshFrame()
        : wxFrame(nullptr,
                  wxID_ANY,
                  "PathMeshCopiedSkiaDemo (wx + Vulkan)",
                  wxDefaultPosition,
                  wxSize(1024, 768),
                  wxDEFAULT_FRAME_STYLE | wxCLIP_CHILDREN) {
        wxMenu* fileMenu = new wxMenu();
        fileMenu->Append(wxID_OPEN, "&Open SVG...\tCtrl+O");
        fileMenu->AppendSeparator();
        fileMenu->Append(wxID_EXIT, "E&xit");

        wxMenuBar* menuBar = new wxMenuBar();
        menuBar->Append(fileMenu, "&File");
        SetMenuBar(menuBar);
        CreateStatusBar(1);
        SetStatusText("Press Ctrl+O to load SVG");

        Bind(wxEVT_MENU, &MeshFrame::OnOpenSvg, this, wxID_OPEN);
        Bind(wxEVT_MENU, &MeshFrame::OnExit, this, wxID_EXIT);

        m_panel = new MeshPanel(this);
        Centre();
    }

private:
    void OnOpenSvg(wxCommandEvent&) {
        wxFileDialog openDialog(this,
                                "Open SVG",
                                "",
                                "",
                                "SVG files (*.svg)|*.svg|All files (*.*)|*.*",
                                wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if (openDialog.ShowModal() != wxID_OK) {
            return;
        }

        const std::string path = openDialog.GetPath().ToStdString();
        if (!m_panel->LoadSvgFile(path)) {
            SetStatusText("Failed to load SVG");
            return;
        }

        SetStatusText(wxString::Format("Loaded: %s", openDialog.GetFilename()));
    }

    void OnExit(wxCommandEvent&) {
        Close(true);
    }

private:
    MeshPanel* m_panel = nullptr;
};

class MeshApp final : public wxApp {
public:
    bool OnInit() override {
#ifdef _WIN32
        // Avoid Windows bitmap upscaling blur on high-DPI displays.
        using SetDpiAwarenessContextFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
        HMODULE user32 = ::GetModuleHandleW(L"user32.dll");
        if (user32) {
            auto setContext = reinterpret_cast<SetDpiAwarenessContextFn>(
                ::GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
            if (setContext) {
                setContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            } else {
                ::SetProcessDPIAware();
            }
        }
#endif

        if (!wxApp::OnInit()) {
            return false;
        }

        auto* frame = new MeshFrame();
        frame->Show(true);
        return true;
    }
};

}  // namespace

wxIMPLEMENT_APP(MeshApp);

