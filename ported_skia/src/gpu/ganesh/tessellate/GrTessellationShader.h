/*
 * Minimal tessellation shader base that preserves Ganesh layout decisions.
 */

#ifndef GrTessellationShader_DEFINED
#define GrTessellationShader_DEFINED

#include "include/core/SkMatrix.h"
#include "src/base/SkArenaAlloc.h"
#include "src/core/SkColorData.h"
#include "src/gpu/ganesh/GrAppliedClip.h"
#include "src/gpu/ganesh/GrCaps.h"
#include "src/gpu/ganesh/GrGeometryProcessor.h"
#include "src/gpu/ganesh/GrPipeline.h"
#include "src/gpu/ganesh/GrProgramInfo.h"
#include "src/gpu/ganesh/GrSurfaceProxyView.h"
#include "src/gpu/ganesh/GrDstProxyView.h"
#include "src/gpu/ganesh/GrProcessorSet.h"

class GrPipeline;
struct GrUserStencilSettings;

class GrTessellationShader : public GrGeometryProcessor {
public:
    GrTessellationShader(uint32_t classID,
                         GrPrimitiveType primitiveType,
                         const SkMatrix& viewMatrix,
                         const SkPMColor4f& color)
            : GrGeometryProcessor(classID)
            , fPrimitiveType(primitiveType)
            , fViewMatrix(viewMatrix)
            , fColor(color) {}

    GrPrimitiveType primitiveType() const { return fPrimitiveType; }
    const SkMatrix& viewMatrix() const { return fViewMatrix; }
    const SkPMColor4f& color() const { return fColor; }

    struct ProgramArgs {
        SkArenaAlloc* fArena = nullptr;
        const GrSurfaceProxyView& fWriteView;
        bool fUsesMSAASurface = false;
        const GrDstProxyView* fDstProxyView = nullptr;
        GrXferBarrierFlags fXferBarrierFlags = GrXferBarrierFlags::kNone;
        GrLoadOp fColorLoadOp = GrLoadOp::kLoad;
        const GrCaps* fCaps = nullptr;
    };

    static const GrPipeline* MakePipeline(const ProgramArgs& args,
                                          GrAAType,
                                          GrAppliedClip&& clip,
                                          GrProcessorSet&&) {
        (void)args;
        return args.fArena->make<GrPipeline>(clip.hardClip(),
                                             GrPipeline::InputFlags::kNone,
                                             false);
    }

    static const GrProgramInfo* MakeProgram(const ProgramArgs& args,
                                            const GrTessellationShader* shader,
                                            const GrPipeline* pipeline,
                                            const GrUserStencilSettings* stencil) {
        return args.fArena->make<GrProgramInfo>(*args.fCaps,
                                                args.fWriteView,
                                                args.fUsesMSAASurface,
                                                pipeline,
                                                stencil,
                                                shader,
                                                shader->fPrimitiveType,
                                                args.fXferBarrierFlags,
                                                args.fColorLoadOp);
    }

    static const char* WangsFormulaSkSL() { return ""; }

private:
    const GrPrimitiveType fPrimitiveType;
    const SkMatrix fViewMatrix;
    const SkPMColor4f fColor;
};

#endif  // GrTessellationShader_DEFINED
