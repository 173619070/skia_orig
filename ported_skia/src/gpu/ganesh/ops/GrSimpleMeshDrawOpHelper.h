#pragma once

#include "include/private/gpu/ganesh/GrTypesPriv.h"
#include "src/base/SkArenaAlloc.h"
#include "src/gpu/ganesh/GrProgramInfo.h"

class GrCaps;
class GrPipeline;
class GrGeometryProcessor;
class GrSurfaceProxyView;
struct GrUserStencilSettings;

class GrSimpleMeshDrawOpHelper {
public:
    static const GrProgramInfo* CreateProgramInfo(const GrCaps* caps,
                                                  SkArenaAlloc* arena,
                                                  const GrPipeline* pipeline,
                                                  const GrSurfaceProxyView& writeView,
                                                  bool usesMSAASurface,
                                                  const GrGeometryProcessor* geomProc,
                                                  GrPrimitiveType primitiveType,
                                                  GrXferBarrierFlags renderPassXferBarriers,
                                                  GrLoadOp colorLoadOp,
                                                  const GrUserStencilSettings* stencil) {
        return arena->make<GrProgramInfo>(*caps,
                                          writeView,
                                          usesMSAASurface,
                                          pipeline,
                                          stencil,
                                          geomProc,
                                          primitiveType,
                                          renderPassXferBarriers,
                                          colorLoadOp);
    }
};
