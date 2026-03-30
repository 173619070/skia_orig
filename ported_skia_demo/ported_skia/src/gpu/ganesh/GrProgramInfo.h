#pragma once

#include "include/gpu/ganesh/GrTypes.h"
#include "src/gpu/ganesh/GrCaps.h"
#include "src/gpu/ganesh/GrPipeline.h"
#include "src/gpu/ganesh/GrSurfaceProxyView.h"
#include "src/gpu/ganesh/GrUserStencilSettings.h"

class GrGeometryProcessor;

class GrProgramInfo {
public:
    GrProgramInfo(const GrCaps& caps,
                  const GrSurfaceProxyView& targetView,
                  bool usesMSAASurface,
                  const GrPipeline* pipeline,
                  const GrUserStencilSettings* userStencilSettings,
                  const GrGeometryProcessor* geomProc,
                  GrPrimitiveType primitiveType,
                  GrXferBarrierFlags renderPassXferBarriers,
                  GrLoadOp colorLoadOp)
            : fNumSamples(ResolveNumSamples(caps, targetView, usesMSAASurface))
            , fPipeline(pipeline)
            , fUserStencilSettings(userStencilSettings)
            , fGeomProc(geomProc)
            , fPrimitiveType(primitiveType)
            , fRenderPassXferBarriers(renderPassXferBarriers)
            , fColorLoadOp(colorLoadOp) {}

    int numSamples() const { return fNumSamples; }
    bool isStencilEnabled() const {
        return UsesUserStencilSettings() || HasStencilClip();
    }
    const GrUserStencilSettings* userStencilSettings() const { return fUserStencilSettings; }
    const GrPipeline& pipeline() const { return *fPipeline; }
    const GrGeometryProcessor& geomProc() const { return *fGeomProc; }
    GrPrimitiveType primitiveType() const { return fPrimitiveType; }
    GrXferBarrierFlags renderPassBarriers() const { return fRenderPassXferBarriers; }
    GrLoadOp colorLoadOp() const { return fColorLoadOp; }

    void visitFPProxies(const GrVisitProxyFunc& func) const {
        this->pipeline().visitProxies(func);
    }

private:
    bool UsesUserStencilSettings() const {
        return fUserStencilSettings != &GrUserStencilSettings::kUnused;
    }

    bool HasStencilClip() const { return this->pipeline().hasStencilClip(); }

    static bool ShouldUseInternalMultisampling(int numSamples, bool usesMSAASurface) {
        return numSamples == 1 && usesMSAASurface;
    }

    static GrBackendFormat ResolveTargetBackendFormat(const GrSurfaceProxyView& targetView) {
        return targetView.proxy() ? targetView.proxy()->backendFormat() : GrBackendFormat();
    }

    static int ResolveTargetNumSamples(const GrSurfaceProxyView& targetView) {
        int numSamples = targetView.asRenderTargetProxy()
                ? targetView.asRenderTargetProxy()->numSamples()
                : 1;
        return numSamples < 1 ? 1 : numSamples;
    }

    static int ResolveInternalMultisampleNumSamples(const GrCaps& caps,
                                                    const GrSurfaceProxyView& targetView) {
        return caps.internalMultisampleCount(ResolveTargetBackendFormat(targetView));
    }

    static int ResolveNumSamples(const GrCaps& caps,
                                 const GrSurfaceProxyView& targetView,
                                 bool usesMSAASurface) {
        int numSamples = ResolveTargetNumSamples(targetView);
        if (ShouldUseInternalMultisampling(numSamples, usesMSAASurface)) {
            numSamples = ResolveInternalMultisampleNumSamples(caps, targetView);
        }
        return numSamples;
    }

    int fNumSamples = 1;
    const GrPipeline* fPipeline = nullptr;
    const GrUserStencilSettings* fUserStencilSettings = &GrUserStencilSettings::kUnused;
    const GrGeometryProcessor* fGeomProc = nullptr;
    GrPrimitiveType fPrimitiveType = GrPrimitiveType::kTriangles;
    GrXferBarrierFlags fRenderPassXferBarriers = GrXferBarrierFlags::kNone;
    GrLoadOp fColorLoadOp = GrLoadOp::kLoad;
};
