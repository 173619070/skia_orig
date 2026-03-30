# Current Minimal Subset Inventory

## Goal

This project no longer targets full Skia SVG or full Ganesh parity.
It targets a minimal SVG-to-modern-tessellation pipeline that keeps the core math and rendering path needed for:

- elements: `line`, `rect`, `circle`, `ellipse`, `polygon`, `polyline`, `path`
- paint/features: `fill`, `stroke`, `dash`, `marker`, `fill-rule`, `transform`
- stroke semantics: `join`, `cap`, `miter`, `hairline`
- style inheritance subset: `fill`, `stroke`, `currentColor`, `opacity`, `display`, `visibility`
- tessellation gate: pre-chop is mandatory; `preChopCurvesIfNecessary=false` is out of scope
- marker-specific tolerated style: `overflow` on `<marker>` is accepted and ignored
- residual typography on path-converted text groups is tolerated and ignored; `<text>/<tspan>` subtrees are skipped
- GPU core: Wang's formula, curve pre-chop/De Casteljau-related tessellation flow, stroke tessellation, fill stencil-cover, Vulkan replay

Current validation baseline:

- `Phase 1`: `41/41 PASS`
- `Phase 5`: `38/38 PASS`
- `Phase 10A`: `10/10 PASS`

## Must Keep

These files are on the critical path of the current minimal subset and should be treated as required unless a replacement is introduced.

### 1. SVG Input And Parsing

- [SkiaSvgPathLoader.cpp](E:/skia/example/SkiaSvgPathLoader.cpp)
  Raw-XML SVG traversal, style inheritance, marker catalog, shape construction, stroke/fill output generation.
- [SkSVGAttributeParser.h](E:/skia/example/ported_skia/modules/svg/include/SkSVGAttributeParser.h)
- [SkSVGAttributeParser.cpp](E:/skia/example/ported_skia/modules/svg/src/SkSVGAttributeParser.cpp)
- [SkSVGTypes.h](E:/skia/example/ported_skia/modules/svg/include/SkSVGTypes.h)
- [SkParse.cpp](E:/skia/example/ported_skia/src/utils/SkParse.cpp)
- [SkParsePath.cpp](E:/skia/example/ported_skia/src/utils/SkParsePath.cpp)
- [SkDOM.cpp](E:/skia/example/ported_skia/src/xml/SkDOM.cpp)
- [SkXMLParser.cpp](E:/skia/example/ported_skia/src/xml/SkXMLParser.cpp)

### 2. Style / Path-Effect To Shape

- [SkiaTessCapture.cpp](E:/skia/example/SkiaTessCapture.cpp)
  Converts parsed path/style into tessellation capture plans, including dash and pre-chop gates.
- [GrStyle.cpp](E:/skia/example/ported_skia/src/gpu/ganesh/GrStyle.cpp)
- [GrShape.cpp](E:/skia/example/ported_skia/src/gpu/ganesh/geometry/GrShape.cpp)
- [GrStyledShape.cpp](E:/skia/example/ported_skia/src/gpu/ganesh/geometry/GrStyledShape.cpp)
- [SkDashPath.cpp](E:/skia/example/ported_skia/src/utils/SkDashPath.cpp)

### 3. Core Tessellation / Geometry

- [GrPathUtils.cpp](E:/skia/example/ported_skia/src/gpu/ganesh/geometry/GrPathUtils.cpp)
- [PathTessellator.cpp](E:/skia/example/ported_skia/src/gpu/ganesh/tessellate/PathTessellator.cpp)
- [StrokeTessellator.cpp](E:/skia/example/ported_skia/src/gpu/ganesh/tessellate/StrokeTessellator.cpp)
- [Tessellation.cpp](E:/skia/example/ported_skia/src/gpu/tessellate/Tessellation.cpp)
- [FixedCountBufferUtils.cpp](E:/skia/example/ported_skia/src/gpu/tessellate/FixedCountBufferUtils.cpp)
- [WangsFormula.h](E:/skia/example/ported_skia/src/gpu/tessellate/WangsFormula.h)

### 4. Main Tessellation Ops

- [TessellationPathRenderer.cpp](E:/skia/example/ported_skia/src/gpu/ganesh/ops/TessellationPathRenderer.cpp)
- [PathTessellateOp.cpp](E:/skia/example/ported_skia/src/gpu/ganesh/ops/PathTessellateOp.cpp)
- [StrokeTessellateOp.cpp](E:/skia/example/ported_skia/src/gpu/ganesh/ops/StrokeTessellateOp.cpp)
- [PathStencilCoverOp.cpp](E:/skia/example/ported_skia/src/gpu/ganesh/ops/PathStencilCoverOp.cpp)
- [PathInnerTriangulateOp.cpp](E:/skia/example/ported_skia/src/gpu/ganesh/ops/PathInnerTriangulateOp.cpp)
- [GrStrokeTessellationShader.cpp](E:/skia/example/ported_skia/src/gpu/ganesh/tessellate/GrStrokeTessellationShader.cpp)

### 5. Minimal Runtime Glue

- [SkiaPathMeshPort.cpp](E:/skia/example/SkiaPathMeshPort.cpp)
- [SkiaCpuPrePrepare.cpp](E:/skia/example/SkiaCpuPrePrepare.cpp)
- [SkiaCpuOpFlushState.cpp](E:/skia/example/SkiaCpuOpFlushState.cpp)
- [SkiaCpuMeshDrawTarget.cpp](E:/skia/example/SkiaCpuMeshDrawTarget.cpp)
- [GrMeshDrawTarget.cpp](E:/skia/example/ported_skia/src/gpu/ganesh/GrMeshDrawTarget.cpp)
- [PathRenderer.cpp](E:/skia/example/ported_skia/src/gpu/ganesh/PathRenderer.cpp)
- [GrVertexChunkArray.cpp](E:/skia/example/ported_skia/src/gpu/ganesh/GrVertexChunkArray.cpp)
- [GrProgramInfo.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrProgramInfo.h)

### 6. Vulkan Upload / Replay

- [SkiaPatchVkUpload.cpp](E:/skia/example/SkiaPatchVkUpload.cpp)
- [SkiaVkBufferUtils.cpp](E:/skia/example/SkiaVkBufferUtils.cpp)
- [SkiaTessPlanVk.cpp](E:/skia/example/SkiaTessPlanVk.cpp)
- [SkiaVkTessPlanExecutor.cpp](E:/skia/example/SkiaVkTessPlanExecutor.cpp)

## Can Continue Slimming

These are still on the minimal path, but they contain structure or helpers that can be reduced further without changing the supported feature set.

### 1. Loader

- [SkiaSvgPathLoader.cpp](E:/skia/example/SkiaSvgPathLoader.cpp)
  Remaining candidates:
  - marker placement/fallback helper chain
  - marker catalog helper layering
  - shape-builder helper layering
  - style-to-output field wiring

### 2. Parser

- [SkSVGAttributeParser.cpp](E:/skia/example/ported_skia/modules/svg/src/SkSVGAttributeParser.cpp)
  Remaining candidates:
  - more direct parsing for the exact subset only
  - transform parsing cleanup
  - enum/length/paint helper flattening

### 3. Capture / Runtime Glue

- [SkiaTessCapture.cpp](E:/skia/example/SkiaTessCapture.cpp)
  Can still be reviewed for non-subset branches or duplicate capture routes.
- [GrProgramInfo.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrProgramInfo.h)
  Still a likely place to trim fields that are only useful for broader Ganesh parity, if current replay path does not consume them.
- [SkiaVkTessPlanExecutor.cpp](E:/skia/example/SkiaVkTessPlanExecutor.cpp)
  Can be reviewed for debug/testing helpers and non-subset pipeline branches.

## Already Removed Or Intentionally Out Of Scope

Do not reintroduce these unless requirements change.

### 1. SVG Advanced Feature Families

- paint servers / `fill:url(...)` / `stroke:url(...)`
- gradients
- patterns
- images
- text
- `use`
- filters / `fe*`
- mask
- clip-path full semantics
- DOM `renderNode(id)` path
- generic resource IRI plumbing

### 2. Full SVG DOM Runtime

Removed from the main path and from build usage:

- `SkSVGDOM`
- `SkSVGNode`
- `SkSVGRenderContext`
- `SkSVGShape`
- `SkSVGContainer`
- most `modules/svg/include/*` DOM node classes

Current `ported_skia/modules/svg` minimal surface is only:

- [SkSVGAttributeParser.h](E:/skia/example/ported_skia/modules/svg/include/SkSVGAttributeParser.h)
- [SkSVGTypes.h](E:/skia/example/ported_skia/modules/svg/include/SkSVGTypes.h)
- [SkSVGAttributeParser.cpp](E:/skia/example/ported_skia/modules/svg/src/SkSVGAttributeParser.cpp)

### 3. Full Ganesh Parity Work

Not a target anymore:

- full `GrDirectContext` / `GrRecordingContext` parity
- full resource/cache/context stack parity
- broad `Phase 11` exact-source convergence across Ganesh

## Keep / Slim / Delete Decision Rule

When evaluating a file, use this order:

1. If removing it would break `Phase 1`, `Phase 5`, or `Phase 10A` for the supported subset, keep it.
2. If it only supports unsupported SVG or broader Ganesh parity, delete it.
3. If it is on the supported path but mostly helper layering or duplication, slim it rather than delete it.

## Practical Next Candidates

If we continue trimming from here, highest-value next targets are:

1. [SkiaSvgPathLoader.cpp](E:/skia/example/SkiaSvgPathLoader.cpp) remaining marker helper layering
2. [SkSVGAttributeParser.cpp](E:/skia/example/ported_skia/modules/svg/src/SkSVGAttributeParser.cpp) remaining transform/enum helper layering
3. [SkiaTessCapture.cpp](E:/skia/example/SkiaTessCapture.cpp) non-essential capture branches
4. [SkiaVkTessPlanExecutor.cpp](E:/skia/example/SkiaVkTessPlanExecutor.cpp) non-essential replay helpers
