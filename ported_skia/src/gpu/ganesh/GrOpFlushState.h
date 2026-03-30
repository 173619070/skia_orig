/*
 * Copyright 2015 Google Inc.
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#ifndef GrOpFlushState_DEFINED
#define GrOpFlushState_DEFINED

#include "include/core/SkRefCnt.h"
#include "include/private/base/SkAssert.h"
#include "include/private/base/SkDebug.h"
#include "include/private/base/SkTArray.h"
#include "include/private/gpu/ganesh/GrTypesPriv.h"
#include "src/gpu/ganesh/GrAppliedClip.h"
#include "src/gpu/ganesh/GrDstProxyView.h"
#include "src/gpu/ganesh/GrGeometryProcessor.h"
#include "src/gpu/ganesh/GrMeshDrawTarget.h"
#include "src/gpu/ganesh/GrPipeline.h"
#include "src/gpu/ganesh/GrProgramInfo.h"
#include "src/gpu/ganesh/GrSurfaceProxyView.h"

class GrBuffer;
class GrCaps;
class GrGeometryProcessor;
class GrOp;
class GrPipeline;
class GrProgramInfo;
class GrRenderTargetProxy;
class GrResourceProvider;
class GrSurfaceProxy;
struct SkIRect;
struct SkRect;

class GrOpFlushState : public GrMeshDrawTarget {
public:
    virtual ~GrOpFlushState() = default;

    /** Additional data required on a per-op basis when preparing or executing GrOps. */
    struct OpArgs {
        explicit OpArgs(GrOp* op, const GrSurfaceProxyView& surfaceView, bool usesMSAASurface,
                        GrAppliedClip* appliedClip, const GrDstProxyView& dstProxyView,
                        GrXferBarrierFlags renderPassXferBarriers, GrLoadOp colorLoadOp)
                : fOp(op)
                , fSurfaceView(surfaceView)
                , fRenderTargetProxy(surfaceView.asRenderTargetProxy())
                , fUsesMSAASurface(usesMSAASurface)
                , fAppliedClip(appliedClip)
                , fDstProxyView(dstProxyView)
                , fRenderPassXferBarriers(renderPassXferBarriers)
                , fColorLoadOp(colorLoadOp) {
            SkASSERT(surfaceView.asRenderTargetProxy());
        }

        GrOp* op() { return fOp; }
        const GrSurfaceProxyView& writeView() const { return fSurfaceView; }
        GrRenderTargetProxy* rtProxy() const { return fRenderTargetProxy; }
        bool usesMSAASurface() const { return fUsesMSAASurface; }
        GrAppliedClip* appliedClip() { return fAppliedClip; }
        const GrAppliedClip* appliedClip() const { return fAppliedClip; }
        const GrDstProxyView& dstProxyView() const { return fDstProxyView; }
        GrXferBarrierFlags renderPassBarriers() const { return fRenderPassXferBarriers; }
        GrLoadOp colorLoadOp() const { return fColorLoadOp; }

#ifdef SK_DEBUG
        void validate() const {
            SkASSERT(fOp);
            SkASSERT(fSurfaceView);
        }
#endif

    private:
        GrOp* fOp;
        const GrSurfaceProxyView& fSurfaceView;
        GrRenderTargetProxy* fRenderTargetProxy;
        bool fUsesMSAASurface;
        GrAppliedClip* fAppliedClip;
        GrDstProxyView fDstProxyView;
        GrXferBarrierFlags fRenderPassXferBarriers;
        GrLoadOp fColorLoadOp;
    };

    void setOpArgs(OpArgs* opArgs) { fOpArgs = opArgs; }

    const OpArgs& drawOpArgs() const {
        SkASSERT(fOpArgs);
        SkDEBUGCODE(fOpArgs->validate());
        return *fOpArgs;
    }

    void bindPipelineAndScissorClip(const GrProgramInfo& programInfo, const SkRect& drawBounds) {
        SkASSERT((programInfo.pipeline().isScissorTestEnabled()) ==
                 (this->appliedClip() && this->appliedClip()->scissorState().enabled()));
        this->bindPipeline(programInfo, drawBounds);
        if (programInfo.pipeline().isScissorTestEnabled()) {
            this->setScissorRect(this->appliedClip()->scissorState().rect());
        }
    }

    virtual void bindPipeline(const GrProgramInfo&, const SkRect&) = 0;
    virtual void setScissorRect(const SkIRect&) = 0;
    virtual void bindTextures(const GrGeometryProcessor&,
                              const GrSurfaceProxy* const[],
                              const GrPipeline&) {}
    void bindTextures(const GrGeometryProcessor& geomProc,
                      const GrSurfaceProxy& singleGeomProcTexture,
                      const GrPipeline& pipeline) {
        SkASSERT(geomProc.numTextureSamplers() == 1);
        const GrSurfaceProxy* ptr = &singleGeomProcTexture;
        this->bindTextures(geomProc, &ptr, pipeline);
    }

    virtual void bindBuffers(sk_sp<const GrBuffer> indexBuffer,
                             sk_sp<const GrBuffer> instanceBuffer,
                             sk_sp<const GrBuffer> vertexBuffer) = 0;
    virtual void draw(int vertexCount, int baseVertex) = 0;
    virtual void drawIndexedInstanced(int indexCount, int baseIndex, int instanceCount,
                                      int baseInstance, int baseVertex) = 0;
    virtual void drawInstanced(int instanceCount, int baseInstance, int vertexCount,
                               int baseVertex) = 0;

    virtual GrResourceProvider* resourceProvider() const override = 0;
    virtual const GrCaps& caps() const = 0;

    const GrSurfaceProxyView& writeView() const override { return this->drawOpArgs().writeView(); }
    GrRenderTargetProxy* rtProxy() const override { return this->drawOpArgs().rtProxy(); }
    bool usesMSAASurface() const override { return this->drawOpArgs().usesMSAASurface(); }
    const GrAppliedClip* appliedClip() const override { return this->drawOpArgs().appliedClip(); }
    const GrDstProxyView& dstProxyView() const override { return this->drawOpArgs().dstProxyView(); }
    GrXferBarrierFlags renderPassBarriers() const override {
        return this->drawOpArgs().renderPassBarriers();
    }
    GrLoadOp colorLoadOp() const override { return this->drawOpArgs().colorLoadOp(); }
    virtual GrAppliedClip detachAppliedClip() = 0;

    const GrAppliedHardClip& appliedHardClip() const {
        return (this->appliedClip()) ? this->appliedClip()->hardClip()
                                     : GrAppliedHardClip::Disabled();
    }

    void setSampledProxyArray(skia_private::TArray<GrSurfaceProxy*, true>* sampledProxies) {
        fSampledProxies = sampledProxies;
    }

    skia_private::TArray<GrSurfaceProxy*, true>* sampledProxyArray() override {
        return fSampledProxies;
    }

private:
    OpArgs* fOpArgs = nullptr;
    skia_private::TArray<GrSurfaceProxy*, true>* fSampledProxies = nullptr;
};

#endif
