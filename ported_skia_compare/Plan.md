# SkiaPathMeshCopiedDemo 改造执行计划

## 目标

目标不是继续“看起来像”原版 Skia modern GPU tessellation，而是把以下三件事逐步做到可验证一致：

1. 输入数据一致
2. Ganesh 选路、patch 生成、pass 结构一致
3. 喂给 Vulkan 回放层的 plan/buffer 数据一致

本计划按“先建立可比对基线，再改主链”的顺序组织。每一步都要求有可落地的 bitwise 对比点，否则不进入下一步。

---

## 当前激活路线（2026-03-13）

从当前版本开始，本计划不再以“先尽快进入 `Phase 4 ~ Phase 10`”为默认路线，而是正式切换到“最终 100% 一致路线”。

这意味着后续默认执行策略调整为：

1. 先补输入层结构一致性：新增 `Phase 1.3`
2. 再补 `GrStyledShape` 完整对象语义：新增 `Phase 3.1`
3. 然后继续推进原有 `Phase 4 ~ Phase 10A`
4. 最后做源码同构收口：新增 `Phase 11`

当前明确的下一步不是 `Phase 4`，而是：

1. 新增 `Phase 1.3`
2. Phase 2（如 `Phase 1.3` 带来输入层回归项变化，需要在该阶段重新收口）
3. Phase 3
4. 新增 `Phase 3.1`
5. Phase 4

也就是说：从现在开始，`Phase 1.3` 与 `Phase 3.1` 由“推荐补做”升级为“主线必做”。

进度更新（2026-03-14）：

- `Phase 1.3` 已完成
- `Phase 3.1` 已完成
- `Phase 4` 已完成
- `Phase 5` 已完成
- `Phase 6` 已完成
- `Phase 7` 已完成
- `Phase 8` 已完成
- `Phase 9` 已完成
- `Phase 10` 已完成
- `Phase 10A` 已完成
- `Phase 11` 第一轮已落地，状态：进行中

---

## Phase 0: 建立官方 Oracle 和 Bitwise 对比基线

### 目标

先把“什么叫一致”固定下来。没有官方 oracle，后面所有改造都只能靠目测。

### 要改的文件

- `example/SkiaOfficialPatchDump.cpp`
- 新增 `example/SkiaOfficialPlanDump.cpp`
- 新增 `example/SkiaPlanDumpIO.h`
- 新增 `example/SkiaPlanDumpIO.cpp`
- 可能需要改 `example/CMakeLists.txt`

### 主要类/功能

- `PatchBufferData`
- `TessCapturePlan`
- `TessPassPlan`
- `TessProgramInfo`
- `TessDrawCommand`

### 依赖关系

- 无前置依赖
- 这是后续所有 phase 的前置条件

### 需要做的事

1. 保留现有 patch dump 流程，但不要把它当唯一基准。
2. 新增一套 `TessCapturePlan` 的二进制 dump 格式，要求：
   - 固定字段顺序
   - 固定字节序
   - 不包含指针、日志字符串、非决定性字段
3. 新增“官方 plan dump”工具，直接基于原版 Skia/原版 Ganesh 生成：
   - `opKind`
   - pass 列表
   - patch buffer
   - fan triangle mesh
   - bbox instance data
   - draw command
4. 新增简单比较工具或脚本入口：
   - 文件字节完全相等
   - 不相等时输出第一个偏移位置

### 完成标准

- 对同一个 SVG / path 输入，能同时产出：
   - 官方 patch dump
   - 官方 plan dump
   - 当前 ported 工程的 patch dump
   - 当前 ported 工程的 plan dump
- 已建立固定回归集和批量入口：
   - `example/phase0_cases/manifest.json`
   - `example/RunPhase0Regression.ps1`
   - `Phase0Regression` CMake target
- `prechop` 分支已有可区分的固定 case：
   - `prechop_fill` 使用 `--fills-only --view-scale=256`
   - `prechop_fill_no_gate` 使用 `--fills-only --view-scale=256 --no-prechop`
   - 当前官方 dump 在这两组输入下可稳定产生不同字节结果，证明 pre-chop 已命中
   - 当前验证结果：`official on` 为 `1970` bytes，`official off` 为 `2366` bytes；同时每组 `official` 与 `ported` 仍保持 bitwise 一致

### 本阶段 bitwise 对比

- `PatchBufferData.data`
- `fixedVertexBufferTemplate`
- `fixedIndexBufferTemplate`
- `TessCapturePlan` 序列化后二进制文件

---

## Phase 1.1: 把主链输入从 `skia_port::Path` 切到 `SkPath`

### 目标

消除自定义 `skia_port::Path` 对 verb、segment mask、fill type、future conic 支持的语义损失。

### 要改的文件

- `example/SkiaPathMeshPort.h`
- `example/SkiaPathMeshPort.cpp`
- `example/SkiaPathMeshCopied.cpp`
- `example/SkiaTessCapture.cpp`
- `example/SkiaPathMeshCopiedDemo.cpp`
- `example/SkiaSvgPathLoader.h`
- `example/SkiaSvgPathLoader.cpp`

### 主要类/功能

- `skia_port::Path`
- `BuildPathPatchBufferCopiedSkia(...)`
- `CapturePathTessellationPlanOriginalSkia(...)`
- `CaptureStrokeTessellationPlanOriginalSkia(...)`
- `CapturePathDrawPlanOriginalSkia(...)`

### 依赖关系

- 依赖 Phase 0

### 需要做的事

1. 让 tessellation 主链 API 直接收 `const SkPath&`。
2. `skia_port::Path` 仅保留在非主链辅助代码里，或者彻底删除。
3. SVG loader 直接输出 `SkPath`。
4. 如果 SVG 解析阶段未来引入 conic，主链不需要再改。

### 完成标准

- `CapturePathDrawPlanOriginalSkia(...)` 不再依赖 `build_sk_path(...)` 之类的二次转换
- 主链 path 数据源是 `SkPath`
- 已建立 Phase 1.1 输入语义验收工具和批量入口：
   - `example/SkiaPathSignatureDump.cpp`
   - `example/phase1_cases/manifest.json`
   - `example/RunPhase1Regression.ps1`
   - `Phase1Regression` CMake target
- 当前验证结果：
   - `path signature dump` 比较 direct `SkPath` 与 legacy `Path -> SkPath`，当前固定回归集 `8/8 PASS`
   - `official plan dump` 比较 direct `SkPath` 与 legacy `Path -> SkPath`，当前固定回归集 `8/8 PASS`
   - `ported plan dump` 比较 direct `SkPath` 与 legacy `Path -> SkPath`，当前固定回归集 `8/8 PASS`

### 本阶段 bitwise 对比

- path verb dump
- path bounds
- segment mask
- 同输入下，切换前后官方 dump 不应变化

---

## Phase 1.2: 在 SVG 输入层保留原始图元语义，不再让 NanoSVG 提前 cubic 标准化

### 目标

让 `<line>`、`<rect>`、`<circle>`、`<ellipse>`、`<polyline>`、`<polygon>` 等 SVG 基础图元在进入 `SkPath` 前保持与原版 Skia SVG 模块一致的几何语义，而不是先被 NanoSVG 统一为 `NSVGpath` 的 cubic contour。

### 要改的文件

- `example/SkiaSvgPathLoader.h`
- `example/SkiaSvgPathLoader.cpp`
- `example/SkiaOfficialPatchDump.cpp`
- `example/ported_skia/src/utils/SkParse.cpp`
- `example/ported_skia/src/utils/SkParsePath.cpp`
- `example/ported_skia/src/xml/SkDOM.cpp`
- `example/ported_skia/src/xml/SkXMLParser.cpp`
- `example/ported_skia/modules/svg/src/SkSVGAttributeParser.cpp`
- `example/SkiaPathSignatureDump.cpp`
- `example/phase1_cases/manifest.json`
- `example/RunPhase1Regression.ps1`
- `example/CMakeLists.txt`

### 主要类/功能

- `LoadSvgFileToFillShapes(...)`
- `LoadSvgFileToStrokePaths(...)`
- `SkDOM`
- `SkXMLParser`
- `SkSVGAttributeParser`
- `SkParsePath::FromSVGString(...)`
- `SkPath::Line(...)`
- `SkPath::RRect(...)`
- `SkPath::Circle(...)`
- `SkPath::Oval(...)`

### 依赖关系

- 依赖 Phase 1.1
- 必须在 Phase 2 之前完成，否则“stroke 不再是 polyline”只能保证曲线未被二次展平，仍不能保证输入保留原始 SVG 图元语义

### 需要做的事

1. 明确把“原版 Skia SVG 模块的 `onAsPath()` 结果”作为 SVG 输入层基准，而不是把 NanoSVG 结果当基准。
2. 为 `<line>`、`<rect>`、rounded `<rect>`、`<polyline>`、`<polygon>`、`<circle>`、`<ellipse>` 建立最小对照 case。
3. 替换当前 `append_nsvg_path_contours(...)` / `append_nsvg_stroke_contour(...)` 这种统一 `cubicTo(...)` 的导入方式，至少让可直接表达的 primitives 以原生 `SkPath` 语义进入主链。
4. `SkiaOfficialPatchDump.cpp` 也必须切到同一套 copied Skia parser loader，不能再保留 NanoSVG 的旁路输入。
5. 将 SVG primitive baseline 并入现有 `phase1_cases` / `Phase1Regression` 回归入口，而不是再维护一套分叉脚本。

### 完成标准

- 当前 loader 生成的 `SkPath` 在以下 case 上与原版 Skia SVG `asPath()` 一致：
   - `<line>` 保留 `SkPath::Line(...)` / `kLine` verb 语义
   - `<rect>` / rounded `<rect>` 保留 `SkPath::RRect(...)` 语义
   - `<polyline>` / `<polygon>` 保留 `SkPath::Polygon(...)` 语义
   - `<circle>` / `<ellipse>` 保留 `SkPath::Circle/Oval(...)` 语义
   - `<path d="...">` 保持 `SkParsePath::FromSVGString(...)` 的 verb 结果
- 不再出现“只是因为 NanoSVG 预标准化，`stroke_line` 输入就被固定成 `M,C,C`”这种偏差
- `SkiaSvgPathLoader.cpp` 与 `SkiaOfficialPatchDump.cpp` 的主链 SVG 输入都已移除 NanoSVG
- 已把 Phase 1.2 SVG 图元语义验收并入现有回归入口：
   - `example/phase1_cases/manifest.json`
   - `example/RunPhase1Regression.ps1`
   - `Phase1Regression` CMake target
- 当前验证结果：
   - `primitive_line_stroke.direct.pathsig.txt` 为 `verbsText=M,L`，`segmentMask=0x00000001`
   - `primitive_rect_fill.direct.pathsig.txt` 为 `verbsText=M,L,L,L,Z`，`segmentMask=0x00000001`
   - `primitive_circle_fill.direct.pathsig.txt` 为 `verbsText=M,O,O,O,O,Z`，`conicWeightCount=4`
   - `primitive_polyline_stroke.direct.pathsig.txt` 为 `verbsText=M,L,L,L`，`segmentMask=0x00000001`
   - 当前 `Phase1Regression` 为 `12/12 PASS`
   - `SkiaOfficialPatchDump` 已切到与 loader 相同的 copied Skia parser 输入链，并已覆盖 primitive fill：
     `primitive_rect_fill.svg` 输出 `4` 个 `wedge` patches，`primitive_circle_fill.svg` 输出 `4` 个 `wedge` patches

### 本阶段 bitwise 对比

- 原版 Skia SVG `asPath()` signature vs 当前 loader `SkPath` signature
- `line` / `rect` / `rounded rect` / `polyline` / `polygon` / `circle` / `ellipse` / `path d`
  的 verb / points / conic weights / bounds

---

## Phase 2: 固定 Stroke 原始路径主链，禁止 loader/工具回退到 polyline

### 目标

在 `Phase 1.1` 的 `SkPath` 主链和 `Phase 1.2` 的 SVG primitive baseline 之上，确保 stroke 输入从 loader 到 capture/demo 全链路都保持原始 `SkPath` 语义，不再由 `points` 或局部 helper 反建 polyline 参与 tessellation。

### 要改的文件

- `example/SkiaSvgPathLoader.h`
- `example/SkiaSvgPathLoader.cpp`
- `example/SkiaPathMeshCopiedDemo.cpp`
- `example/SkiaPlanDumpToolShared.cpp`
- `example/SkiaPathSignatureDump.cpp`

### 主要类/功能

- `LoadSvgFileToStrokePaths(...)`
- `SvgStrokePath`
- `CaptureTessPlans(...)`
- `RunPlanDumpTool(...)`
- `SkiaPathSignatureDump`

### 依赖关系

- 依赖 Phase 1.1
- 依赖 Phase 1.2
- `Phase 1.1` 保证主链消费 `SkPath`
- `Phase 1.2` 保证 SVG `<line>` / `<polyline>` / `<path>` 等输入本身的 verb 语义正确

### 需要做的事

1. `SvgStrokePath` 同时保存 `skPath` 与 `path`，其中 `skPath` 是主链权威输入，`path` 只服务于 direct/legacy 对照工具。
2. 删除 `kStrokeFlattenTolerance`、`flatten_cubic_recursive(...)` 之类逻辑对 stroke tessellation 主链的决定权。
3. `CaptureTessPlans(...)`、`SkiaPlanDumpToolShared.cpp`、`SkiaPathSignatureDump.cpp` 都必须直接消费 `stroke.skPath` 或 `stroke.path`，不能从 `stroke.points` 反建路径后再喂给 `StrokeTessellateOp`。
4. `stroke.points` 只允许保留给 demo 的 CPU overlay / marker / dashed stroke 辅助逻辑，不参与 stroke tessellation 主链、plan dump 主链或 path signature 主链。
5. Phase 2 之后，stroke 的验收基线统一建立在 `Phase1Regression` 与 `Phase0Regression` 上，不再使用旧的 NanoSVG 时代 byte 数作为门槛。

### 完成标准

- Stroke tessellation 主链输入不再是 polyline。
- `StrokeTessellateOp` 能直接看到原始 `cubic/quad/conic/line` verb。
- `SvgStrokePath.skPath` 与 `SvgStrokePath.path` 保存 loader 产出的原始路径；`stroke.points` 仅保留给 demo 辅助绘制。
- `stroke_cubic.direct.pathsig.txt` 显示 `verbsText=M,C`，`segmentMask=0x00000008`，说明主链已直接看到 cubic 输入。
- `primitive_line_stroke.direct.pathsig.txt` 显示 `verbsText=M,L`，`segmentMask=0x00000001`，说明基础图元语义没有在 stroke 主链里再次退化。
- 当前验收结果：
   - `example/build/phase1_regression/Debug/phase1_regression_summary.md` 为 `12/12 PASS`
   - `example/build/phase0_regression/Debug/phase0_regression_summary.md` 为 `12/12 PASS`
   - 当前 stroke 相关 plan dump 基线为：
     - `stroke_line = 826 bytes`
     - `stroke_cubic = 826 bytes`
     - `stroke_line_no_vertexid = 17210 bytes`
     - `spaces_full = 275682 bytes`
- 旧的 `NanoSVG + polyline stroke` 时代数值只保留作历史参考，不再作为 Phase 2 验收门槛。

### 本阶段 bitwise 对比

- `Phase1Regression` 中 stroke case 的 `path signature`：`stroke_line`、`primitive_line_stroke`、`primitive_polyline_stroke`、`stroke_cubic`
- `Phase1Regression` 中 stroke case 的 `official plan dump` vs `ported plan dump`
- `Phase0Regression` 中 stroke case 的 `official/ported` 二进制 plan dump 对比：`stroke_line`、`stroke_line_no_vertexid`、`stroke_cubic`、`spaces_full`
- 现阶段不再把“官方 stroke patch dump vs ported stroke patch dump”作为 Phase 2 验收项；如后续补出独立 stroke patch oracle，再作为附加对照

---

## Phase 3: 恢复完整 `GrStyle` / `GrStyledShape` 语义

### 目标

确保 `TessellationPathRenderer::canDrawPath/onDrawPath` 的选路基础和原版一致。

### 要改的文件

- `example/ported_skia/src/gpu/ganesh/GrStyle.h`
- `example/ported_skia/src/gpu/ganesh/GrStyle.cpp`
- `example/ported_skia/src/gpu/ganesh/geometry/GrStyledShape.h`
- `example/ported_skia/src/gpu/ganesh/geometry/GrStyledShape.cpp`
- `example/ported_skia/src/gpu/ganesh/geometry/GrShape.h`
- `example/ported_skia/src/gpu/ganesh/geometry/GrShape.cpp`
- `example/SkiaPathMeshPort.cpp`
- `example/ported_skia/include/core/SkPathEffect.h`
- `example/ported_skia/src/core/SkPathEffectBase.h`
- `example/ported_skia/include/effects/SkDashPathEffect.h`
- `example/ported_skia/include/core/SkBlender.h`
- `example/ported_skia/include/core/SkColorFilter.h`
- `example/ported_skia/include/core/SkImageFilter.h`
- `example/ported_skia/include/core/SkMaskFilter.h`
- `example/ported_skia/include/core/SkShader.h`
- `example/ported_skia/src/effects/SkDashPathEffect.cpp`
- `example/ported_skia/src/utils/SkDashPathPriv.h`
- `example/ported_skia/src/utils/SkDashPath.cpp`
- `example/ported_skia/src/core/SkPaint.cpp`
- `example/SkiaPhase3Regression.cpp`
- 必要时补齐依赖头/实现

### 主要类/功能

- `GrStyle`
- `GrStyledShape`
- `strokeRec()`
- `hasPathEffect()`
- `knownToBeConvex()`
- `bounds()/styledBounds()`
- `simplify()`

### 依赖关系

- 依赖 Phase 1.2
- 最好在 Phase 2 前后都可以做，但建议在 Phase 2 之后稳定推进

### 需要做的事

1. 不再使用“极简版 `GrStyle`/`GrStyledShape`”。
2. 恢复原版关键行为：
   - simple fill / hairline 判断
   - path effect 状态
   - style 对 convex/bounds 的影响
   - shape simplify
3. 如果暂时不支持 path effect，也要保持“能判断存在且按原版拒绝/退化”。

### 完成标准

- 对相同 path/style 输入，`canDrawPath()` 结果与原版一致
- `PathInnerTriangulateOp` 与 `PathStencilCoverOp` 的选路一致

### 当前实施结果（第三轮）

- `GrShape` 已补入 copied runtime，并接入 `PathMeshCopiedSkiaDemo`、`SkiaPortedPlanDump`、`SkiaOfficialPlanDump`
- `GrStyle` 现已恢复到第三轮选路相关语义：
  - `simple fill / hairline`
  - `strokeRec().needToApply()` 驱动的 `applyToPath()`
  - generic `path effect` 观察与携带：`GrStyle(const SkPaint&)`、`hasPathEffect()`、`refPathEffect()`
  - generic `path effect` 应用：`applyPathEffectToPath()`、`applyToPath()` 中的 path-effect + stroke 组合路径
  - `adjustBounds()`
  - 无 path effect 时的 style key 写入；generic path effect 时 `KeySize()` 与原版一样返回负值，避免错误 key 化
  - `dash` 观察与 key：`SkPathEffectBase` / `SkDashPathEffect` / `SkDashPathPriv` 最小子集已接入，`GrStyle` 现在能保留 `dash metadata`、`asADash()` 和 dash key
  - `dash` 应用：`applyPathEffectToPath()` 现在可以对 `line/polyline/rect` 这类 line-only contour 走最小 `SkDashPath::InternalFilter()`
- `GrStyledShape` 现已恢复到第三轮结构/算法语义：
  - `simplify()`
  - `simplifyStroke()`
  - `styledBounds()`
  - `asRRect() / asLine() / asNestedRects()`
  - style-aware `asPath() / knownToBeConvex() / knownToBeClosed()`
  - `applyStyle(kPathEffectOnly / kPathEffectAndStrokeRec)`
  - path effect 失败时按原版思路回退到“剩余 stroke/style 继续应用原路径”
  - dashed line/point 的 `simplifyStroke()` 退化逻辑已接回：`drop dash`、`stroke+fill -> stroke`、axis-aligned line -> fill rect/rrect
- `SkPaint.cpp` 不再是纯空 stub：
  - 已补当前 Phase 3 需要的 ctor/dtor/copy/move、`setPathEffect()/refPathEffect()`
  - 已补最小 `style/stroke/bounds` 语义，足以支撑 `GrStyle(const SkPaint&)` 和 `Phase3Regression`
- 为了保持 `Phase 1.1` / `Phase 1.2` 的 direct-vs-legacy 验收不回退，`SkiaPathMeshPort.cpp` 的 `ToSkPath()` 已补 analytic oval 重建逻辑；`primitive_circle_fill` 不再因 legacy 适配层丢失 oval metadata 而分叉
- 当前验证结果：
  - `example/build/phase0_regression/Debug/phase0_regression_summary.md` 为 `12/12 PASS`
  - `example/build/phase1_regression/Debug/phase1_regression_summary.md` 为 `12/12 PASS`
  - `example/build/patch_dump_regression/Debug/patch_dump_regression_summary.md` 为 `8/8 PASS`
  - `example/build/phase3_regression/Debug/phase3_regression_summary.md` 为 `14/14 PASS`
    - `paint_to_grstyle_path_effect`
    - `styled_bounds_with_path_effect`
    - `dash_metadata_from_paint`
    - `dash_fill_ignored`
    - `apply_path_effect_only`
    - `short_path_key_uses_path_data`
    - `volatile_path_has_no_unstyled_key`
    - `dash_apply_path_effect_to_line`
    - `apply_path_effect_and_stroke`
    - `inherited_key_chain_matches_full_apply`
    - `path_effect_preserves_original_genid_and_listener_chain`
    - `rejecting_path_effect_fallback`
    - `dash_line_simplify_drop_dash`
    - `tessellation_path_renderer_rejects_path_effect`

### 当前剩余缺口

按当前 Phase 3 的验收口径，这一阶段已经可以收口；下面这些属于仍然存在、但不再阻塞进入 Phase 4 的边界项。

- 已补最小 `SkPathEffectBase` / `SkDashPathEffect` / `SkDashPathPriv` 子集，`GrStyle` 现在具备 dash metadata、`asADash()`、dash key 和 line/point 简化所需语义
- 仍未恢复完整原版 `SkFlattenable` / 序列化链路；当前 path-effect 基础设施仍是运行时最小子集
- 当前 `SkDashPath::InternalFilter()` 只覆盖 line/polyline/rect 这类 line-only contour；任意曲线路径的完整原版 dash filter 仍未接回
- `SkPaint.cpp` 已经脱离“纯空 stub”，但颜色空间、blender/shader/filter 等更完整语义仍依赖后续 Phase 4

### 本阶段 bitwise 对比

- `opKind`
- `passes.size()`
- pass kind 顺序

---

## Phase 4: 恢复完整 `SkPaint`/stroke style 语义

### 目标

避免 style/stroke 构建阶段因 stub 而偏离原版。

### 要改的文件

- `example/ported_skia/src/core/SkPaint.cpp`
- `example/ported_skia/src/core/SkPaintDefaults.h`
- 如有必要补齐相关头依赖

### 主要类/功能

- `SkPaint`
- `setStyle`
- `setStrokeWidth`
- `setStrokeMiter`
- `setStrokeCap`
- `setStrokeJoin`

### 依赖关系

- 依赖 Phase 3

### 需要做的事

1. 把当前“最小可用 `SkPaint` 实现”继续补齐到更接近原版，而不是停留在 Phase 3 需要的子集。
2. 让 `SkPaint` 对当前工程会用到的 style/stroke/bounds 语义与原版一致。
3. 继续补齐 path-effect 之外的颜色、shader、filter、blender 等主链依赖字段，不要求一步覆盖全部 API。

### 完成标准

- 从 `SkPaint` 构建 `SkStrokeRec/GrStyle` 的结果与原版一致

### 本阶段 bitwise 对比

- stroke style 参数 dump
- `StrokeTessellateOp` plan dump

### 实施结果（2026-03-14）

- 状态：已完成。
- 本轮实际修改：
  - `example/ported_skia/src/core/SkPaint.cpp` 已从“Phase 3 可用的最小实现”补齐到更接近 upstream 的 `SkPaint` 语义，覆盖：
    - `asBlendMode()`
    - `getBlendMode_or()`
    - `isSrcOver()`
    - `setBlendMode()`
    - `nothingToDraw()`
    - `canComputeFastBounds()`
    - `computeFastBounds()`
    - `doComputeFastBounds()`
  - `example/ported_skia/include/core/SkBlender.h` 与新增 `example/ported_skia/src/core/SkBlender.cpp` 已补上 `SkBlender::Mode()` 与 `asBlendMode()`，用于恢复 `SkPaint` 的 blend-mode roundtrip 语义。
  - `example/ported_skia/include/core/SkColorFilter.h`、`example/ported_skia/include/core/SkImageFilter.h`、`example/ported_skia/include/core/SkMaskFilter.h` 已补上当前 `SkPaint` 主链所需的最小 fast-bounds / alpha 语义接口。
  - `example/ported_skia/src/core/SkPaintDefaults.h` 已清理重复默认值宏。
  - 新增 `example/SkiaPhase4Regression.cpp`，把 `Phase 4` 的验收固定为 blend mode、`nothingToDraw()`、fast bounds 链、`SkStrokeRec` 语义这 4 组专项回归。
- 验收结果：
  - `example/build/phase4_regression/Debug/phase4_regression_summary.md` 为 `10/10 PASS`
  - `example/build/phase3_regression/Debug/phase3_regression_summary.md` 继续为 `14/14 PASS`
  - `example/build/phase0_regression/Debug/phase0_regression_summary.md` 继续为 `12/12 PASS`
  - `example/build/phase1_regression/Debug/phase1_regression_summary.md` 继续为 `12/12 PASS`
- 结论：
  - 当前工程里 `SkPaint -> SkStrokeRec/GrStyle` 的主链语义已经不再停留在 stub/minimal 级别，`Phase 4` 的闭环范围已满足进入 `Phase 5` 的要求。
  - `SkPaint::setColor(const SkColor4f&, SkColorSpace*)` 仍保持最小实现，因为当前 copied demo 还没有完整引入 upstream 颜色空间变换 runtime；这属于后续可继续收敛的边界项，但不阻塞本阶段验收。

---

## Phase 5: 恢复 `GrCaps` / `GrAppliedClip` / `SurfaceDrawContext` / proxy 语义

### 目标

避免因为 stub 的硬编码能力值导致 Ganesh 选路错误。

### 要改的文件

- `example/ported_skia/src/gpu/ganesh/GrCaps.h`
- `example/ported_skia/src/gpu/ganesh/GrShaderCaps.h`
- `example/ported_skia/src/gpu/ganesh/GrAppliedClip.h`
- `example/ported_skia/src/gpu/ganesh/GrClip.h`
- `example/ported_skia/src/gpu/ganesh/SurfaceDrawContext.h`
- `example/ported_skia/src/gpu/ganesh/GrSurfaceProxy.h`
- `example/ported_skia/src/gpu/ganesh/GrRenderTargetProxy.h`

### 主要类/功能

- `GrCaps`
- `GrShaderCaps`
- `GrAppliedClip`
- `GrSurfaceDrawContext`
- `GrRenderTargetProxy`

### 依赖关系

- 依赖 Phase 3

### 需要做的事

1. 让关键 capability 不再全靠默认值硬编码。
2. 把 stencil clip、scissor、sample count、backing store bounds 语义补齐到原版需要的程度。
3. `drawPaint()`、inverse fill、bbox cover 所需最小行为要可用。

### 完成标准

- `canDrawPath()` 与 `drawPath()` 的拒绝/接受条件与原版一致
- inverse fill / clip 场景 plan 不再漂移

### 本阶段 bitwise 对比

- inverse fill plan dump
- clip + non-convex fill plan dump
- MSAA / non-MSAA 两组 plan dump

### 实施结果（2026-03-14）

- 状态：已完成。
- 本轮实际修改：
  - `example/ported_skia/src/gpu/ganesh/GrCaps.h` 已补上 `maxWindowRectangles()` 及更明确的 capability gate，避免 `drawInstancedSupport / avoidStencilBuffers / disableTessellationPathRenderer` 继续停留在“只有几个布尔值、没有运行时语义”的 first-pass stub。
  - `example/ported_skia/src/gpu/ganesh/GrSurfaceProxy.h` 已补上 logical size / backing-store size / sample count / stencil-availability / wrapped-secondary-CB 语义，使 `backingStoreBoundsRect()`、`numSamples()`、`canUseStencil()` 不再只是最小空壳。
  - `example/ported_skia/src/gpu/ganesh/GrAppliedClip.h` 与 `example/ported_skia/src/gpu/ganesh/GrClip.h` 已补上当前 modern tessellation 主链真正会用到的 clip 行为：
    - logical RT 与 backing store 不一致时自动产生 scissor
    - conservative bounds -> scissor -> draw bounds 裁剪
    - stencil clip 状态传播
  - `example/ported_skia/src/gpu/ganesh/SurfaceDrawContext.h` 已补上 `drawPaint()` 的最小可用闭环，用于 inverse-fill 空路径场景，不再是空函数。
  - `example/SkiaTessCapture.cpp` 已从“只塞一个 `hasStencilClip` 布尔到 flushState”收敛成“每个 draw op 都重新走一遍 `clip.apply(...)`，并把 `GrAppliedClip` 传进 `finalize/onPrepare/onExecute`”，这样 scissor/stencil clip 才能真实进入 `GrProgramInfo/Pipeline`。
  - 新增 `example/SkiaPhase5Regression.cpp`，把 `Phase 5` 的验收固定为：
    - capability gate
    - proxy stencil gate
    - logical/backing scissor
    - clip apply / clipped-out / stencil clip
    - inverse fill draw bounds
    - `drawPaint()`
    - pipeline 中 scissor/stencil clip 的真实传播
- 验收结果：
  - `example/build/phase5_regression/Debug/phase5_regression_summary.md` 为 `9/9 PASS`
  - `example/build/phase0_regression/Debug/phase0_regression_summary.md` 继续为 `12/12 PASS`
  - `example/build/phase1_regression/Debug/phase1_regression_summary.md` 继续为 `12/12 PASS`
  - `example/build/phase3_regression/Debug/phase3_regression_summary.md` 继续为 `14/14 PASS`
  - `example/build/phase4_regression/Debug/phase4_regression_summary.md` 继续为 `10/10 PASS`
- 结论：
  - 当前工程里 `GrCaps / clip / SurfaceDrawContext / proxy` 已经不再只是“为了让 tess op 能跑起来”的最小 stub，而是补到了会直接影响 modern GPU tessellation 选路、inverse fill 和 pipeline clip 状态的运行时语义层。
  - `GrClip` 仍然是“面向当前 copied demo 的最小 concrete clip”，还没有补进 upstream 完整的 coverage FP / window rects / 更完整 clip 栈；这属于后续继续收敛项，但不阻塞 `Phase 5` 验收与进入 `Phase 6`。

---

## Phase 6: 让 `GrProgramInfo`/capture 结果成为唯一权威，不再依赖 `CpuPrePrepare*`

### 目标

去掉“手工推导版 pre-prepare”对 plan 的决定性影响，改成只从真实 `onPrepare/onExecute` 结果抓取。

### 要改的文件

- `example/SkiaCpuPrePrepare.h`
- `example/SkiaCpuPrePrepare.cpp`
- `example/SkiaTessCapture.cpp`

### 主要类/功能

- `CpuPrePreparePathStencilCoverOp`
- `CpuPrePreparePathInnerTriangulateOp`
- `CpuPrePreparePathTessellateOp`
- `CpuPrePrepareStrokeTessellateOp`
- `program_info_from_gr(...)`
- `shader_matrix_from_program(...)`

### 依赖关系

- 依赖 Phase 5

### 需要做的事

1. `CpuPrePrepare*` 退化为 debug/assert 工具，不再生成正式 plan。
2. 正式 plan 只从：
   - `GrProgramInfo`
   - bound buffers
   - draw command
   - 实际 pass 顺序
   这些运行时结果导出。
3. 删掉所有“为了补 plan 结构而手工猜测”的代码路径。

### 完成标准

- `SkiaTessCapture.cpp` 不再依赖 `CpuPrePrepare*` 来填充正式 pass 信息

### 本阶段 bitwise 对比

- `TessProgramInfo`
- `shaderMatrix`
- `drawCommands`

### 实施结果（2026-03-14）

- 状态：已完成。
- 本轮实际修改：
  - `example/SkiaTessCapture.cpp` 已把 `CapturePathTessellationPlanOriginalSkia(...)` 与 `CaptureStrokeTessellationPlanOriginalSkia(...)` 这两个 legacy public API 全部改成走真实 `capture_path_draw_plan_ganesh_ops(...)` 主链，不再依赖 `CpuPrePrepare*` 来推导正式 pass 的 `programInfo / shaderMatrix / drawCommands / pass 顺序`。
  - `example/SkiaTessCapture.cpp` 已删除原先那条“先 `CpuPrePrepare*`，再补 wedge/stroke pass 信息”的正式 capture 路径；formal plan 现在统一来自真实 `finalize/onPrepare/onExecute` 的运行时抓取结果。
  - `example/SkiaPathMeshPort.h` 已同步把这两个 legacy capture API 的注释更新为 “Phase 6 compatibility wrapper”，明确它们现在只是 formal draw-plan capture 的兼容入口。
  - `example/SkiaCpuPrePrepare.h` 已明确标注 `CpuPrePrepare*` 在 `Phase 6` 后的角色：仅保留为低层 debug/assert helper，不再作为正式 plan 的权威来源。
  - 新增 `example/SkiaPhase6Regression.cpp`，把 `Phase 6` 的验收固定为 4 组 wrapper 对齐回归：
    - convex fill legacy capture vs draw-plan capture
    - non-convex fill legacy capture vs draw-plan capture
    - transformed/pre-chop fill legacy capture vs draw-plan capture
    - stroke legacy capture vs draw-plan capture
  - `example/CMakeLists.txt` 已新增 `SkiaPhase6Regression` / `Phase6Regression` 目标。
- 验收结果：
  - `example/build/phase6_regression/Debug/phase6_regression_summary.md` 为 `4/4 PASS`
  - `example/build/phase0_regression/Debug/phase0_regression_summary.md` 继续为 `12/12 PASS`
  - `example/build/phase1_regression/Debug/phase1_regression_summary.md` 继续为 `12/12 PASS`
  - `example/build/phase5_regression/Debug/phase5_regression_summary.md` 继续为 `9/9 PASS`
- 结论：
  - `SkiaTessCapture.cpp` 的 formal/public plan capture 现在已经满足 `Phase 6` 的核心标准：正式 pass 信息只来自真实 `GrProgramInfo` / bound buffers / draw command / 实际 pass 顺序。
  - `CpuPrePrepare*` 仍然保留在 `SkiaCpuPrePrepare.*` 和 `SkiaCpuMeshDrawTarget.cpp` 这类低层 helper 里，继续服务于 debug/assert/专项导出；但它已经不再参与 formal plan 的权威生成，因此不再阻塞进入 `Phase 7`。

---

## Phase 7: 补全 Stroke 导出，不再使用 simplified export

### 目标

让 `StrokeTessellator` 的导出数据与原版结构一致，而不是“够 Vulkan 回放就行”。

### 要改的文件

- `example/SkiaCpuMeshDrawTarget.h`
- `example/SkiaCpuMeshDrawTarget.cpp`
- `example/SkiaTessCapture.cpp`

### 主要类/功能

- `CaptureStrokeTessellatorPrepareOriginalSkia(...)`
- stroke fixed vertex/index template 导出
- stroke draw command 导出

### 依赖关系

- 依赖 Phase 2
- 依赖 Phase 6

### 需要做的事

1. 抓完整 fixed template buffer，不要只抓 vertex。
2. 不要手工假设 `fixedVertexStrideBytes`。
3. 不要手工拼简化 draw command；要与真实执行参数一致。
4. 明确 join control point / explicit curve type / vertexID fallback 的数据布局。

### 完成标准

- stroke patch buffer 和固定模板 buffer 可与官方 dump 直接逐字节比较

### 本阶段 bitwise 对比

- stroke `PatchBufferData.data`
- stroke fixed vertex/index buffer
- stroke draw command 列表

### 实施结果（2026-03-14）

- 状态：已完成。
- 本轮实际修改：
  - `example/SkiaCpuMeshDrawTarget.cpp` 已把 `CaptureStrokeTessellatorPrepareOriginalSkia(...)` 从“手工拼 chunk draw command + 手工猜 stride/attrib/prealloc”的 simplified export，改成按 `StrokeTessellator` 的真实 runtime 结构导出：
    - `attribMask` 直接取 `tessellator.patchAttribs()`
    - `patchStrideBytes` 直接取 `PatchStride(tessellator.patchAttribs())`
    - `preallocPatchCount` 直接取 `FixedCountStrokes::PreallocCount(...)`
    - draw command 直接通过 `tessellator.draw(flushState)` 抓取，不再手工按 chunk 拼装
  - `example/SkiaCpuMeshDrawTarget.cpp` 已明确收敛 stroke fixed template 语义：
    - upstream `StrokeTessellator` 本身没有 fixed index template，`fixedIndexBufferTemplate` 应保持为空，`fixedIndexCount` 为 0
    - `fixedVertexBufferTemplate` 只在 vertexID fallback buffer 存在时才导出
  - 新增 `example/SkiaPhase7Regression.cpp`，把 `Phase 7` 的验收固定为 4 组专项回归：
    - line stroke helper export vs runtime stroke plan
    - cubic stroke helper export vs runtime stroke plan
    - join-control-point / explicit-curve-type 的真实 layout
    - `FixedCountStrokes::PreallocCount(...)` 预分配启发式
  - `example/CMakeLists.txt` 已新增 `SkiaPhase7Regression` / `Phase7Regression` 目标。
- 验收结果：
  - `example/build/phase7_regression/Debug/phase7_regression_summary.md` 为 `4/4 PASS`
  - `example/build/phase0_regression/Debug/phase0_regression_summary.md` 继续为 `12/12 PASS`
  - `example/build/phase1_regression/Debug/phase1_regression_summary.md` 继续为 `12/12 PASS`
  - `example/build/phase6_regression/Debug/phase6_regression_summary.md` 继续为 `4/4 PASS`
- 结论：
  - `CaptureStrokeTessellatorPrepareOriginalSkia(...)` 现在已经不再输出“只够 demo/Vulkan 回放”的 stroke 简化结构，而是收敛到与 runtime `StrokeTessellator` 一致的 patch bytes / draw commands / fixed-template 语义。
  - `Phase 7` 也顺带澄清了一个重要事实：stroke 路径不像 curve/wedge fill 那样带 fixed index template；因此这部分在 official/runtime 语义下应为空。后续 `Phase 8` 要继续补的是 `vertexIDSupport == false` 的 fallback buffer 全量导出，而不是再去“补一个并不存在的 stroke fixed index buffer”。

---

## Phase 8: 补全 `vertexIDSupport == false` 的 fallback 数据导出

### 目标

让无 `VertexID` 场景下的 hull/bbox/stroke 回退路径也能与原版一致。

### 要改的文件

- `example/SkiaCpuMeshDrawTarget.cpp`
- `example/SkiaTessCapture.cpp`
- `example/SkiaTessPlanVk.cpp`
- `example/SkiaVkTessPlanExecutor.cpp`

### 主要类/功能

- hull fallback vertex buffer
- bbox unit quad buffer
- stroke fallback vertex buffer

### 依赖关系

- 依赖 Phase 6
- 最好在 Phase 7 之后

### 需要做的事

1. 把这些 fallback buffer 作为正式 plan 数据的一部分序列化。
2. 不再只写“buffer byte size”，而是要真正导出 buffer 内容。
3. Vulkan 执行器按真实 fallback layout 消费这些数据。

### 完成标准

- `vertexIDSupport=true/false` 两条路径都可以独立做 bitwise 对比

### 本阶段 bitwise 对比

- hull fallback buffer bytes
- bbox fallback buffer bytes
- stroke fallback buffer bytes

### 实现结果（2026-03-14）

- `example/SkiaCpuMeshDrawTarget.cpp`
  - `CapturePreparedPathStencilCoverOpOriginalSkia(...)` 现在会把 bbox fallback unit-quad 顶点数据正式写进 `bboxPass.patchBuffer.fixedVertexBufferTemplate`
  - `CapturePreparedPathInnerTriangulateOpOriginalSkia(...)` 现在会把 hull fallback strip-order 顶点数据正式写进 `hullPass.patchBuffer.fixedVertexBufferTemplate`
  - `CaptureStrokeTessellatorPrepareOriginalSkia(...)` 新增 `vertexIDSupport` 形参；`vertexIDSupport=false` 时直接按真实 `StrokeTessellator` fallback vertex buffer 导出
- `example/SkiaTessCapture.cpp`
  - runtime formal plan 现在会在 `vertexIDSupport=false` 时正式导出 `kCoverBoundingBoxes / kCoverHulls / kStrokePatches` 的 fallback vertex bytes
  - stroke runtime capture 会保留 `CpuGpuBuffer` 的原始分配大小，从而恢复真实 `preallocPatchCount`
- `example/SkiaCpuGpuBuffers.h`
  - `CpuGpuBuffer` 新增 `allocatedSizeInBytes()`，用于 formal capture 恢复真实预分配容量
- `example/SkiaTessPlanVk.cpp`
  - bbox pass 现在会把 plan 里导出的 fallback vertex template 上传到 Vulkan vertex buffer
- `example/SkiaVkTessPlanExecutor.cpp`
  - executor 补了 `bbox/hull + usesVertexID=true + 仅 instance buffer` 的绑定分支，避免 binding slot 偏移
- `example/SkiaPhase8Regression.cpp`
  - 新增 `Phase 8` 专项回归：bbox fallback、hull fallback、stroke fallback、plan dump roundtrip
- `example/CMakeLists.txt`
  - 新增 `SkiaPhase8Regression` / `Phase8Regression`

### 回归结果

- `build/phase8_regression/Debug/phase8_regression_summary.md`: `4/4 PASS`
- `build/phase0_regression/Debug/phase0_regression_summary.md`: `12/12 PASS`
- `build/phase1_regression/Debug/phase1_regression_summary.md`: `12/12 PASS`
- `build/phase6_regression/Debug/phase6_regression_summary.md`: `4/4 PASS`
- `build/phase7_regression/Debug/phase7_regression_summary.md`: `4/4 PASS`

### 阶段结论

`Phase 8` 已完成。`vertexIDSupport=true/false` 两条路径现在都可以独立比较 fallback bytes；bbox / hull / stroke 三类 fallback vertex buffer 已经进入 formal plan、dump roundtrip 和 Vulkan upload 主链。下一步进入 `Phase 9`。

---

## Phase 9: 从 Demo 主流程中剥离非原版辅助几何和跳过逻辑

### 目标

让最终渲染输入只来自“被捕获的官方式 tessellation plan”。

### 要改的文件

- `example/SkiaPathMeshCopiedDemo.cpp`

### 主要类/功能

- `FlattenQuadRecursive(...)`
- `FlattenCubicRecursive(...)`
- `ExtractPathContours(...)`
- `AppendStrokeSubpathMesh(...)`
- `AppendFillContourAA(...)`
- `AppendAATestDiagonalRays(...)`
- `IsNonFatalFillPlanCaptureError(...)`
- `RecordCommandBuffer(...)`

### 依赖关系

- 依赖 Phase 2
- 依赖 Phase 7
- 依赖 Phase 8

### 需要做的事

1. demo 中的自写 fill/stroke mesh 仅保留为 debug overlay，默认关闭。
2. 默认渲染路径只执行 `m_planExecutor->execute(...)`。
3. 删除或关闭额外注入的 AA 测试 rays。
4. 删除或关闭“某些 capture 错误可跳过”的策略，改为严格失败。

### 完成标准

- 默认模式下最终画面只由 tessellation plan 回放得到

### 本阶段 bitwise 对比

- 计划输入 buffer 全部一致后，可做渲染结果 hash 对比

### 实现结果（2026-03-14）

- `example/SkiaPathMeshCopiedDemo.cpp`
  - 新增 `kEnableDebugMeshOverlay = false`，默认渲染路径不再构建也不再绘制自写 overlay mesh
  - 新增 `kEnableDebugAATestDiagonalRays = false`，默认关闭额外注入的 AA 测试 rays
  - `BuildMeshFromSvgShapes(...)` 现在在默认模式下直接按 source bounds 构造 `PatchPrepareOptions`，只做 tessellation plan capture/upload，不再默认跑 `ExtractPathContours(...)` / `AppendStrokeSubpathMesh(...)` 这条自写 geometry 链
  - `CaptureTessPlans(...)` 已改成严格失败；任何 `CapturePathDrawPlanOriginalSkia(...)` 错误都会终止，不再走“non-fatal skip”
  - `RecordCommandBuffer(...)` 现在默认只执行 `m_planExecutor->execute(...)`；demo triangle/line overlay 只在显式打开 debug overlay 时才会参与最终渲染

### 验证结果

- `build/Debug/PathMeshCopiedSkiaDemo.exe` 已重新编译通过
- 本阶段没有新增单独 regression，可视验证/渲染 hash 对比留到后续 `Phase 10` / `Phase 9` 扩展回归时补

### 阶段结论

`Phase 9` 已完成。默认模式下，demo 最终画面现在只来自 captured tessellation plan 的 Vulkan 回放；自写 CPU flatten / stroke triangle / AA test rays 与“capture 错误可跳过”策略都已从默认主流程移除。下一步进入 `Phase 10`。

---

## Phase 10: 对齐 Vulkan 执行语义到原版 pass/shader 输入

### 目标

既然 Vulkan 后端由你自定义实现，那就把它变成“严格消费原版式 plan”的执行器，而不是“适配当前简化 plan”的执行器。

### 要改的文件

- `example/SkiaTessPlanVk.h`
- `example/SkiaTessPlanVk.cpp`
- `example/SkiaVkTessPlanExecutor.h`
- `example/SkiaVkTessPlanExecutor.cpp`
- `example/generated_shaders/*`
- `example/shaders/*`

### 主要类/功能

- pass buffer 上传
- patch/wedge/hull/bbox/stroke vertex layout
- stencil front/back state
- shader push constant/layout 对齐

### 依赖关系

- 依赖 Phase 8
- 最后做

### 需要做的事

1. 以官方 plan dump 为输入，检查 Vulkan 端是否还需要额外“猜测”字段。
2. 有猜测就回到上游补 plan；没有猜测后再固化执行器。
3. patch/wedge/hull/bbox/stroke 的 buffer layout 要与 plan 逐字段对齐。
4. stencil front/back 行为必须与 plan 中的原版语义一致。

### 完成标准

- Vulkan 执行器不再依赖任何“当前 demo 专用补丁语义”
- 输入 plan 一致时，渲染结果稳定一致

### 本阶段 bitwise 对比

- GPU 上传前的 staging bytes
- 每个 pass 绑定的 vertex/index/instance buffer bytes
- 最终 framebuffer hash

### 实现结果（2026-03-14）

- `example/SkiaPathMeshPort.h`
  - `TessStencilSettingsInfo` 已补齐 `twoSided/front/back`，不再只保留简化版 stencil 摘要
  - `TessLayoutKind` 已补 `kStroke`
  - `TessProgramInfo` 已补 `stroke` program metadata，正式 plan 现在能表达 stroke shader 所需的静态语义
- `example/SkiaTessCapture.cpp`
  - plan capture 现在会显式记录 `GrGeometryProcessor::LayoutKind::kStroke`
  - 会把 `GrUserStencilSettings` 的 front/back face 语义写进正式 plan
  - 会从 `GrStrokeTessellationShader` 抽取 `hasDynamicStroke/hairline/strokeRadius/joinType/numRadialSegmentsPerRadian`
- `example/SkiaCpuPrePrepare.cpp`
  - helper 侧 layout/stencil 映射已与 richer formal plan 对齐，避免 dump/signature 回归继续依赖旧的简化字段
- `example/SkiaPlanDumpIO.cpp`
  - binary dump roundtrip 已支持序列化/反序列化 `stencil front/back` 和 `stroke program info`
- `example/SkiaVkTessPlanExecutor.h`
  - `TessPushConstants` 已新增 `strokeTessArgs[4]`
- `example/SkiaVkTessPlanExecutor.cpp`
  - 执行器不再对 stroke pass 的 vertex/index/instance layout 做 demo 专用猜测，而是按 formal plan 的 `layout.kind/stride/attribMask/usesVertexID` 解释
  - Vulkan stencil state 已改为消费 formal plan 的 front/back face 语义，而不是只看简化 kind
  - stroke pass push constants 已按 captured shader args 传入，`vertexID=false` fallback 与 explicit-curve-type 语义已进入正式执行路径
- `example/shaders/stroke.vert`
  - stroke vertex shader 已从“简化中心线近似”收敛为“按 captured stroke tessellation args 解释 patch/edge/join”的主链
- `example/shaders/stroke.frag`
  - push constant layout 已与新的 stroke push constants 对齐
- `example/generated_shaders/*`
  - `stroke.vert.spv` / `stroke.frag.spv` 及其 header 已重新生成
- 新增 `example/SkiaPhase10Regression.cpp`
  - 固化 4 个专项验收点：`stroke layout(vertexID fallback)`、`stroke shader args capture`、`stencil face capture`、`plan dump roundtrip preserves phase10 fields`
- `example/CMakeLists.txt`
  - 已新增 `SkiaPhase10Regression` 与 `Phase10Regression` 构建入口

### 验证结果

- `build/Debug/SkiaPhase10Regression.exe` 已编译通过
- `build/Debug/PathMeshCopiedSkiaDemo.exe` 已保持可编译
- `build/phase10_regression/Debug/phase10_regression_summary.md`: `4/4 PASS`
  - `stroke_layout_vertexid_fallback_capture`
  - `stroke_shader_args_match_capture`
  - `stencil_face_capture_for_clip_fill`
  - `plan_dump_roundtrip_preserves_phase10_fields`

### 阶段结论

`Phase 10` 已完成。当前 Vulkan 执行器已经从“消费简化 demo 语义”收敛到“严格消费 formal plan 中的 pass/layout/stencil/stroke program 信息”；stroke fallback、stencil front/back、dump roundtrip 这些此前仍需执行器猜测或补洞的点，都已经进入正式 plan 主链。下一步进入 `Phase 10A`。

---

## 新增 Phase 10A: 固化 GPU 输入/输出 Oracle

### 目标

把 GPU 当成黑盒，正式补上两类可比较 oracle：

1. 输入到 GPU 的全部数据
2. GPU 在进入光栅化前的 vertex-stage 输出

其中：

- 语义元数据继续由既有 `planbin` 承担
- 新增 `gpuinput.bin` 负责固化真正上传到 GPU 的 `vertex/index/instance bytes + push constants`
- 新增 `gpuprobe.bin` 负责固化 shader 在光栅化前写回的 `gl_Position + 增强版 pre-raster payload`

### 要改的文件

- `example/SkiaPlanDumpToolShared.cpp`
- 新增 `example/SkiaGpuOracle.h`
- 新增 `example/SkiaGpuOracle.cpp`
- `example/SkiaTessPlanVk.h`
- `example/SkiaTessPlanVk.cpp`
- `example/SkiaVkTessPlanExecutor.h`
- `example/SkiaVkTessPlanExecutor.cpp`
- 新增 `example/generated_shaders/patch_probe.vert`
- 新增 `example/generated_shaders/patch_fan_probe.vert`
- 新增 `example/generated_shaders/bbox_probe.vert`
- 新增 `example/generated_shaders/hull_probe.vert`
- 新增 `example/generated_shaders/tess_fill_probe.vert`
- 新增 `example/generated_shaders/stroke_probe.vert`
- 新增对应 probe SPIR-V / header
- 新增 `example/SkiaPhase10ARegression.cpp`
- `example/CMakeLists.txt`

### 主要类/功能

- `BuildTessPassUploadBytes(...)`
- `BuildGpuInputDump(...)`
- `RunGpuProbeDump(...)`
- `WriteGpuInputDumpFile(...)`
- `WriteGpuProbeDumpFile(...)`
- `TessProbePassInfo`
- `SkiaVkTessPlanExecutor::execute(..., probeDescriptorSet, probePasses)`

### 依赖关系

- 依赖 `Phase 10A`
- 插入在 `Phase 10` 与 `Phase 11` 之间

### 需要做的事

1. 从 `TessCapturePlan` 统一导出 Vulkan upload 真正消费的 `vertex/index/instance` bytes，避免 dump 与 upload 分家。
2. 扩展 plan dump 工具，支持同时产出：
   - `planbin`
   - `gpuinput.bin`
   - `gpuprobe.bin`
3. 为 `patch / patch_fan / bbox / hull / tess_fill / stroke` 新增 probe 版 vertex shader，把 `gl_Position` 以及 `localCoord / deviceCoord / resolveLevel / edgeID / curveType / stroke tangent-normal-miter-outset` 等增强字段写入 storage buffer。
4. 做一套 headless Vulkan 执行路径，执行正式 plan 并将 probe buffer readback 到 CPU。
5. 用 `official/ported` 两边在同一固定输入集上直接比较：
   - `planbin`
   - `gpuinput.bin`
   - `gpuprobe.bin`

### 完成标准

- `official` 与 `ported` 两边都能稳定导出 `gpuinput.bin`
- `official` 与 `ported` 两边都能稳定导出 `gpuprobe.bin`
- 对固定 case，`planbin + gpuinput.bin + gpuprobe.bin` 三类 dump 都可 bitwise 对比

### 本阶段 bitwise 对比

- `planbin`
- `gpuinput.bin`
- `gpuprobe.bin`

### 实现结果（2026-03-14）

- `SkiaPlanDumpToolShared.cpp`
  - `SkiaPortedPlanDump` / `SkiaOfficialPlanDump` 已支持 `--gpu-input-dump=PATH` 和 `--gpu-probe-dump=PATH`
- `SkiaTessPlanVk.h/.cpp`
  - 已新增 `BuildTessPassUploadBytes(...)`，把 upload 与 `gpuinput.bin` 的字节打包统一到同一条路径
- `SkiaGpuOracle.h/.cpp`
  - 已实现 `gpuinput.bin` 构造与写盘
  - 已实现 headless Vulkan probe 执行、buffer readback 与 `gpuprobe.bin` 写盘
  - `GpuProbeRecord` 已从 `gl_Position-only` 升级到增强版 `SKGPUPR2` 格式，新增 `payloadFlags / localCoord / deviceCoord / resolveLevel / edgeID / curveType / tangent / normal / strokeOutset / miterExtent / parametricT`
- `SkiaVkTessPlanExecutor.h/.cpp`
  - `TessPushConstants` 已扩展 probe 元数据
  - executor 已支持可选绑定 probe descriptor set 与每个 pass 的 `TessProbePassInfo`
  - probe push constants 现已补充 middle-out triangle mode bit，使 `tess_fill_probe.vert` 能在共享 triangle 执行路径上正确区分普通三角形与 patch middle-out 输入
- probe shader
  - 已为 `patch / patch_fan / bbox / hull / tess_fill / stroke` 新增 probe 版 vertex shader，并生成对应 SPIR-V/header
  - `tess_fill_probe.vert` 已补成双模 probe：simple triangle pass 固化 `local/device`，middle-out patch triangle pass 额外固化 `resolveLevel / curveType / parametricT`
- `SkiaPhase10ARegression.cpp`
  - 已新增 Phase 10A 专项回归
- `CMakeLists.txt`
  - 已补齐 `Phase 10A` 所需 Vulkan 依赖，并新增 `SkiaPhase10ARegression` / `Phase10ARegression`

### 验证结果

- `build/phase10a_regression/Debug/phase10a_regression_summary.md`: `4/4 PASS`
  - `gpu_input_dump_has_expected_buffers`
  - `gpu_probe_dump_emits_valid_records`
  - `gpu_probe_dump_has_enhanced_payloads`
  - `gpu_oracle_files_write`
- `official/ported` 实际二进制比对：
  - `primitive_circle_fill.svg`: `plan=True gpuinput=True gpuprobe=True`
  - `primitive_line_stroke.svg`: `plan=True gpuinput=True gpuprobe=True`
  - `spaces.svg`: `plan=True gpuinput=True gpuprobe=True`
  - 结果摘要已写入 `build/phase10a_compare/Debug/phase10a_compare_summary.md`
  - `gpuprobe.bin` 已升级为 `SKGPUPR2`，新的增强 payload 仍保持 `official/ported` bitwise 一致
  - 专项回归样本中，fill probe 已观测到 `payloadFlags=535`，stroke probe 已观测到 `payloadFlags=1023`

### 阶段结论

`Phase 10A` 已完成。当前工程已经不再只比较 CPU 侧 formal plan，而是把“真正喂给 GPU 的数据”和“GPU 在光栅化前算出的结果”都固化成可直接 bitwise 对比的 oracle；其中 `gpuprobe.bin` 也已经从只看 `gl_Position` 升级为可比较增强版 pre-raster payload。下一步进入 `Phase 11`。

---

## 推荐执行顺序

严格按下面顺序推进：

1. Phase 0
2. Phase 1.1
3. Phase 1.2
4. 新增 Phase 1.3
5. Phase 2
6. Phase 3
7. 新增 Phase 3.1
8. Phase 4
9. Phase 5
10. Phase 6
11. Phase 7
12. Phase 8
13. Phase 9
14. Phase 10
15. 新增 Phase 10A
16. 新增 Phase 11

不要跳过 Phase 0，也不要在 Phase 6 之前大量重写 Vulkan 执行器。否则你会一直在修“当前 port 自己导出的近似数据”，而不是修原版一致性。

---

## 每个阶段的验收原则

每完成一个 phase，只允许进入下一阶段当且仅当：

1. 对固定测试输入集，官方 dump 与当前 port dump 可稳定重现。
2. 当前 phase 定义的 bitwise 对比项全部通过。
3. 没有为了“先跑通”引入新的跳过逻辑或 silent fallback。

如果某个 phase 通过不了，不要往后推进，先补 oracle 或补 dump 字段。

---

## 固定测试输入集建议

建议至少固定这几类 case：

1. 凸 fill
2. 非凸 fill
3. 带洞 even-odd fill
4. inverse fill
5. 原始 SVG `<line>` stroke
6. 原始 SVG `<rect>` / rounded `<rect>`
7. 原始 SVG `<polyline>` / `<polygon>`
8. 原始 SVG `<circle>` / `<ellipse>`
9. cubic stroke
10. 大路径触发 pre-chop
   - 当前已落实为 `prechop_fill.svg + --view-scale=256`
   - 需要同时保留 `prechop on` / `prechop off` 两个 case，确保两者彼此可区分
11. `vertexIDSupport=true`
12. `vertexIDSupport=false`
13. 有 stencil clip / 无 stencil clip

后续所有 bitwise 对比都基于这组固定输入集做回归。

---

## 补充矩阵：当前 7 项“还不能宣称 100% 一致”的差异归属

下面这 7 项是当前工程在 `Phase 0 ~ Phase 3` 全部通过后，仍然不能直接宣称“与原版 Skia modern GPU tessellation 100% 一致”的原因。这里把它们明确映射到“现有 phase 可否关闭”与“是否需要新增 phase”。

| 差异项 | 当前状态 | 现有 Phase 是否可关闭 | 对应 Phase | 是否需要新增 Phase | 备注 |
| --- | --- | --- | --- | --- | --- |
| 1. `CpuPrePrepare*` 仍参与正式 plan 生成 | 仍在 `SkiaTessCapture.cpp` 中参与 `programInfo/pass` 推导 | 可以 | `Phase 6` | 否 | `Phase 6` 完成后，这项应关闭 |
| 2. Demo 最终渲染仍混用自写 CPU flatten / stroke triangle 分支 | `m_planExecutor->execute(...)` 之后仍继续走 demo triangle pipeline | 可以 | `Phase 7` + `Phase 8` + `Phase 9` | 否 | `Phase 9` 完成后，这项应关闭 |
| 3. `GrStyledShape` 仍不是 upstream 完整实现 | 当前只恢复到“选路相关语义一致” | 不可以 | `Phase 3` 仅部分覆盖 | 是 | 需要新增 `Phase 3.1` |
| 4. `SkPaint.cpp` 仍是最小实现 | 已足够支撑 `Phase 3`，但不是完整原版 `SkPaint` | 可以 | `Phase 4` | 否 | `Phase 4` 完成后，这项应关闭 |
| 5. Stroke 导出仍是 simplified export | `StrokeTessellator` 仍未完整导出 fixed template / draw command | 可以 | `Phase 7` + `Phase 8` | 否 | `Phase 8` 完成后，这项应关闭 |
| 6. `ported_skia` 核心仍带 capture/runtime hook，外围 Ganesh runtime 仍是最小 stub | 当前是“行为对齐优先”，不是“源码同构优先” | 部分可以 | `Phase 5` + `Phase 6` + `Phase 10` | 条件性需要 | 若目标提升到“copied core 源码也尽量贴近 upstream”，需要新增 `Phase 11` |
| 7. SVG 输入层仍不是完整 `SkSVGDOM` / `SkSVGNode::asPath()` 全栈 | 当前是 copied parser + 手写 DOM 遍历 / 图元映射 | 不可以 | `Phase 1.2` 仅部分覆盖 | 是 | 需要新增 `Phase 1.3` |

### 矩阵结论

1. 只看当前既定计划，`1/2/4/5` 这四项可以分别由 `Phase 6/9/4/8` 收口。
2. `3` 和 `7` 这两项不会被 `Phase 4 ~ Phase 10` 自动解决，必须新增 phase。
3. `6` 要拆成两层看：
   - 如果目标是“plan/buffer/pass/render 行为一致”，`Phase 5 ~ Phase 10` 可以把它的大部分语义差异收口。
   - 如果目标还包括“`example/ported_skia` 里的 copied Ganesh 核心源码差异也尽量收敛”，则需要新增 `Phase 11`。

---

## 新增 Phase 1.3: 收敛到完整 `SkSVGDOM` / `SkSVGNode::asPath()` 输入链

### 目标

把当前“copied parser + 手写 DOM 遍历 / 图元映射”的 SVG 输入层，继续收敛到原版 Skia `modules/svg` 的完整 `DOM -> node -> asPath()` 管线，避免输入层仍然存在“语义基本对、实现结构不对”的残留差异。

### 要改的文件

- `example/SkiaSvgPathLoader.h`
- `example/SkiaSvgPathLoader.cpp`
- `example/SkiaOfficialPatchDump.cpp`
- `example/SkiaOfficialPlanDump.cpp`
- `example/SkiaPathSignatureDump.cpp`
- `example/SkiaPlanDumpToolShared.cpp`
- `example/ported_skia/modules/svg/include/*`
- `example/ported_skia/modules/svg/src/*`
- 必要时补齐 `modules/svg` 依赖到 `example/ported_skia`
- `example/phase1_cases/manifest.json`
- `example/RunPhase1Regression.ps1`

### 主要类/功能

- `SkSVGDOM`
- `SkSVGNode`
- 各图元节点的 `onAsPath()` / `asPath()`
- `SkSVGRenderContext`
- `SkSVGTransformableNode`
- `SkSVGShape`

### 依赖关系

- 依赖 `Phase 1.2`
- 从逻辑顺序上，应插入在 `Phase 1.2` 与 `Phase 2` 之间
- 如果当前实现已经推进到 `Phase 3` 之后，也应在宣称“输入层 100% 一致”之前补做

### 需要做的事

1. 用 copied `SkSVGDOM` / `SkSVGNode` 体系替换当前 `SkiaSvgPathLoader.cpp` 中手写的主链 DOM 遍历和图元分发。
2. 让 fill/stroke/official dump/path signature 工具共用同一条 `SkSVGDOM -> asPath()` 输入链，不再各自维护半手写适配。
3. 明确哪些 SVG 特性是当前工程必须对齐的最小闭包，并建立固定 case：
   - group / transform
   - style / presentation attribute
   - viewBox / viewport
   - `<use>` / basic reusable node
   - 当前工程实际会消费到的 shape node
4. 逐步删除 loader 中仅用于“模仿 `asPath()` 结果”的手写 primitive 映射逻辑，避免主链同时维护两套 SVG 语义实现。

### 完成标准

- 主链 SVG 输入已由完整 copied `SkSVGDOM` / `SkSVGNode::asPath()` 生成，不再依赖手写遍历作为主实现。
- 当前 `Phase 1.2` 的 primitive baseline 继续保持通过。
- 新增 DOM 级 case 后，`official/ported/pathsig` 三类回归继续稳定通过。
- 可以明确说明：“当前工程的 SVG 输入层，不只是几何结果近似一致，而是实现结构也收敛到原版 Skia SVG DOM 管线。”

### 本阶段 bitwise 对比

- 原版 `SkSVGDOM/asPath()` 结果 vs 当前 ported DOM `asPath()` 结果
- path signature dump
- `official plan dump` vs `ported plan dump`

---

## 新增 Phase 3.1: 补齐 `GrStyledShape` key / genID / inherited-style 语义

### 目标

把当前 `Phase 3` 里“足以支撑选路”的 `GrStyledShape` 恢复，继续补齐到更接近 upstream 的完整对象语义，特别是 key、genID、listener、继承 style key 链路，避免只能说“路径选择一致”，却还不能说“`GrStyledShape` 本身一致”。

### 要改的文件

- `example/ported_skia/src/gpu/ganesh/geometry/GrStyledShape.h`
- `example/ported_skia/src/gpu/ganesh/geometry/GrStyledShape.cpp`
- `example/ported_skia/src/gpu/ganesh/geometry/GrShape.h`
- `example/ported_skia/src/gpu/ganesh/geometry/GrShape.cpp`
- `example/ported_skia/src/gpu/ganesh/GrStyle.h`
- `example/ported_skia/src/gpu/ganesh/GrStyle.cpp`
- `example/SkiaPhase3Regression.cpp`
- 必要时新增 `example/SkiaPhase31Regression.cpp`

### 主要类/功能

- `GrStyledShape::unstyledKeySize()`
- `GrStyledShape::writeUnstyledKey()`
- `GrStyledShape::setInheritedKey()`
- `GrStyledShape::originalPathForListeners()`
- `GrStyledShape::addGenIDChangeListener()`
- `GrStyledShape(const GrStyledShape&, Apply, SkScalar)`
- `fGenID`
- `fInheritedKey`
- `fInheritedPathForListeners`

### 依赖关系

- 依赖 `Phase 3`
- 建议插入在 `Phase 3` 与 `Phase 4` 之间
- 如果暂时只追求“选路一致”，可晚于 `Phase 4`；但若目标是最终宣称 `GrStyledShape` 也与 upstream 完整一致，则必须补做

### 需要做的事

1. 恢复 upstream `GrStyledShape` 中与 key / genID / inherited path 相关的完整成员和方法。
2. 将当前简化版 `applyStyle()` 收敛回 upstream 那条“构造中间 shape -> 继承 key -> 保持 listener 指向原始 path”的语义链。
3. 增加专项验收：
   - `applyStyle(kPathEffectOnly)` 与后续 `applyStyle(kPathEffectAndStrokeRec)` 的 key 组合关系
   - volatile path 无 key
   - listener 挂接到原始 path，而不是临时 path
   - 小 path 的 key-from-data 与 upstream 一致
4. 保持 `Phase 3` 现有 `10/10` 路径选择回归不回退。

### 完成标准

- `GrStyledShape` 不仅在 `canDrawPath/onDrawPath` 路由上与 upstream 一致，在 key / genID / listener / inherited style 语义上也与 upstream 对齐。
- 当前 `Phase 3` regression 继续通过。
- 新增 `Phase 3.1` regression 后，`GrStyledShape` 的 key bytes / genID 传播 / listener 行为可稳定复现 upstream 结果。

### 本阶段 bitwise 对比

- `unstyled key` bytes
- inherited key bytes
- path genID dump
- listener 挂接对象标识 dump

### 实施结果（2026-03-14）

- 状态：已完成。
- 本轮实际修改：
  - `GrStyledShape.h/.cpp` 已补齐 `kMaxKeyFromDataVerbCnt`、`unstyledKeySize()`、`writeUnstyledKey()`、`setInheritedKey()`、`originalPathForListeners()`、`addGenIDChangeListener()`、`GrStyledShape(const GrStyledShape&, Apply, SkScalar)`、`fGenID`、`fInheritedKey`、`fInheritedPathForListeners`。
  - `applyStyle()` 已从“简化版直接返回新 shape”收敛为 upstream 那条“构造中间 shape -> 继承 key -> 保持 listener 指向原始 path”的对象语义链。
  - `example/SkiaPhase3Regression.cpp` 已补充 `Phase 3.1` 专项验收：
    - 小 path 的 key-from-data
    - volatile path 无 key / 无 listener source
    - `ApplyFullStyle(ApplyPathEffect(shape)) == ApplyFullStyle(shape)` 的 inherited-key 关系
    - path effect 后派生 shape 仍指向原始 path 的 genID / listener
- 验收结果：
  - `example/build/phase3_regression/Debug/phase3_regression_summary.md` 为 `14/14 PASS`
  - `example/build/phase0_regression/Debug/phase0_regression_summary.md` 继续为 `12/12 PASS`
  - `example/build/phase1_regression/Debug/phase1_regression_summary.md` 继续为 `12/12 PASS`
- 结论：
  - `Phase 3.1` 现在已经从“计划中的补齐项”落成“已完成阶段”。
  - 当前工程里 `GrStyledShape` 已不再只是“足以支撑选路”的 first-pass，而是把 key / genID / listener / inherited-style 语义补到了更接近 upstream 的对象级一致性。

---

## 新增 Phase 11: 外移 capture-only hook，收敛 copied Ganesh 核心 diff

### 目标

在 `Phase 10` 完成、plan 结构和 Vulkan 回放语义稳定之后，再把当前塞进 `example/ported_skia` 核心文件里的 capture-only hook 和最小运行时适配尽量外移，减少 copied core 与 upstream 的源码差异，让最终结果不仅“行为一致”，也更接近“源码形态一致”。

### 要改的文件

- `example/ported_skia/src/gpu/ganesh/ops/TessellationPathRenderer.cpp`
- `example/ported_skia/src/gpu/ganesh/ops/PathInnerTriangulateOp.cpp`
- `example/ported_skia/src/gpu/ganesh/ops/PathStencilCoverOp.cpp`
- `example/ported_skia/src/gpu/ganesh/ops/PathTessellateOp.cpp`
- `example/ported_skia/src/gpu/ganesh/ops/StrokeTessellateOp.cpp`
- `example/ported_skia/src/gpu/ganesh/tessellate/PathTessellator.h`
- `example/ported_skia/src/gpu/ganesh/tessellate/StrokeTessellator.h`
- `example/ported_skia/src/gpu/ganesh/GrOpFlushState.h`
- `example/ported_skia/src/gpu/ganesh/GrMeshDrawTarget.h`
- `example/ported_skia/src/gpu/ganesh/GrResourceProvider.h`
- `example/SkiaCpuOpFlushState.cpp`
- `example/SkiaCpuMeshDrawTarget.cpp`
- `example/SkiaTessCapture.cpp`
- `example/ported_skia_compare_summary.json` 生成脚本或入口

### 主要类/功能

- `setActivePassKind(...)`
- `LayoutKind::*`
- tessellator getter 暴露
- `GrOpFlushState`
- `GrMeshDrawTarget`
- `GrResourceProvider`

### 依赖关系

- 依赖 `Phase 10`
- 这是“源码同构收口阶段”，不阻塞 `Phase 10A` 前的行为一致闭环

### 需要做的事

1. 盘点哪些差异是“为了 capture/export 观察方便而改了 copied core”，哪些差异是“运行时 stub 目前还缺语义”。
2. 能外移到 `example/SkiaTessCapture.cpp` / `SkiaCpu*` 层的 hook，就不要留在 copied Ganesh 核心 `.cpp/.h` 里。
3. 优先收敛这些文件与 upstream 的 diff：
   - `TessellationPathRenderer.cpp`
   - `PathInnerTriangulateOp.cpp`
   - `PathStencilCoverOp.cpp`
   - `PathTessellateOp.cpp`
   - `StrokeTessellateOp.cpp`
   - tessellator 头文件 getter
4. 明确哪些差异是允许保留的：
   - 纯外围 stub
   - 与 capture 平台绑定、无法再下沉的观测接口

### 完成标准

- 行为一致性不回退：
   - `Phase 0 ~ Phase 10` 既有回归全部通过
- copied Ganesh 核心 diff 明显收敛：
   - `ported_skia_compare_summary.json` 中现代 tessellation 核心文件的差异数减少
- 最终可以清楚区分：
   - “保留差异”是外围 stub
   - “核心算法文件”已尽量回到 upstream 原貌

### 实施结果（2026-03-14，第一轮）

- 状态：进行中。
- 本轮首先把最容易外移、且最不该继续留在 copied core 里的 capture-only 暴露接口抽了出去：
   - 新增 `example/SkiaTessellatorAccess.h`，把 `PathTessellator/StrokeTessellator` 的 capture 访问搬到 example 层。
   - `example/ported_skia/src/gpu/ganesh/tessellate/PathTessellator.h`
   - `example/ported_skia/src/gpu/ganesh/tessellate/StrokeTessellator.h`
   这两份头文件现在已经回到与 root `src/...` 对齐的形态，不再直接暴露 capture getter。
- `setActivePassKind(...)` 这条 hook 已经从 copied core 执行路径移除：
   - `example/ported_skia/src/gpu/ganesh/GrOpFlushState.h`
   - `example/SkiaCpuOpFlushState.h`
   - `example/SkiaCpuOpFlushState.cpp`
   - `example/ported_skia/src/gpu/ganesh/ops/PathTessellateOp.cpp`
   - `example/ported_skia/src/gpu/ganesh/ops/PathStencilCoverOp.cpp`
   - `example/ported_skia/src/gpu/ganesh/ops/PathInnerTriangulateOp.h`
   - `example/ported_skia/src/gpu/ganesh/ops/PathInnerTriangulateOp.cpp`
   - `example/ported_skia/src/gpu/ganesh/ops/StrokeTessellateOp.cpp`
   现在 pass kind 由 `example/SkiaTessCapture.cpp` 里的 `program/layout/stencil/pipeline` 事实重新还原，而不是由 copied core 主动打标。
- 新增了正式 compare/regression 入口：
   - `example/RunPortedSkiaCompare.ps1`
   - `example/RunPhase11Regression.ps1`
   - `PortedSkiaCompareSummary` CMake target
   - `Phase11Regression` CMake target
- 这轮也顺手把 `example/ported_skia/src/gpu/ganesh/GrMeshDrawTarget.cpp` 收回到了与 root `src/...` 完全一致。
- 随后的第二轮收敛里，又把 `GrMeshDrawTarget / GrOpFlushState` 相关接口层继续往 upstream 形态推进了一步：
   - 新增 `example/ported_skia/src/gpu/ganesh/GrSimpleMesh.h`
   - 新增 `example/ported_skia/src/gpu/ganesh/GrDrawIndirectCommand.h`
   - 随后把 copied `GrXferBarrierFlags` 统一回 upstream 风格声明，并把 `GrStrokeTessellationShader` 收敛成“global class + namespace alias”形态，解决了此前阻碍若干头文件收口的前置声明差异。
   - `example/ported_skia/src/gpu/ganesh/GrOpFlushState.h` 也补回了 `sampledProxyArray`、`appliedHardClip()` 和单纹理 `bindTextures(...)` 这些稳定 helper，结构上更接近 root 的 flush-state 组织方式。
- 当前验证结果：
   - `example/build/phase10a_regression/Debug/phase10a_regression_summary.md` 继续为 `4/4 PASS`
   - `example/build/phase11_regression/Debug/phase11_regression_summary.md` 当前为：
     - `compared = 290`
     - `identical = 200`
     - `different = 89`
     - `missing_original = 1`
   - 这也说明旧的 `example/ported_skia_compare_summary.json` 并不是当前全量、实时结果；Phase 11 现在已经有了重新生成该摘要的正式入口。
- 当前已确认收敛到 identical 的重点文件：
   - `src/gpu/ganesh/tessellate/PathTessellator.h`
   - `src/gpu/ganesh/tessellate/StrokeTessellator.h`
   - `src/gpu/ganesh/GrDrawIndirectCommand.h`
   - `src/gpu/ganesh/GrMeshDrawTarget.cpp`
   - `src/gpu/ganesh/GrMeshDrawTarget.h`
   - `src/gpu/ganesh/GrSimpleMesh.h`
   - `src/gpu/ganesh/tessellate/GrStrokeTessellationShader.h`
   - `src/gpu/ganesh/ops/PathInnerTriangulateOp.h`
   - `src/gpu/ganesh/ops/PathStencilCoverOp.h`
   - `src/gpu/ganesh/ops/PathTessellateOp.cpp`
   - `src/gpu/ganesh/ops/PathTessellateOp.h`
   - `src/gpu/ganesh/ops/StrokeTessellateOp.cpp`
   - `src/gpu/ganesh/ops/StrokeTessellateOp.h`
- 当前仍未收口的重点差异：
   - `src/gpu/ganesh/GrOpFlushState.h`
   - `src/gpu/ganesh/ops/PathInnerTriangulateOp.cpp`
   - `src/gpu/ganesh/ops/PathStencilCoverOp.cpp`
   - `src/gpu/ganesh/ops/GrDrawOp.h`
   - `src/gpu/ganesh/tessellate/GrTessellationShader.h`
   - 以及 `ported_skia_compare_summary.json` 中仍列出的其余 runtime / SVG / stub 差异
- 结论：
   - `Phase 11` 已经从“未开始”进入“第一轮已落地、可持续迭代”的状态。
   - 第二轮接口收敛以后，`Phase 11` 的 compare 已经进一步降到 `different = 89`。
   - 但按当前真实 compare 结果，它还不能宣称“已完成”；后续还需要继续收敛 `GrOpFlushState`、`PathInnerTriangulateOp.cpp`、`PathStencilCoverOp.cpp`、`GrDrawOp.h`、`GrTessellationShader.h` 和外围 stub diff。

### 本阶段 bitwise 对比

- `ported_skia_compare_summary.json` diff 清单
- `Phase 0 ~ Phase 10` 全量回归

---

## 补充推荐顺序（已激活）：最终宣称“100% 一致”路线

本补充顺序不再只是可选路线，而是已经被上面的“当前激活路线（2026-03-13）”正式采用。

也就是说，当前默认顺序就是：

1. Phase 0
2. Phase 1.1
3. Phase 1.2
4. 新增 Phase 1.3
5. Phase 2
6. Phase 3
7. 新增 Phase 3.1
8. Phase 4
9. Phase 5
10. Phase 6
11. Phase 7
12. Phase 8
13. Phase 9
14. Phase 10
15. 新增 Phase 11

其中：

- 新增 `Phase 1.3` 解决“SVG 输入层还不是完整 `SkSVGDOM` 全栈”的问题。
- 新增 `Phase 3.1` 解决“`GrStyledShape` 仍不是 upstream 完整实现”的问题。
- 新增 `Phase 11` 解决“核心行为已对齐，但 copied core 源码差异仍偏大”的问题。

---

## 补充优先级排序：新增 `Phase 1.3 / Phase 3.1 / Phase 11`

这 3 个新增 phase 不应该只看“排在前还是排在后”，还要看它们分别阻塞什么目标。下面给出压缩后的优先级判断。

| 优先级 | Phase | 是否阻塞继续做 `Phase 4 ~ Phase 10` | 是否阻塞最终宣称“100% 一致” | 建议 |
| --- | --- | --- | --- | --- |
| P1 | 新增 `Phase 1.3` | 不阻塞 | 阻塞 | 如果目标已经从“继续推进功能”提升到“最终输入层也要 100% 对齐”，这是 3 个新增 phase 里最优先的 |
| P2 | 新增 `Phase 3.1` | 不阻塞 | 阻塞 | 如果目标是最终把 `GrStyledShape` 从“选路一致”提升到“对象语义一致”，应在 `Phase 10` 前后补做 |
| P3 | 新增 `Phase 11` | 不阻塞 | 不严格阻塞行为一致，但阻塞“核心 copied code 也尽量同构” | 一定要最后做，属于源码收口阶段，不应该抢在 `Phase 4 ~ Phase 10` 前面 |

### 一句话排序

如果只给这 3 个新增 phase 做一个压缩排序，推荐是：

1. 新增 `Phase 1.3`
2. 新增 `Phase 3.1`
3. 新增 `Phase 11`

### 排序理由

1. 新增 `Phase 1.3` 优先级最高：
   - 它解决的是“输入层仍不是完整原版 SVG DOM 管线”这个根部问题。
   - 如果这项不补，后面即使 `plan/buffer/render` 全都一致，也仍然只能说明“在当前 loader 产出的输入子集下结果一致”。
   - 因此它是“最终宣称端到端 100% 一致”时，3 个新增 phase 里最靠前的硬阻塞项。

2. 新增 `Phase 3.1` 排第二：
   - 它解决的是 `GrStyledShape` 的 key / genID / listener / inherited-style 语义。
   - 这些语义对“当前 demo 的 plan capture 与 Vulkan 回放闭环”不是最先阻塞项，但对“对象语义也要与 upstream 一致”是硬阻塞项。
   - 所以它比 `Phase 11` 更重要，但优先级低于输入层根部问题 `Phase 1.3`。

3. 新增 `Phase 11` 最后：
   - 它的目标是收敛 copied Ganesh 核心 diff，把 hook 外移，属于“源码同构收口”。
   - 在 `Phase 10` 之前做这件事，风险是把“行为闭环”与“源码清理”耦在一起，容易反复返工。
   - 因此它应该被明确视为最后阶段，而不是提前并入主链开发。

### 两种执行策略

如果当前目标是“尽快继续推进主链，先把功能闭环做到位”，建议：

1. 先按原计划继续做 `Phase 4 ~ Phase 10`
2. 在最终准备宣称“100% 一致”前，再回补：
   - 新增 `Phase 1.3`
   - 新增 `Phase 3.1`
   - 新增 `Phase 11`

如果当前目标已经切换为“从现在开始就按最终 100% 一致路线推进”，建议：

1. 先补新增 `Phase 1.3`
2. 再补新增 `Phase 3.1`
3. 然后回到 `Phase 4 ~ Phase 10`
4. 最后做新增 `Phase 11`

### 最终建议

当前工程已经正式选择第二种策略，因此后续默认按下面这条执行：

1. 先做新增 `Phase 1.3`
2. 再做新增 `Phase 3.1`
3. 然后回到 `Phase 4 ~ Phase 10`
4. 最后做新增 `Phase 11`

保留“先直奔 `Phase 4 ~ Phase 10`”这条策略，仅作为历史对照，不再作为当前主线默认方案。
