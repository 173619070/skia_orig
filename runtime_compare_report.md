# PathMeshCopiedRuntime Compare Report

## Scope

This report covers the files compiled into `PathMeshCopiedRuntime` and answers a narrower question than `Phase 11`:

- Ignore files that are already `100%` identical to upstream Skia.
- For the remaining files, determine whether the **functions, data contracts, algorithms, and control flow** still match upstream Skia behavior.

The source list comes from:

- [SkiaRuntimeSources.cmake](E:/skia/example/SkiaRuntimeSources.cmake)
- [demo/CMakeLists.txt](E:/skia/example/demo/CMakeLists.txt)

The upstream text-diff baseline comes from:

- [phase11_regression.json](E:/skia/example/build/phase11_regression/Debug/phase11_regression.json)

## Overall Verdict

`PathMeshCopiedRuntime` is **not** fully function-identical to upstream Skia after excluding the files that are already `100%` identical.

It splits into three groups:

1. **Directly ported files that still mostly preserve upstream function semantics**
2. **Directly ported files that no longer preserve full upstream semantics**
3. **Runtime bridge/shim files that do not have a 1:1 upstream source file**

The important distinction is:

- The **core tessellation algorithm files** that matter most are still largely upstream and already sit in the `IDENTICAL` bucket.
- The remaining non-identical files are mostly **minimal shells, reduced parsers, or demo-only bridge layers**.

## Quick Matrix

| File | Main functions / role | Functional consistency vs upstream | Why it differs |
| --- | --- | --- | --- |
| [ported_skia/src/gpu/ganesh/GrStyle.cpp](E:/skia/example/ported_skia/src/gpu/ganesh/GrStyle.cpp) | style keying, stroke-rec application, path-effect gating | Mostly consistent for the supported subset | Trimmed around unused Ganesh surface area, but kept logic still follows upstream for the active path |
| [ported_skia/src/gpu/ganesh/GrThreadSafeCache.cpp](E:/skia/example/ported_skia/src/gpu/ganesh/GrThreadSafeCache.cpp) | thread-safe cache bookkeeping and eviction | Mostly consistent for the used subset | Depends on reduced runtime shells around it |
| [ported_skia/src/xml/SkXMLParser.cpp](E:/skia/example/ported_skia/src/xml/SkXMLParser.cpp) | XML tokenization/parsing for SVG loading | Functionally close enough | Support-level differences, not a semantic rewrite |
| [ported_skia/src/utils/SkParsePath.cpp](E:/skia/example/ported_skia/src/utils/SkParsePath.cpp) | SVG path string parsing / serialization | Parsing direction consistent; full file not consistent | `FromSVGString(...)` stays aligned, `ToSVGString(...)` is reduced/stubbed |
| [ported_skia/src/core/SkPaint.cpp](E:/skia/example/ported_skia/src/core/SkPaint.cpp) | paint state, stroke rec, fast bounds | Partially consistent | Bound to demo compat layers instead of full upstream object graph |
| [ported_skia/modules/svg/src/SkSVGAttributeParser.cpp](E:/skia/example/ported_skia/modules/svg/src/SkSVGAttributeParser.cpp) | SVG attribute parsing for color, length, transform, style | Not function-equivalent | Reduced to the demo SVG subset; large parts of upstream syntax were removed |
| [ported_skia/modules/svg/include/SkSVGAttributeParser.h](E:/skia/example/ported_skia/modules/svg/include/SkSVGAttributeParser.h) | parser API surface | Not function-equivalent | Header now only exposes the reduced subset parser |
| [ported_skia/modules/svg/include/SkSVGTypes.h](E:/skia/example/ported_skia/modules/svg/include/SkSVGTypes.h) | SVG type/value definitions | Not function-equivalent | Many upstream SVG types and branches were physically deleted |
| [ported_skia/src/gpu/ganesh/tessellate/GrStrokeTessellationShader.cpp](E:/skia/example/ported_skia/src/gpu/ganesh/tessellate/GrStrokeTessellationShader.cpp) | stroke tessellation shader/runtime contract | Not function-equivalent | Reduced to a minimal shader shell; full upstream shader generation/runtime is gone |
| [ported_skia/src/gpu/ganesh/tessellate/GrPathTessellationShader.h](E:/skia/example/ported_skia/src/gpu/ganesh/tessellate/GrPathTessellationShader.h) | tessellation shader interface | Not function-equivalent | Kept only enough interface for the minimal runtime |
| [ported_skia/src/gpu/ganesh/tessellate/GrTessellationShader.h](E:/skia/example/ported_skia/src/gpu/ganesh/tessellate/GrTessellationShader.h) | common tessellation shader base contract | Not function-equivalent | Reduced header shell, not the full Ganesh abstraction |
| [ported_skia/src/gpu/ganesh/GrProgramInfo.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrProgramInfo.h) | program/pass metadata contract | Subset-aligned, not fully upstream | Turned into a minimal runtime shell |
| [ported_skia/src/gpu/ganesh/GrCaps.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrCaps.h) | capability contract | Subset-aligned | Only the fields/queries used by the demo remain meaningful |
| [ported_skia/src/gpu/ganesh/GrShaderCaps.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrShaderCaps.h) | shader capability contract | Subset-aligned | Reduced around the demo's shader/runtime needs |
| [ported_skia/src/gpu/ganesh/GrGeometryProcessor.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrGeometryProcessor.h) | geometry processor API | Not function-equivalent | Minimal shell rather than full upstream processor contract |
| [ported_skia/src/gpu/ganesh/GrGpuBuffer.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrGpuBuffer.h) | GPU buffer abstraction | Not function-equivalent | Narrowed to the runtime's local upload/replay needs |
| [ported_skia/src/gpu/ganesh/GrOpFlushState.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrOpFlushState.h) | op flush state contract | Not function-equivalent | CPU stand-in/minimal shell, not full Ganesh runtime semantics |
| [ported_skia/src/gpu/ganesh/GrPipeline.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrPipeline.h) | pipeline abstraction | Not function-equivalent | Reduced data shape only |
| [ported_skia/include/gpu/ganesh/GrRecordingContext.h](E:/skia/example/ported_skia/include/gpu/ganesh/GrRecordingContext.h) | recording context contract | Not function-equivalent | Minimal shell, not full upstream context behavior |
| [SkiaTessCapture.cpp](E:/skia/example/SkiaTessCapture.cpp) | CPU-side capture of Ganesh tess plans | High alignment for the supported subset | Bridge file with forced minimal-runtime decisions; no direct upstream file |
| [SkiaCpuPrePrepare.cpp](E:/skia/example/SkiaCpuPrePrepare.cpp) | CPU pre-prepare stand-in | Structural alignment only | Demo stand-in for Ganesh internals |
| [SkiaCpuMeshDrawTarget.cpp](E:/skia/example/SkiaCpuMeshDrawTarget.cpp) | CPU mesh draw target stand-in | Structural alignment only | Demo stand-in for Ganesh internals |
| [SkiaCpuOpFlushState.cpp](E:/skia/example/SkiaCpuOpFlushState.cpp) | CPU op flush state stand-in | Structural alignment only | Demo stand-in for Ganesh internals |
| [SkiaTessPlanVk.cpp](E:/skia/example/SkiaTessPlanVk.cpp) | upload captured tess plans into Vulkan GPU buffers | No direct upstream equivalent | Demo replay/upload bridge |
| [SkiaVkTessPlanExecutor.cpp](E:/skia/example/SkiaVkTessPlanExecutor.cpp) | execute captured tess passes via Vulkan | No direct upstream equivalent | Demo replay executor, not an upstream Skia file boundary |
| [SkiaPatchVkUpload.cpp](E:/skia/example/SkiaPatchVkUpload.cpp) | Vulkan upload helper for prepared patches | No direct upstream equivalent | Demo-specific upload bridge |
| [SkiaVkBufferUtils.cpp](E:/skia/example/SkiaVkBufferUtils.cpp) | Vulkan buffer helper utilities | No direct upstream equivalent | Demo-specific utility layer |
| [SkiaSvgPathLoader.cpp](E:/skia/example/SkiaSvgPathLoader.cpp) | raw-XML SVG loader into fill/stroke/path outputs | Not upstream-equivalent | Replaced full Skia SVG DOM/runtime with a minimal loader |
| [SkiaPathMeshPort.cpp](E:/skia/example/SkiaPathMeshPort.cpp) | path mesh bridge / runtime data shaping | Not upstream-equivalent | Demo bridge logic |
| [SkiaPathMeshCopied.cpp](E:/skia/example/SkiaPathMeshCopied.cpp) | demo mesh construction helpers | Not upstream-equivalent | Demo bridge logic |
| [SkiaBlenderCompat.cpp](E:/skia/example/SkiaBlenderCompat.cpp) | compat shim for blender behavior | Deliberate shim | Exists only to support the reduced runtime |
| [SkiaColorFilterCompat.cpp](E:/skia/example/SkiaColorFilterCompat.cpp) | compat shim for color filters | Deliberate shim | Exists only to support the reduced runtime |
| [SkiaDataCompat.cpp](E:/skia/example/SkiaDataCompat.cpp) | compat shim for data objects | Deliberate shim | Exists only to support the reduced runtime |
| [SkiaFlattenableCompat.cpp](E:/skia/example/SkiaFlattenableCompat.cpp) | compat shim for flattenables | Deliberate shim | Exists only to support the reduced runtime |
| [SkiaImageFilterCompat.cpp](E:/skia/example/SkiaImageFilterCompat.cpp) | compat shim for image filters | Deliberate shim | Exists only to support the reduced runtime |
| [SkiaMaskFilterCompat.cpp](E:/skia/example/SkiaMaskFilterCompat.cpp) | compat shim for mask filters | Deliberate shim | Exists only to support the reduced runtime |
| [SkiaPathEffectCompat.cpp](E:/skia/example/SkiaPathEffectCompat.cpp) | compat shim for path effects | Deliberate shim | Exists only to support the reduced runtime |
| [SkiaPathOpsCompat.cpp](E:/skia/example/SkiaPathOpsCompat.cpp) | compat shim for path ops | Deliberate shim | Exists only to support the reduced runtime |
| [SkiaShaderCompat.cpp](E:/skia/example/SkiaShaderCompat.cpp) | compat shim for shaders | Deliberate shim | Exists only to support the reduced runtime |
| [SkiaSurfacePropsCompat.cpp](E:/skia/example/SkiaSurfacePropsCompat.cpp) | compat shim for surface props | Deliberate shim | Exists only to support the reduced runtime |

## A. Non-Identical Ported `.cpp` Files In `PathMeshCopiedRuntime`

These files are compiled into `PathMeshCopiedRuntime`, have upstream counterparts, and are **not** `100%` identical.

### 1. Functions Mostly Consistent With Upstream For The Supported Runtime

- [ported_skia/src/gpu/ganesh/GrStyle.cpp](E:/skia/example/ported_skia/src/gpu/ganesh/GrStyle.cpp)
  Verdict: **Mostly consistent for the supported subset**
  Notes:
  - The retained logic for dash metadata, key generation, stroke-rec application, and path-effect gating still follows upstream structure closely.
  - This file has been trimmed, but the kept functions still behave like upstream for the subset the runtime actually uses.

- [ported_skia/src/gpu/ganesh/GrThreadSafeCache.cpp](E:/skia/example/ported_skia/src/gpu/ganesh/GrThreadSafeCache.cpp)
  Verdict: **Mostly consistent for the used subset**
  Notes:
  - The implementation still follows upstream cache bookkeeping and LRU/ref-dropping structure.
  - The differences are mainly driven by minimal-shell dependencies around the Ganesh runtime.

- [ported_skia/src/xml/SkXMLParser.cpp](E:/skia/example/ported_skia/src/xml/SkXMLParser.cpp)
  Verdict: **Functionally close enough to upstream for XML parsing**
  Notes:
  - The parser still performs the same XML parsing role for the demo loader.
  - Differences are implementation/support-level, not a wholesale semantic rewrite.

### 2. Only Partially Consistent With Upstream

- [ported_skia/src/core/SkPaint.cpp](E:/skia/example/ported_skia/src/core/SkPaint.cpp)
  Verdict: **Partially consistent**
  Notes:
  - Core paint state behavior remains Skia-like.
  - The file is now tied to demo compat layers such as `SkiaMaskFilterCompat`, `SkiaColorFilterCompat`, `SkiaBlenderCompat`, and related reduced runtime objects.
  - So this is no longer full upstream `SkPaint` semantics; it is only aligned for the retained runtime subset.

- [ported_skia/src/utils/SkParsePath.cpp](E:/skia/example/ported_skia/src/utils/SkParsePath.cpp)
  Verdict: **Input parsing is consistent; full file semantics are not**
  Notes:
  - `FromSVGString(...)` remains effectively upstream-like and is still the important part for the current demo.
  - `ToSVGString(...)` is intentionally stubbed out in the demo subset.
  - That means the file is not fully equivalent to upstream, even though the path parsing direction is still aligned.

### 3. No Longer Function-Equivalent To Upstream

- [ported_skia/modules/svg/src/SkSVGAttributeParser.cpp](E:/skia/example/ported_skia/modules/svg/src/SkSVGAttributeParser.cpp)
  Verdict: **Not function-equivalent to upstream**
  Notes:
  - This parser was deliberately reduced to the demo SVG subset.
  - It now only supports the retained subset of color syntax, length units, transform parsing, and style parsing.
  - Upstream SVG parser behavior is broader and materially different.

- [ported_skia/src/gpu/ganesh/tessellate/GrStrokeTessellationShader.cpp](E:/skia/example/ported_skia/src/gpu/ganesh/tessellate/GrStrokeTessellationShader.cpp)
  Verdict: **Not function-equivalent to upstream**
  Notes:
  - This file has been reduced to a minimal shader shell that preserves layout and attribute contracts.
  - Upstream shader code generation, program implementation, and full GPU behavior are not present.
  - This is no longer “upstream code with unused parts removed”; it is a reduced runtime placeholder.

## B. Non-Identical Ported Headers Used By `PathMeshCopiedRuntime`

These are included by the runtime and affect behavior, but are no longer text-identical to upstream.

### 1. Headers That Still Largely Preserve Upstream Data Contracts

- [ported_skia/src/gpu/ganesh/GrStyle.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrStyle.h)
- [ported_skia/src/gpu/ganesh/GrProgramInfo.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrProgramInfo.h)
- [ported_skia/src/gpu/ganesh/GrShaderCaps.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrShaderCaps.h)
- [ported_skia/src/gpu/ganesh/GrCaps.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrCaps.h)

Verdict: **Subset-aligned, not fully upstream**

These files mostly preserve the fields and decisions the runtime depends on, but they are no longer full upstream Ganesh objects.

### 2. Headers That Are Clearly Minimal Runtime Shells

- [ported_skia/src/gpu/ganesh/GrGeometryProcessor.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrGeometryProcessor.h)
- [ported_skia/src/gpu/ganesh/GrGpuBuffer.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrGpuBuffer.h)
- [ported_skia/src/gpu/ganesh/GrOpFlushState.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrOpFlushState.h)
- [ported_skia/src/gpu/ganesh/GrPipeline.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrPipeline.h)
- [ported_skia/src/gpu/ganesh/GrRenderTargetProxy.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrRenderTargetProxy.h)
- [ported_skia/src/gpu/ganesh/GrResourceProvider.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrResourceProvider.h)
- [ported_skia/src/gpu/ganesh/GrSurfaceProxy.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrSurfaceProxy.h)
- [ported_skia/src/gpu/ganesh/GrSurfaceProxyView.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrSurfaceProxyView.h)
- [ported_skia/src/gpu/ganesh/SurfaceDrawContext.h](E:/skia/example/ported_skia/src/gpu/ganesh/SurfaceDrawContext.h)
- [ported_skia/src/gpu/ganesh/tessellate/GrPathTessellationShader.h](E:/skia/example/ported_skia/src/gpu/ganesh/tessellate/GrPathTessellationShader.h)
- [ported_skia/src/gpu/ganesh/tessellate/GrTessellationShader.h](E:/skia/example/ported_skia/src/gpu/ganesh/tessellate/GrTessellationShader.h)
- [ported_skia/include/gpu/ganesh/GrRecordingContext.h](E:/skia/example/ported_skia/include/gpu/ganesh/GrRecordingContext.h)
- [ported_skia/include/private/gpu/ganesh/GrTypesPriv.h](E:/skia/example/ported_skia/include/private/gpu/ganesh/GrTypesPriv.h)

Verdict: **Not fully function-equivalent to upstream**

These headers keep enough shape/layout/API surface for the minimal runtime, but they do not preserve the full original Ganesh abstraction.

### 3. Headers That Are Reduced SVG-Subset Definitions

- [ported_skia/modules/svg/include/SkSVGAttributeParser.h](E:/skia/example/ported_skia/modules/svg/include/SkSVGAttributeParser.h)
- [ported_skia/modules/svg/include/SkSVGTypes.h](E:/skia/example/ported_skia/modules/svg/include/SkSVGTypes.h)

Verdict: **Not function-equivalent to upstream**

These are intentionally narrowed to the supported SVG subset and cannot be treated as upstream-equivalent files.

## C. Runtime Files With No 1:1 Upstream Source File

These files are part of `PathMeshCopiedRuntime`, but they are not direct upstream Skia files, so they cannot be judged as “100% same” in the file-to-file sense.

### 1. High Alignment To Upstream Decisions For The Supported Subset

- [SkiaTessCapture.cpp](E:/skia/example/SkiaTessCapture.cpp)
  Verdict: **High alignment for supported tessellation capture**
  Notes:
  - It mirrors upstream Ganesh op selection and program/layout capture for the supported subset.
  - It is still not identical to upstream because it is a CPU-side capture bridge with forced minimal-runtime decisions.

- [SkiaCpuPrePrepare.cpp](E:/skia/example/SkiaCpuPrePrepare.cpp)
- [SkiaCpuMeshDrawTarget.cpp](E:/skia/example/SkiaCpuMeshDrawTarget.cpp)
- [SkiaCpuOpFlushState.cpp](E:/skia/example/SkiaCpuOpFlushState.cpp)
  Verdict: **Structural alignment only**
  Notes:
  - These are CPU stand-ins for Ganesh objects.
  - They preserve enough object shape and data flow for the retained tessellation pipeline, but they are not upstream runtime semantics.

### 2. Vulkan Replay/Upload Bridge Files

- [SkiaTessPlanVk.cpp](E:/skia/example/SkiaTessPlanVk.cpp)
- [SkiaVkTessPlanExecutor.cpp](E:/skia/example/SkiaVkTessPlanExecutor.cpp)
- [SkiaPatchVkUpload.cpp](E:/skia/example/SkiaPatchVkUpload.cpp)
- [SkiaVkBufferUtils.cpp](E:/skia/example/SkiaVkBufferUtils.cpp)

Verdict: **No direct upstream equivalent**

Notes:
- These files replay captured tessellation plans into a demo Vulkan path.
- Upstream Skia does not have the same “capture plan -> upload -> replay” file boundary in this form.
- They are judged by whether they preserve captured layout/program meaning, not by file identity.

### 3. SVG Input Bridge Files

- [SkiaSvgPathLoader.cpp](E:/skia/example/SkiaSvgPathLoader.cpp)
- [SkiaPathMeshPort.cpp](E:/skia/example/SkiaPathMeshPort.cpp)
- [SkiaPathMeshCopied.cpp](E:/skia/example/SkiaPathMeshCopied.cpp)

Verdict: **Not upstream-equivalent**

Notes:
- `SkiaSvgPathLoader.cpp` replaced full upstream SVG DOM/runtime with a raw-XML minimal-subset loader.
- These files are demo bridge logic, not direct Skia files.

### 4. Compat Files

- [SkiaBlenderCompat.cpp](E:/skia/example/SkiaBlenderCompat.cpp)
- [SkiaColorFilterCompat.cpp](E:/skia/example/SkiaColorFilterCompat.cpp)
- [SkiaDataCompat.cpp](E:/skia/example/SkiaDataCompat.cpp)
- [SkiaFlattenableCompat.cpp](E:/skia/example/SkiaFlattenableCompat.cpp)
- [SkiaImageFilterCompat.cpp](E:/skia/example/SkiaImageFilterCompat.cpp)
- [SkiaMaskFilterCompat.cpp](E:/skia/example/SkiaMaskFilterCompat.cpp)
- [SkiaPathEffectCompat.cpp](E:/skia/example/SkiaPathEffectCompat.cpp)
- [SkiaPathOpsCompat.cpp](E:/skia/example/SkiaPathOpsCompat.cpp)
- [SkiaShaderCompat.cpp](E:/skia/example/SkiaShaderCompat.cpp)
- [SkiaSurfacePropsCompat.cpp](E:/skia/example/SkiaSurfacePropsCompat.cpp)

Verdict: **Deliberate demo shims**

These are not upstream files and are not intended to be function-identical to upstream Skia. Their role is only to hold enough compatibility behavior for the current runtime.

## Practical Conclusion

For `PathMeshCopiedRuntime`, after removing the files that are already `100%` identical to upstream:

- **Still functionally close to upstream**
  - `GrStyle.cpp`
  - `GrThreadSafeCache.cpp`
  - `SkXMLParser.cpp`
  - the parsing half of `SkParsePath.cpp`

- **Only aligned for the supported subset**
  - `SkPaint.cpp`
  - many Ganesh shell headers such as `GrProgramInfo.h`, `GrCaps.h`, `GrStyle.h`
  - `SkiaTessCapture.cpp`
  - CPU Ganesh stand-ins such as `SkiaCpuPrePrepare.cpp`, `SkiaCpuMeshDrawTarget.cpp`, `SkiaCpuOpFlushState.cpp`

- **No longer function-equivalent to upstream**
  - `SkSVGAttributeParser.cpp`
  - `SkSVGAttributeParser.h`
  - `SkSVGTypes.h`
  - `GrStrokeTessellationShader.cpp`
  - `GrPathTessellationShader.h`
  - `GrTessellationShader.h`
  - `SkiaSvgPathLoader.cpp`
  - Vulkan replay/upload bridge files
  - all compat files

## Bottom Line

If the standard is:

> “After trimming, the code that remains should still be the same as upstream Skia”

then `PathMeshCopiedRuntime` does **not** satisfy that standard as a whole.

It does contain a large upstream-identical core, but once you exclude those `IDENTICAL` files, the remaining runtime is mostly:

- subset-preserving shells,
- reduced parsers,
- compatibility adapters,
- or demo-specific bridge code.

That is why the most accurate statement is:

- **The retained tessellation core is still highly upstream-derived**
- **The non-identical portion of `PathMeshCopiedRuntime` is not fully function-identical to upstream Skia**

## Latest Shrink Status

### Group 3: Compat Layer

Status: **Closed for now**

This group has already been reduced to the point where further splitting would mostly add indirection without making the runtime meaningfully easier to understand.

Files that were still worth organizing have already been cleaned up:

- [SkiaColorFilterCompat.cpp](E:/skia/example/SkiaColorFilterCompat.cpp)
- [SkiaImageFilterCompat.cpp](E:/skia/example/SkiaImageFilterCompat.cpp)
- [SkiaShaderCompat.cpp](E:/skia/example/SkiaShaderCompat.cpp)
- [SkiaPathEffectCompat.cpp](E:/skia/example/SkiaPathEffectCompat.cpp)
- [SkiaMaskFilterCompat.cpp](E:/skia/example/SkiaMaskFilterCompat.cpp)
- [SkiaDataCompat.cpp](E:/skia/example/SkiaDataCompat.cpp)
- [SkiaSurfacePropsCompat.cpp](E:/skia/example/SkiaSurfacePropsCompat.cpp)
- [SkiaCompatInternal.h](E:/skia/example/SkiaCompatInternal.h)

Compat files that remain intentionally tiny and are **not worth further shrinking right now**:

- [SkiaFlattenableCompat.cpp](E:/skia/example/SkiaFlattenableCompat.cpp)
- [SkiaBlenderCompat.cpp](E:/skia/example/SkiaBlenderCompat.cpp)

Current conclusion:

- Group 3 is no longer a priority.
- The remaining compat files are already thin enough that further edits would mostly increase wrapper noise.

### Group 4: Minimal Ganesh Shell Headers

Status: **Partially completed**

This group has already had a first real cleanup pass, focused on organization-only edits that preserve the current runtime contract.

Files already cleaned in Group 4:

- [ported_skia/src/gpu/ganesh/GrProgramInfo.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrProgramInfo.h)
  - sample-count resolution split into smaller helpers
  - stencil enable decision split into private helpers
  - proxy visitation now routes through `pipeline()`
- [ported_skia/src/gpu/ganesh/GrCaps.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrCaps.h)
  - clamp logic and fallback color-type return paths split into small helpers
- [ported_skia/src/gpu/ganesh/GrShaderCaps.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrShaderCaps.h)
  - added the minimal accessors/setters now used by runtime code
- [ported_skia/src/gpu/ganesh/GrGeometryProcessor.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrGeometryProcessor.h)
  - vertex/instance attribute setup and count accessors cleaned up

Direct call sites updated to match these header cleanups:

- [SkiaCpuPrePrepare.cpp](E:/skia/example/SkiaCpuPrePrepare.cpp)
- [SkiaTessCapture.cpp](E:/skia/example/SkiaTessCapture.cpp)

Current conclusion:

- Group 4 is **not finished**, but the most obvious low-risk organization-layer cleanup has already been done.
- The remaining work in this group should stay conservative, because these headers define data contracts used across the runtime.

### Current Validation State

After the latest Group 3 and Group 4 cleanup passes, the fixed validation set is still green:

- [phase1_regression_summary.md](E:/skia/example/build/phase1_regression/Debug/phase1_regression_summary.md) `41/41 PASS`
- [phase5_regression_summary.md](E:/skia/example/build/phase5_regression/Debug/phase5_regression_summary.md) `38/38 PASS`
- [phase10a_regression_summary.md](E:/skia/example/build/phase10a_regression/Debug/phase10a_regression_summary.md) `10/10 PASS`

## What Still Needs Shrinking

### Highest Value To Continue Shrinking

These are the best remaining targets if the goal is to make `PathMeshCopiedRuntime` smaller and easier to read without disturbing the already-validated tessellation core.

| Priority | Area | Files | Why this is still worth shrinking |
| --- | --- | --- | --- |
| 1 | Vulkan replay/upload bridge | [SkiaVkTessPlanExecutor.cpp](E:/skia/example/SkiaVkTessPlanExecutor.cpp), [SkiaTessPlanVk.cpp](E:/skia/example/SkiaTessPlanVk.cpp), [SkiaPatchVkUpload.cpp](E:/skia/example/SkiaPatchVkUpload.cpp), [SkiaVkBufferUtils.cpp](E:/skia/example/SkiaVkBufferUtils.cpp) | These files have no upstream 1:1 contract to preserve, and they still contain runtime organization logic that can be simplified further. |
| 2 | CPU Ganesh stand-ins | [SkiaCpuPrePrepare.cpp](E:/skia/example/SkiaCpuPrePrepare.cpp), [SkiaCpuMeshDrawTarget.cpp](E:/skia/example/SkiaCpuMeshDrawTarget.cpp), [SkiaCpuOpFlushState.cpp](E:/skia/example/SkiaCpuOpFlushState.cpp) | These are structural adapters only. Further slimming mostly affects readability, not upstream fidelity. |
| 3 | Minimal Ganesh shell headers | [ported_skia/src/gpu/ganesh/GrGpuBuffer.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrGpuBuffer.h), [ported_skia/src/gpu/ganesh/GrOpFlushState.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrOpFlushState.h), [ported_skia/src/gpu/ganesh/GrPipeline.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrPipeline.h), [ported_skia/include/gpu/ganesh/GrRecordingContext.h](E:/skia/example/ported_skia/include/gpu/ganesh/GrRecordingContext.h) | Group 4 has already started. These are the most obvious remaining shell headers if more conservative cleanup is still desired. |

### Medium Value To Continue Shrinking

| Area | Files | Notes |
| --- | --- | --- |
| Demo bridge logic | [SkiaPathMeshPort.cpp](E:/skia/example/SkiaPathMeshPort.cpp), [SkiaPathMeshCopied.cpp](E:/skia/example/SkiaPathMeshCopied.cpp) | Worth shrinking only after runtime replay/upload stabilizes, because these are glue files and not the main size driver. |
| Capture bridge organization | [SkiaTessCapture.cpp](E:/skia/example/SkiaTessCapture.cpp) | Still not upstream-identical, but it is already close to the supported flow; further edits are mainly organizational. |
| Remaining Group 4 header polish | [ported_skia/src/gpu/ganesh/GrProgramInfo.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrProgramInfo.h), [ported_skia/src/gpu/ganesh/GrCaps.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrCaps.h), [ported_skia/src/gpu/ganesh/GrShaderCaps.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrShaderCaps.h), [ported_skia/src/gpu/ganesh/GrGeometryProcessor.h](E:/skia/example/ported_skia/src/gpu/ganesh/GrGeometryProcessor.h) | Possible, but now mostly small follow-up cleanup rather than large readability wins. |

### Low Value / Not Recommended Right Now

These files either preserve upstream semantics relatively well already, or further shrinking would mostly increase drift from upstream without much readability payoff.

| Area | Files | Why not prioritize |
| --- | --- | --- |
| Still-close upstream ports | [ported_skia/src/gpu/ganesh/GrStyle.cpp](E:/skia/example/ported_skia/src/gpu/ganesh/GrStyle.cpp), [ported_skia/src/gpu/ganesh/GrThreadSafeCache.cpp](E:/skia/example/ported_skia/src/gpu/ganesh/GrThreadSafeCache.cpp), [ported_skia/src/xml/SkXMLParser.cpp](E:/skia/example/ported_skia/src/xml/SkXMLParser.cpp) | These are among the few non-identical files that still largely behave like upstream. More shrinking risks needless semantic drift. |
| Partial but valuable upstream behavior | [ported_skia/src/core/SkPaint.cpp](E:/skia/example/ported_skia/src/core/SkPaint.cpp), [ported_skia/src/utils/SkParsePath.cpp](E:/skia/example/ported_skia/src/utils/SkParsePath.cpp) | These still carry useful upstream behavior and are easy to destabilize. |
| SVG subset parser | [ported_skia/modules/svg/src/SkSVGAttributeParser.cpp](E:/skia/example/ported_skia/modules/svg/src/SkSVGAttributeParser.cpp), [ported_skia/modules/svg/include/SkSVGAttributeParser.h](E:/skia/example/ported_skia/modules/svg/include/SkSVGAttributeParser.h), [ported_skia/modules/svg/include/SkSVGTypes.h](E:/skia/example/ported_skia/modules/svg/include/SkSVGTypes.h) | Already heavily reduced to the minimal subset. Further shrinking has low payoff and higher compatibility risk. |
| Nearly-finished compat shims | [SkiaFlattenableCompat.cpp](E:/skia/example/SkiaFlattenableCompat.cpp), [SkiaBlenderCompat.cpp](E:/skia/example/SkiaBlenderCompat.cpp), [SkiaSurfacePropsCompat.cpp](E:/skia/example/SkiaSurfacePropsCompat.cpp) | Group 3 is effectively complete. These files are already thin enough that extra refactoring would mostly add ceremony. |

## Validation To Run After Each Shrink Pass

For the current demo-focused runtime, the useful validation set is:

| Validation | What it proves | When it is mandatory |
| --- | --- | --- |
| [Phase 1](E:/skia/example/build/phase1_regression/Debug/phase1_regression_summary.md) | SVG loader/direct-vs-legacy path and plan stability | Mandatory after touching SVG input, capture inputs, plan fields, or path output structs |
| [Phase 5](E:/skia/example/build/phase5_regression/Debug/phase5_regression_summary.md) | Main runtime semantics: renderer, capture, route/layout, marker, `spaces.svg` | Mandatory after touching runtime flow, Ganesh shells, or capture/executor logic |
| [Phase 10A](E:/skia/example/build/phase10a_regression/Debug/phase10a_regression_summary.md) | GPU upload / probe / oracle correctness | Mandatory after touching Vulkan upload, replay, program/layout, or pass execution |
| Live demo smoke test | End-to-end rendering sanity in the real wx/Vulkan app | Mandatory after touching executor, upload, or demo/runtime wiring |

### Practical Validation Matrix

| Changed area | Run Phase 1 | Run Phase 5 | Run Phase 10A | Run live demo |
| --- | --- | --- | --- | --- |
| SVG parser / loader | Yes | Yes | Usually yes | Recommended |
| `SkiaTessCapture.cpp` / CPU stand-ins | Optional | Yes | Yes | Recommended |
| `SkiaVkTessPlanExecutor.cpp` / `SkiaTessPlanVk.cpp` / `SkiaPatchVkUpload.cpp` | No | Yes | Yes | Yes |
| Ganesh shell headers | Optional | Yes | Yes | Recommended |
| Compat files | Usually no | Yes | Optional | Optional |

### Recommended Working Order

If the goal is to keep shrinking without losing control of behavior, the best order is:

1. Continue with Vulkan replay/upload files
2. Then trim CPU Ganesh stand-ins
3. Then simplify compat files
4. Only after that, touch minimal Ganesh shell headers again

This ordering keeps the high-value readability wins first while minimizing the chance of re-breaking the validated SVG/tessellation core.
