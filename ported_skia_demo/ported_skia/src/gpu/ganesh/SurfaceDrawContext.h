#pragma once

#include "include/core/SkSurfaceProps.h"
#include "src/base/SkArenaAlloc.h"
#include "include/core/SkPath.h"
#include "src/gpu/ganesh/GrSurfaceProxy.h"
#include "src/gpu/ganesh/GrOpFlushState.h"
#include "src/gpu/ganesh/GrPaint.h"
#include "src/gpu/ganesh/GrUserStencilSettings.h"
#include "src/gpu/ganesh/ops/PathTessellateOp.h"
#include "src/gpu/ganesh/ops/GrOp.h"

#include <utility>
#include <vector>

class GrClip;
class GrPaint;
class SkMatrix;

namespace skgpu::ganesh {

class SurfaceDrawContext {
public:
    explicit SurfaceDrawContext(GrRenderTargetProxy* proxy = nullptr)
            : fProxy(proxy) {}

    SkArenaAlloc* arenaAlloc() { return &fArena; }
    GrSurfaceProxy* asSurfaceProxy() const { return fProxy; }
    GrRenderTargetProxy* asRenderTargetProxy() const { return fProxy; }
    const SkSurfaceProps& surfaceProps() const { return fSurfaceProps; }

    void addDrawOp(const GrClip*, GrOp::Owner op) {
        if (op) {
            fOps.push_back(std::move(op));
        }
    }
    void drawPaint(const GrClip* clip, GrPaint&& paint, const SkMatrix&) {
        if (!fProxy) {
            return;
        }
        const SkRect drawBounds = fProxy->getBoundsRect();
        if (drawBounds.isEmpty()) {
            return;
        }

        // Minimal Phase 5 closure: drawPaint is represented as a full-surface convex path draw.
        SkPath path = SkPath::Rect(drawBounds);
        auto op = GrOp::Make<PathTessellateOp>(nullptr,
                                               this->arenaAlloc(),
                                               GrAAType::kNone,
                                               &GrUserStencilSettings::kUnused,
                                               SkMatrix::I(),
                                               path,
                                               std::move(paint),
                                               drawBounds);
        this->addDrawOp(clip, std::move(op));
    }

    std::vector<GrOp::Owner>& ops() { return fOps; }
    const std::vector<GrOp::Owner>& ops() const { return fOps; }
    void clearOps() { fOps.clear(); }

private:
    GrRenderTargetProxy* fProxy = nullptr;
    SkSurfaceProps fSurfaceProps{};
    SkArenaAlloc fArena{1024 * 8};
    std::vector<GrOp::Owner> fOps;
};

}  // namespace skgpu::ganesh

using GrSurfaceDrawContext = skgpu::ganesh::SurfaceDrawContext;
