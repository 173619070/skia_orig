# SkiaPathMeshCopiedDemo 与原版 Skia 现代 GPU Tessellation 对比分析

## 1. 结论先说

结论分两层：

1. 如果问题是“`example/ported_skia` 里拷贝过来的 Ganesh 现代 GPU Tessellation 核心源码，是否和原版 Skia 保持 100% 一致”，答案是：
   - 核心算法文件大部分是完全一致的。
   - 仓库里现有对照结果显示：`181` 个文件完全一致，`17` 个文件有差异，且没有缺失文件。完整清单见 `example/ported_skia_compare_summary.json`。
   - 第 4 条链路真正负责 patch 生成、Wang's formula 分段级别估计、PathInnerTriangulateOp / PathStencilCoverOp / PathTessellateOp / StrokeTessellateOp 路由的关键 `.cpp` 基本都保持原样。

2. 如果问题是“整个 `SkiaPathMeshCopiedDemo` 工程，从 SVG 输入到 Vulkan 输出，是否与原版 Skia 的现代 GPU Tessellation 流程 100% 一致”，答案是：
   - 不是。
   - 这个 demo 的“核心 tessellation 决策与 patch 生成逻辑”高度贴近原版 Ganesh。
   - 但“运行时环境、描边输入、GPU 执行后端、额外辅助几何”都不是原版 Skia 的原生实现，因此整体结构和完整流程不能判定为 100% 等价。

另外，当前工程拷贝的是 **Ganesh modern tessellation** 子集，不是 Graphite。`example/ported_skia` 里对应代码都在 `src/gpu/ganesh/...`，没有 Graphite tessellation 子树。

---

## 2. 原版 Skia 四条主链路确认

你的“四条主链路”判断，与当前仓库源码是一致的。

### 2.1 Ganesh 传统三角化填充

原版入口与 6 阶段说明在：

- `src/gpu/ganesh/geometry/GrTriangulator.h:39`
- `src/gpu/ganesh/geometry/GrTriangulator.h:72`

可以直接确认：

- `GrTriangulator::PathToTriangles`
- `pathToContours`
- `simplify`
- `tessellate`
- `polysToTriangles`

对应实现位置：

- `src/gpu/ganesh/geometry/GrTriangulator.cpp:547`
- `src/gpu/ganesh/geometry/GrTriangulator.cpp:1481`
- `src/gpu/ganesh/geometry/GrTriangulator.cpp:1586`
- `src/gpu/ganesh/geometry/GrTriangulator.cpp:1736`
- `src/gpu/ganesh/geometry/GrTriangulator.cpp:1760`
- `src/gpu/ganesh/geometry/GrTriangulator.cpp:1831`

这条链路就是你说的“传统三角化填充”。

### 2.2 CPU 光栅填充（扫描线）

原版入口与边构建在：

- `src/core/SkScan_Path.cpp:392`
- `src/core/SkScan_Path.cpp:604`
- `src/core/SkEdgeBuilder.cpp:346`

源码清楚显示：

- `SkScan::FillPath`
- `sk_fill_path`
- `SkBasicEdgeBuilder::buildEdges`
- 然后进入 edge list / scanline walk

这条链路不经过 `GrTriangulator`。

### 2.3 PathMeasure / ContourMeasure

原版递归细分位置在：

- `src/core/SkContourMeasure.cpp:224`
- `src/core/SkContourMeasure.cpp:285`
- `src/core/SkContourMeasure.cpp:360`

对应关系就是：

- `SkContourMeasureIter::Impl::buildSegments`
- `compute_quad_segs`
- `compute_cubic_segs`

这条链路是测长/取点，不是填充渲染。

### 2.4 现代 GPU Tessellation

原版 Ganesh 现代 tessellation 主入口与关键分支在：

- `src/gpu/ganesh/ops/TessellationPathRenderer.cpp:92`
- `src/gpu/ganesh/ops/TessellationPathRenderer.cpp:194`

可以确认当前 Ganesh 流程是：

- `TessellationPathRenderer::onDrawPath`
- 先 `ChopPathIfNecessary`
- 描边走 `StrokeTessellateOp`
- 凸填充走 `PathTessellateOp`
- 非凸填充根据启发式在 `PathInnerTriangulateOp` 与 `PathStencilCoverOp` 之间选路

关键下游位置：

- `src/gpu/ganesh/ops/PathInnerTriangulateOp.cpp:245`
- `src/gpu/ganesh/ops/PathInnerTriangulateOp.cpp:435`
- `src/gpu/ganesh/ops/PathInnerTriangulateOp.cpp:455`
- `src/gpu/ganesh/ops/PathInnerTriangulateOp.cpp:473`
- `src/gpu/ganesh/ops/PathStencilCoverOp.cpp:164`
- `src/gpu/ganesh/ops/PathStencilCoverOp.cpp:256`
- `src/gpu/ganesh/ops/PathStencilCoverOp.cpp:299`
- `src/gpu/ganesh/ops/PathStencilCoverOp.cpp:354`
- `src/gpu/ganesh/tessellate/PathTessellator.cpp:167`
- `src/gpu/ganesh/tessellate/PathTessellator.cpp:255`
- `src/gpu/ganesh/tessellate/StrokeTessellator.cpp:168`

因此，“Google Skia 的展平流程”并不是唯一一条；如果专指现代 GPU tessellation，那么你当前工程对应的是第 4 条，而且更准确地说是 **Ganesh 的 modern tessellation 实现**。

---

## 3. SkiaPathMeshCopiedDemo 实际走的是哪条链路

### 3.1 填充路径

对 fill path，demo 主路径确实是在复刻第 4 条链路。

实际入口在：

- `example/SkiaPathMeshCopiedDemo.cpp:1689`
- `example/SkiaPathMeshCopiedDemo.cpp:1705`
- `example/SkiaTessCapture.cpp:1523`

实际流程是：

1. SVG 填充路径以 cubic/path verb 形式保留：
   - `example/SkiaSvgPathLoader.cpp:61`
   - `example/SkiaSvgPathLoader.cpp:268`
2. `CapturePathDrawPlanOriginalSkia(...)`
3. 进入拷贝版 `TessellationPathRenderer::drawPath(...)`
4. 由拷贝版 `PathTessellateOp` / `PathInnerTriangulateOp` / `PathStencilCoverOp` / `StrokeTessellateOp` 完成 `onPrepare/onExecute`
5. 由 CPU stub flush state 把 patch / fan / bbox / hull 数据抓出来
6. 转成 `TessCapturePlan`
7. 上传到 Vulkan：
   - `example/SkiaPathMeshCopiedDemo.cpp:1804`
   - `example/SkiaTessPlanVk.cpp:116`
8. 再由自定义 Vulkan 执行器回放：
   - `example/SkiaPathMeshCopiedDemo.cpp:2677`
   - `example/SkiaVkTessPlanExecutor.cpp:565`

所以，fill 的“选路 + patch 生成 + pass 拆分”与原版 Ganesh modern tessellation 非常接近。

### 3.2 描边路径

对 stroke path，当前已经比最初版本更接近原版现代 tessellation，但仍不是 100% 等价。

`Phase 1.2` 与 `Phase 2` 完成后，描边主链已经不再依赖 NanoSVG，也不再先把 SVG stroke 展平成 polyline 再喂给 `StrokeTessellateOp`。当前 loader 改为基于 copied Skia parser 组件：

- `SkDOM`
- `SkXMLParser`
- `SkSVGAttributeParser`
- `SkParsePath::FromSVGString(...)`

并在导入阶段直接构造与原版 SVG 图元语义一致的 `SkPath`：

- `<line>` -> `SkPath::Line(...)`
- `<rect>` / rounded `<rect>` -> `SkPath::RRect(...)`
- `<polyline>` / `<polygon>` -> line-based `SkPath`
- `<circle>` -> `SkPath::Circle(...)`
- `<ellipse>` -> `SkPath::Oval(...)`
- `<path d="...">` -> `SkParsePath::FromSVGString(...)`

当前 `SvgStrokePath.skPath` 会直接保留这条 loader 产出的原始路径，`StrokeTessellateOp` 主链看到的已经不再是 loader 预展平出来的折线。现有验收结果也表明基础图元语义已保留，例如：

- `primitive_line_stroke.direct.pathsig.txt` 为 `verbsText=M,L`
- `primitive_circle_fill.direct.pathsig.txt` 为 `verbsText=M,O,O,O,O,Z`，`conicWeightCount=4`
- `SkiaOfficialPatchDump` 对 `primitive_rect_fill.svg` 也已能输出 `4` 个 `wedge` patches，不再因 line-only fill 失败

但这一层仍然不是“完整原版 `modules/svg` DOM 管线”本身。当前实现是“copied Skia XML/SVG parser + 手写 DOM 遍历/图元映射”的子集实现，而不是直接拷贝 `SkSVGDOM` / `SkSVGNode::asPath()` 全栈；因此在复杂 SVG 特性覆盖面上，仍不能认定与原版 100% 等价。

---

## 4. 哪些地方和原版 100% 一致

这里的“100% 一致”指源码内容一致，或除行尾/空白外逻辑一致。

### 4.1 第 4 条链路的核心调度与 patch 生成 `.cpp`

这些是最关键的 modern tessellation 核心文件，`ported_skia_compare_summary.json` 显示它们与原版一致：

- `example/ported_skia/src/gpu/ganesh/ops/TessellationPathRenderer.cpp`
- `example/ported_skia/src/gpu/ganesh/ops/PathInnerTriangulateOp.cpp`
- `example/ported_skia/src/gpu/ganesh/ops/PathStencilCoverOp.cpp`
- `example/ported_skia/src/gpu/ganesh/ops/PathTessellateOp.cpp`
- `example/ported_skia/src/gpu/ganesh/ops/StrokeTessellateOp.cpp`
- `example/ported_skia/src/gpu/ganesh/tessellate/PathTessellator.cpp`
- `example/ported_skia/src/gpu/ganesh/tessellate/StrokeTessellator.cpp`

这部分决定了：

- `onDrawPath` 的分流逻辑
- 非凸 fill 走 `PathInnerTriangulateOp` 还是 `PathStencilCoverOp`
- `PathCurveTessellator` / `PathWedgeTessellator` / `StrokeTessellator` 的 patch 写入方式

### 4.2 Wang's formula 与 fixed-count 拓扑

以下文件是第 4 条链路的数学和模板基础，也是一致的：

- `example/ported_skia/src/gpu/tessellate/WangsFormula.h`
- `example/ported_skia/src/gpu/tessellate/Tessellation.cpp`
- `example/ported_skia/src/gpu/tessellate/Tessellation.h`
- `example/ported_skia/src/gpu/tessellate/FixedCountBufferUtils.cpp`
- `example/ported_skia/src/gpu/tessellate/FixedCountBufferUtils.h`
- `example/ported_skia/src/gpu/tessellate/MidpointContourParser.h`
- `example/ported_skia/src/gpu/tessellate/MiddleOutPolygonTriangulator.h`

也就是说：

- curve/wedge/stroke patch 的基础写法
- resolve level 的估计
- fixed-count vertex/index 模板生成

这些核心算法没有被你改掉。

### 4.3 非 modern tessellation 的其他原版模块

还有一大批基础模块也是直接拷贝未改，包括但不限于：

- `example/ported_skia/src/gpu/ganesh/geometry/GrTriangulator.cpp`
- `example/ported_skia/src/gpu/ganesh/geometry/GrTriangulator.h`
- `example/ported_skia/src/gpu/ganesh/geometry/GrPathUtils.cpp`
- `example/ported_skia/src/core/SkPath.cpp`
- `example/ported_skia/src/core/SkPathPriv.cpp`
- `example/ported_skia/src/core/SkStroke.cpp`
- `example/ported_skia/src/core/SkStrokeRec.cpp`

虽然你主流程不选第 1 条链路，但相关基础类仍然多数保持原样。

---

## 5. 哪些地方有差异

### 5.1 `ported_skia` 不是完整原版 Ganesh 运行时，而是“核心算法 + 最小运行时 stub”

差异最大的不是核心 tessellation `.cpp`，而是 Ganesh 的外围运行时被缩成了最小接口。

典型文件：

- `example/ported_skia/src/gpu/ganesh/GrMeshDrawTarget.h`
- `example/ported_skia/src/gpu/ganesh/GrOpFlushState.h`
- `example/ported_skia/src/gpu/ganesh/GrResourceProvider.h`
- `example/ported_skia/src/gpu/ganesh/GrGpuBuffer.h`
- `example/ported_skia/src/gpu/ResourceKey.h`
- `example/ported_skia/include/private/gpu/ganesh/GrTypesPriv.h`
- `example/ported_skia/include/gpu/ganesh/GrTypes.h`

这些文件不是“小修小改”，而是大幅裁剪后的 CPU-only / capture-only 版本。它们的作用是：

- 让 `PathInnerTriangulateOp` / `PathStencilCoverOp` / `PathTessellator` 等原版核心代码还能编译
- 但不再连接 Skia 真正的 GPU backend、resource cache、render pass、upload path

所以，**算法核心保留了，运行时骨架已经不是原版 Ganesh。**

### 5.2 `PathTessellator.h` / `StrokeTessellator.h` 被加了导出 getter

这两个文件的改动偏“观测/抓取”而不是改算法：

- `example/ported_skia/src/gpu/ganesh/tessellate/PathTessellator.h`
- `example/ported_skia/src/gpu/ganesh/tessellate/StrokeTessellator.h`

改动内容主要是：

- 暴露 `vertexChunks()`
- 暴露 `maxVertexCount()`
- 暴露 fixed template buffer getter

这不会改变核心 patch 生成算法，但说明当前工程是在“把原版 tessellator 变成可导出/可回放的数据源”。

### 5.3 `SkPaint.cpp` 已经不是纯空 stub，但仍只是最小实现

这里差异非常明确：

- `example/ported_skia/src/core/SkPaint.cpp`

当前实现已经补上了 Phase 3 需要的最小子集：

- ctor / dtor / copy / move
- `setPathEffect()` / `refPathEffect()`
- `setStyle`
- `setStrokeWidth`
- `setStrokeMiter`
- `setStrokeCap`
- `setStrokeJoin`
- `canComputeFastBounds()` / `computeFastBounds()`

这意味着：

- 它已经足够支撑 `GrStyle(const SkPaint&)`、generic path-effect 观察/应用、以及 Phase 3 的 style regression；
- 但它依然不是完整原版 `SkPaint`，颜色空间、shader、blender、filter 等语义仍未补齐。

所以，这一块已经从“纯运行时 stub”推进到了“最小可用 runtime”，但还不能认定与原版 `SkPaint` 100% 一致。当前 `example/build/phase3_regression/Debug/phase3_regression_summary.md` 已对 `GrStyle(const SkPaint&)`、generic path-effect bounds/apply、dash metadata/key、line dash filter、失败回退和 renderer 拒绝路径做了 `10/10 PASS` 的专项验收。

### 5.4 SVG 输入层已移除 NanoSVG 主链，但仍不是完整原版 Skia SVG DOM

这仍然是当前工程与原版流程的重要结构差异。

当前工程已经不再让 NanoSVG 先把基础图元标准化成 `NSVGpath`。`SkiaSvgPathLoader.cpp` 现在基于 copied Skia parser 组件解析 XML / style / `d` 字符串，并直接按图元类型写入 `SkPath`。从 path signature 结果看，`<line>`、`<rect>`、`<circle>`、`<polyline>` 等基础图元的 verb 语义已经与原版预期对齐。

但它与原版 `modules/svg` 仍有结构差异。原版的做法是保留 SVG 图元语义，到需要 path 表达时由各节点自己的 `onAsPath()` / `asPath()` 转成对应 `SkPath`：

- `SkSVGLine::onAsPath()` -> `SkPath::Line(...)`
- `SkSVGRect::onAsPath()` -> `SkPath::RRect(...)`
- `SkSVGPoly::onAsPath()` -> `SkPath::Polygon(...)`
- `SkSVGCircle::onAsPath()` -> `SkPath::Circle(...)`
- `SkSVGEllipse::onAsPath()` -> `SkPath::Oval(...)`
- `SkSVGPath::onAsPath()` -> `SkParsePath::FromSVGString(...)` 的结果

当前 demo 则是 copied parser + 手写 DOM 遍历/样式归并/图元映射，尚未直接搬运完整 `SkSVGDOM` 节点体系。因此：

- 基础图元语义已经基本对齐
- 但 SVG feature coverage 仍是子集实现
- 这部分差异已经从“输入几何被错误标准化”收敛成“输入管线不是完整原版 DOM 实现”

### 5.5 demo 还保留了一条自写 CPU flatten + triangle pipeline 辅助分支

关键位置：

- `example/SkiaPathMeshCopiedDemo.cpp:165`
- `example/SkiaPathMeshCopiedDemo.cpp:195`
- `example/SkiaPathMeshCopiedDemo.cpp:236`
- `example/SkiaPathMeshCopiedDemo.cpp:1448`
- `example/SkiaPathMeshCopiedDemo.cpp:2677`

这里能看到两件事：

1. demo 里有自写的 `FlattenQuadRecursive` / `FlattenCubicRecursive` / `ExtractPathContours`
2. `RecordCommandBuffer(...)` 里除了执行 `m_planExecutor->execute(...)` 的 tessellation pass，还会继续走一套普通 triangle pipeline，绘制 `m_vertices/m_indices`

而 `m_vertices/m_indices` 在 `BuildMeshFromSvgShapes(...)` 里主要来自 `rawStrokeVertices/rawStrokeIndices`，也就是自写 stroke mesh。

所以最终画面不是“只靠原版 modern tessellation pass 输出”，而是：

- 一部分来自捕获下来的 tessellation plan
- 一部分来自 demo 自己的 CPU 描边三角网格

这在结构上已经明显偏离原版 Skia。

### 5.6 `CaptureStrokeTessellatorPrepareOriginalSkia(...)` 的导出是简化版

位置：

- `example/SkiaCpuMeshDrawTarget.cpp:758`

这里明确写了：

- 直接手工导出 `vertexChunks`
- `fixed index buffers` 没有完整抓取
- draw command 也是按 chunk 手工拼出来

这说明：

- `StrokeTessellator.cpp` 本身虽然没改算法，
- 但“如何把它导出为当前 demo 可回放的数据结构”这一步不是原版 Skia 的原生结构。

---

## 6. 最终判定

### 6.1 哪些部分可以认定为 100% 一致

可以认定为 100% 一致，或逻辑等价到只差空白/行尾的部分：

- Ganesh modern tessellation 的核心调度与 patch 生成 `.cpp`
- Wang's formula / fixed-count tessellation 基础模块
- 非凸 fill 下 `PathInnerTriangulateOp` / `PathStencilCoverOp` 的原版算法主体
- `PathCurveTessellator` / `PathWedgeTessellator` / `StrokeTessellator` 的核心 `.cpp`

### 6.2 哪些部分不能认定为 100% 一致

不能认定为 100% 一致的部分：

- `ported_skia` 的 Ganesh 运行时外围接口与资源系统
- `GrStyle` / `GrStyledShape` 已经恢复到第三轮选路语义：simple fill / hairline / simplify / styledBounds / generic path-effect observe+apply / applyStyle fallback / dash metadata-key / line-point dash simplify 都已接回；剩余缺口主要是完整 `SkFlattenable` 序列化链和任意曲线路径的完整原版 dash filter
- demo 的 CPU capture / 导出 / 回放层
- demo 的 Vulkan 执行后端
- SVG 输入层虽然已移除 NanoSVG 主链，并保留了基础图元语义，但仍不是完整原版 `SkSVGDOM` / `SkSVGNode::asPath()` 管线
- demo 额外的 CPU stroke triangle 分支
- `SkPaint.cpp` 这类仍然只是“最小实现”而非完整原版的基础运行时

### 6.3 一句话判断

最准确的判断是：

- **`SkiaPathMeshCopiedDemo` 不是“完整原版 Skia modern GPU tessellation 的 100% 等价移植”。**
- **它是“原版 Ganesh modern tessellation 核心源码 + 最小 Ganesh stub 运行时 + CPU capture 导出层 + 自定义 Vulkan 回放层”的组合。**
- **对 fill/stroke tessellation 主链来说，算法已经非常接近原版；SVG 输入层的基础图元语义也已基本对齐，但整套 SVG DOM 管线仍是 copied parser + 手写子集实现，不是完整原版 `modules/svg`。**
- **`SkiaOfficialPatchDump` 这类低层 oracle 也已经补上了 primitive fill 的 `wedge` patch 覆盖，但它仍不是完整 `TessellationPathRenderer -> Op -> Tessellator` 高层 oracle。**

---

## 7. 补充说明

如果你后续要把这个工程继续往“更接近原版 modern GPU tessellation”推进，优先级最高的不是再改 `PathTessellator.cpp`，而是：

1. 继续把当前 copied parser loader 向完整原版 `SkSVGDOM` / `SkSVGNode::asPath()` 体系收敛，减少手写 DOM 遍历、样式归并和 feature 子集带来的差异。
2. 继续确保 stroke 主链始终保留原始 quad/conic/cubic 输入，不再回退到 polyline。
3. 逐步减少 `SkiaPathMeshCopiedDemo.cpp` 里的自写 CPU stroke mesh 依赖，让最终输出尽量只由 tessellation plan 回放产生。
4. 继续缩小 `GrMeshDrawTarget` / `GrOpFlushState` / `GrResourceProvider` 的 stub 与原版接口之间的语义差距。

这样你得到的就不只是“核心算法相似”，而会越来越接近“完整流程相似”。
