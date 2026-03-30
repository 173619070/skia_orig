#pragma once

#include <ported_skia/src/gpu/ganesh/GrClip.h>
#include <ported_skia/src/gpu/ganesh/SurfaceDrawContext.h>

#include <new>

namespace skia_port {

class SimpleHardClip final : public GrClip {
public:
    SkIRect getConservativeBounds() const override {
        if (fHasConservativeBounds && fHasScissor) {
            SkIRect bounds = fConservativeBounds;
            if (!bounds.intersect(fScissor)) {
                return SkIRect::MakeEmpty();
            }
            return bounds;
        }
        if (fHasConservativeBounds) {
            return fConservativeBounds;
        }
        if (fHasScissor) {
            return fScissor;
        }
        return SkIRect::MakeLTRB(-(1 << 29), -(1 << 29), (1 << 29), (1 << 29));
    }

    Effect apply(GrRecordingContext*,
                 skgpu::ganesh::SurfaceDrawContext* sdc,
                 GrDrawOp*,
                 GrAAType,
                 GrAppliedClip* out,
                 SkRect* bounds) const override {
        const SkISize logicalRTDims = (sdc && sdc->asSurfaceProxy())
                ? sdc->asSurfaceProxy()->dimensions()
                : SkISize::Make(0, 0);
        const SkISize backingStoreDims = (sdc && sdc->asSurfaceProxy())
                ? sdc->asSurfaceProxy()->backingStoreDimensions()
                : logicalRTDims;

        if (out) {
            out->~GrAppliedClip();
            new (out) GrAppliedClip(logicalRTDims, backingStoreDims);
        }
        if (!bounds) {
            return fHasStencilClip ? Effect::kClipped : Effect::kUnclipped;
        }

        auto apply_scissor = [&](const SkIRect& scissorRect) -> Effect {
            if (scissorRect.isEmpty()) {
                bounds->setEmpty();
                return Effect::kClippedOut;
            }
            const bool intersected = bounds->intersect(SkRect::Make(scissorRect));
            if (!intersected || bounds->isEmpty()) {
                bounds->setEmpty();
                return Effect::kClippedOut;
            }
            if (out) {
                out->hardClip().addScissor(scissorRect, bounds);
            }
            return Effect::kClipped;
        };

        Effect effect = Effect::kUnclipped;
        if (fHasConservativeBounds) {
            effect = apply_scissor(fConservativeBounds);
            if (effect == Effect::kClippedOut) {
                return effect;
            }
        }
        if (fHasScissor) {
            effect = apply_scissor(fScissor);
            if (effect == Effect::kClippedOut) {
                return effect;
            }
        }
        if (fHasStencilClip && out) {
            out->hardClip().addStencilClip(1);
            effect = Effect::kClipped;
        }
        return effect;
    }

    PreClipResult preApply(const SkRect& drawBounds, GrAA aa) const override {
        if (!fHasConservativeBounds && !fHasScissor) {
            return fHasStencilClip ? PreClipResult(Effect::kClipped)
                                   : PreClipResult(Effect::kUnclipped);
        }
        const SkIRect queryBounds = GetPixelIBounds(drawBounds, aa);
        const SkIRect clipBounds = this->getConservativeBounds();
        if (!SkIRect::Intersects(queryBounds, clipBounds)) {
            return PreClipResult(Effect::kClippedOut);
        }
        if (clipBounds.contains(queryBounds) && !fHasStencilClip) {
            return PreClipResult(Effect::kUnclipped);
        }
        return PreClipResult(Effect::kClipped);
    }

    void setConservativeBounds(const SkIRect& bounds) {
        fHasConservativeBounds = true;
        fConservativeBounds = bounds;
    }

    void clearConservativeBounds() {
        fHasConservativeBounds = false;
        fConservativeBounds = SkIRect::MakeEmpty();
    }

    void setScissor(const SkIRect& scissor) {
        fHasScissor = true;
        fScissor = scissor;
    }

    void clearScissor() {
        fHasScissor = false;
        fScissor = SkIRect::MakeEmpty();
    }

    void setStencilClip(bool v = true) { fHasStencilClip = v; }
    bool hasStencilClip() const { return fHasStencilClip; }
    bool hasScissor() const { return fHasScissor; }

private:
    bool fHasConservativeBounds = false;
    bool fHasScissor = false;
    bool fHasStencilClip = false;
    SkIRect fConservativeBounds = SkIRect::MakeEmpty();
    SkIRect fScissor = SkIRect::MakeEmpty();
};

}  // namespace skia_port
