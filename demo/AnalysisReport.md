# PathMeshCopiedSkiaDemo / PathMeshCopiedRuntime 流程与原理总结

## 1. 总体结论

这套代码不是一个“把 SVG 直接 CPU 展平成三角形再画出来”的普通 Demo，而更像是一个从原版 Skia Ganesh Path Tessellation 链路中拆出来的最小运行时：

- `PathMeshCopiedSkiaDemo` 负责窗口、Vulkan 设备、swapchain、shader 模块、命令录制与呈现。
- `PathMeshCopiedRuntime` 负责最小 Skia 子集、SVG 解析、路径表达、Ganesh Tessellation 计划捕获、GPU 数据上传与 Vulkan 回放。
- 它**不依赖原版 Skia 动态/静态库**，而是把需要的源码搬进了 `example/ported_skia_demo/ported_skia/`，再配合一组 `Skia*Compat.cpp` 兼容桩把链路补齐。

从当前代码实际执行路径看，Demo 的主线是：

`SVG -> SkiaSvgPathLoader -> TessCapturePlan -> VkTessShapeGpu -> SkiaVkTessPlanExecutor -> Vulkan Draw`

也就是说，当前 live 渲染主线主要走的是：

- `SkiaSvgPathLoader.cpp`
- `SkiaTessCapture.cpp`
- `SkiaTessPlanVk.cpp`
- `SkiaVkBufferUtils.cpp`
- `SkiaVkTessPlanExecutor.cpp`

而 `SkiaPathMeshCopied.cpp` 更像是“独立 CPU patch 生成器 / 对照实现”，是 Runtime 的重要组成，但**不是当前 Demo 打开 SVG 后的主渲染入口**。

## 2. 工程构成

### 2.1 CMake 层面的结构

`example/demo/CMakeLists.txt` 做了两件关键事情：

1. 构建 `PathMeshCopiedRuntime` 静态库。
2. 构建 `PathMeshCopiedSkiaDemo` 可执行程序，并让它链接这个 runtime。

同时它把原先 `example/ported_skia/*` 的源文件路径重映射到：

- `example/ported_skia_demo/ported_skia/*`

这说明 `PathMeshCopiedRuntime` 用的是一份**独立移植后的 Skia 子集副本**，不是仓库根里正在正常构建的原版 Skia 源码树。

### 2.2 Runtime 的模块分层

从 `SkiaRuntimeSources.cmake` 和 VS 工程分组来看，`PathMeshCopiedRuntime` 可以分成下面几层：

| 层 | 代表文件/目录 | 作用 |
| --- | --- | --- |
| Demo 外壳 | `SkiaPathMeshCopiedDemo.cpp` | wxWidgets 窗口、Vulkan 初始化、swapchain、命令录制、载入 SVG、重建场景 |
| 路径桥接层 | `SkiaPathMeshPort.cpp/.h` | 自定义 `Path` 与 `SkPath` 转换、统一的计划/缓冲数据结构定义 |
| SVG 解析层 | `SkiaSvgPathLoader.cpp/.h` | SVG 最小子集解析，输出 fill shape / stroke path / marker 数据 |
| 正式计划捕获层 | `SkiaTessCapture.cpp`、`SkiaCpuOpFlushState.*`、`SkiaCpuGpuBuffers.h`、`SkiaSimpleHardClip.h` | 在 CPU 上模拟 Ganesh prepare/execute，抓取结构化 tessellation 计划 |
| 独立 patch 生成层 | `SkiaPathMeshCopied.cpp` | 直接使用移植的 `PatchWriter` 生成曲线/楔形 patch buffer |
| 低层调试/辅助捕获层 | `SkiaCpuMeshDrawTarget.*`、`SkiaCpuPrePrepare.*`、`SkiaTessellatorAccess.h` | 更底层的 prepare 导出、调试推断、对照工具支持 |
| Vulkan 上传层 | `SkiaTessPlanVk.*`、`SkiaVkBufferUtils.*`、`SkiaPatchVkUpload.*` | 把 CPU 计划整理成 GPU buffer，并上传到 Vulkan |
| Vulkan 回放层 | `SkiaVkTessPlanExecutor.*` | 根据计划创建/缓存 pipeline，绑定 buffer，发出 draw call |
| Skia 兼容层 | `SkiaDataCompat.cpp`、`SkiaFlattenableCompat.cpp`、`SkiaShaderCompat.cpp` 等 | 把最小子集还缺失的 Skia API 面补齐 |
| Ported Skia 核心 | `ported_skia_demo/ported_skia/src/*`、`modules/svg/*` | 真正的路径、矩阵、stroke、triangulator、tessellator、Ganesh op 实现 |

### 2.3 ported_skia 子目录的职责

`ported_skia_demo/ported_skia/` 并不是完整 Skia，而是“够这条链路跑起来”的最小子集：

- `src/base`
  - 基础容器、内存、字符串、数值工具，如 `SkArenaAlloc`、`SkTDArray`、`SkSafeMath`。
- `src/core`
  - 路径/矩阵/描边/画笔等核心几何与数据结构，如 `SkPath`、`SkMatrix`、`SkStrokeRec`、`SkPaint`。
- `src/effects`
  - 当前主要保留了 `SkDashPathEffect`，服务 stroke/path effect 的最小需求。
- `src/utils`
  - `SkParse`、`SkParsePath` 等字符串与 path 数据解析工具。
- `src/xml`
  - `SkDOM`、`SkXMLParser`，服务 SVG/XML 树解析。
- `modules/svg`
  - `SkSVGAttributeParser` 等 SVG 属性级解析器。
- `src/gpu/ganesh/geometry`
  - `GrTriangulator`、`GrPathUtils`、`GrShape`、`GrStyledShape`，负责几何分析和内扇区三角化。
- `src/gpu/ganesh/tessellate`
  - `PathTessellator`、`StrokeTessellator`、`GrPathTessellationShader`、`GrStrokeTessellationShader`，负责 patch 生成和 tessellation shader 对应的数据布局。
- `src/gpu/ganesh/ops`
  - `PathTessellateOp`、`PathStencilCoverOp`、`PathInnerTriangulateOp`、`StrokeTessellateOp`、`TessellationPathRenderer`，决定走哪种渲染策略。
- `src/gpu/tessellate`
  - `Tessellation.h/.cpp`、`FixedCountBufferUtils.*`、`PatchWriter.h`、`WangsFormula.h`，是现代曲线 tessellation 的数学与缓冲布局基础。

## 3. 当前实际主链路

## 3.1 SVG 加载

入口在 `SkiaPathMeshCopiedDemo.cpp` 的 `LoadSvgFile()`：

1. 调 `LoadSvgFileToFillShapes()` 读取可见填充图形。
2. 调 `LoadSvgFileToStrokePaths()` 读取描边路径。
3. 把结果缓存到 `m_cachedFillShapes` / `m_cachedStrokePaths`。
4. 调 `BuildMeshFromSvgShapes()` 生成当前视口对应的 tessellation 计划。
5. 调 `RebuildMeshGpuResources()` 重建 GPU buffer 和 command buffer。

`SkiaSvgPathLoader.cpp` 的输出并不是单一 `SkPath`，而是两类结果：

- `SvgFillShape`
  - 主字段是 `skPath`，表示真正用于 tessellation 的填充路径。
  - 同时带颜色、节点元数据、paint 信息。
- `SvgStrokePath`
  - 主字段也是 `skPath`，表示真正用于描边 tessellation 的几何路径。
  - 额外保留了 `width`、`lineCap`、`lineJoin`、dash 等样式。
  - 还保留了 flatten 后的 polyline 点集，主要给 marker / debug overlay 用。

这个 Loader 支持的是**受控的 SVG 最小子集**。它会主动校验是否出现当前 runtime 不支持的标签/属性；支持的核心对象包括：

- `svg`
- `g`
- `path`
- `line`
- `rect`
- `circle`
- `ellipse`
- `polygon`
- `polyline`
- `marker`
- `defs`

它还有两个很实用的设计：

1. 会把 marker 箭头等几何解析成额外的 fill path，这样主 tessellation 链路可以直接把 marker 当普通填充路径处理。
2. 会保留 node id / node index / contour index / resolved paint 信息，方便后续做 plan 分析和 Vulkan probe。

## 3.2 视口矩阵与 prepare 选项

`BuildMeshFromSvgShapes()` 会先扫描 SVG 原始坐标范围，算出：

- 内容包围盒
- 居中后的缩放因子
- 适配当前窗口长宽比的变换
- 设备像素空间下的 `viewMatrix`
- `clipConservativeBounds`

然后填入 `PatchPrepareOptions`：

- `viewMatrix`
- `shaderMatrix`
- `pathMatrix`
- `clipConservativeBounds`
- `infinitySupport = false`
- `preChopCurvesIfNecessary = true`

对**当前 live 主链**来说，真正最关键的是：

- `viewMatrix`
- clip 信息
- `vertexIDSupport`
- `infinitySupport`
- AA 模式

其中 AA 模式由 swapchain sample count 决定，只走：

- `kNone`
- `kMSAA`

`coverage AA` 在 `TessellationPathRenderer` 里明确不支持。

## 3.3 生成 Tessellation Plan

`BuildMeshFromSvgShapes()` 不直接自己生成 patch，而是调用：

- `CaptureTessPlans(fillShapes, strokePaths, prepareOptions, error)`

这个函数会对每一个 fill/stroke 形状调用：

- `CapturePathDrawPlanOriginalSkia(path, drawOpts, &plan, &error)`

这里的 `drawOpts` 会标明：

- 是填充还是描边
- stroke 参数
- AA 模式
- patch/tess prepare 选项

### 关键点

`CapturePathDrawPlanOriginalSkia()` 的意思不是“调用外部原版 Skia 库”，而是：

- 在当前这个移植 runtime 内，
- 使用搬进来的 `ported_skia_demo/ported_skia` 中的 Ganesh tessellation 逻辑，
- 按原版 Skia 的 prepare / execute 思路，
- 生成一份可被自定义 Vulkan 执行器回放的结构化计划。

所以从语义上看，它更像是“复刻原版 Skia 行为的正式计划捕获入口”。

## 3.4 TessellationPathRenderer 如何选路

`ported_skia_demo/ported_skia/src/gpu/ganesh/ops/TessellationPathRenderer.cpp` 是真正的总路由器。

它会先做可渲染性判断：

- coverage AA 直接拒绝
- path effect 等不在当前能力范围内的情况会拒绝
- 透视矩阵会拒绝
- 如果曲线复杂度过高，会先要求 `ChopPathIfNecessary()`

之后按路径类型选择具体 Op：

- 描边路径 -> `StrokeTessellateOp`
- 凸填充路径 -> `PathTessellateOp`
- 复杂非凸填充路径 -> `PathStencilCoverOp` 或 `PathInnerTriangulateOp`

其中复杂填充的二选一不是随便选，而是带启发式判断：

- 如果 CPU 内扇区三角化代价比大范围 stencil cover 更划算，则用 `PathInnerTriangulateOp`
- 否则走经典的 `PathStencilCoverOp`

## 4. 现代 Tessellation 的核心原理

## 4.1 这条链不是“先完全展平，再渲染”

这是阅读这套工程时最容易误解的一点。

对 fill 主链来说，它**不是**先把所有曲线完整展平成 CPU 三角网格再上传。更准确地说：

1. 先根据 Wang's Formula 估算每条曲线需要多少细分段。
2. 如果单条曲线可能超过固定拓扑缓冲上限，就先做 `PreChopPathCurves()`。
3. CPU 侧主要上传的是“控制点 patch + 少量辅助属性”。
4. 真正的曲线细分和求值主要在 GPU 的 tessellation shader / 对应顶点路径中完成。

也就是说，这里真正上传的是“曲线 patch 的描述”，不是最终完整三角形。

## 4.2 Wang's Formula 与预切分

`ported_skia_demo/ported_skia/src/gpu/tessellate/Tessellation.h/.cpp` 定义了这条链最核心的几何精度规则：

- `kPrecision = 4`
  - 目标是把线性逼近误差控制在大约 1/4 像素量级。
- `kMaxSegmentsPerCurve = 1024`
  - 单条曲线允许的最大细分段数。
- `PreChopPathCurves(...)`
  - 如果曲线在当前 view/viewport 下可能超出最大段数，就先 chop。

这层逻辑的意义是：

- GPU tessellation 不是无限细分的。
- 在 CPU 端先用 Wang 公式估算最坏情况，可以保证 patch 格式和固定模板缓冲是可控的。
- 超出范围时先 chop，再进入后续 patch writer / tessellator。

## 4.3 Fill 的三种主要 pass 形态

### 1. `PathTessellateOp`

适合凸路径或相对简单的填充路径。

它主要使用：

- `PathWedgeTessellator`

思路是：

- 每个 contour 取一个中点作为 fan point；
- 轮廓边界被写成 wedge/patch；
- GPU 侧按固定模板和 patch instance 进行 tessellation。

优点是：

- pass 数少
- 直接
- 对凸路径很高效

### 2. `PathStencilCoverOp`

适合一般非凸填充。

它通常分成几步：

1. 如有需要，先画 fan 三角形写 stencil。
2. 再画曲线 patch 或 wedge patch，把路径边界写进 stencil。
3. 最后用一个 bounding box cover pass，按 stencil 结果真正填色。

因此它的典型 pass 会包括：

- `kStencilFanTriangles`
- `kStencilCurvePatches` 或 `kStencilWedgePatches`
- `kCoverBoundingBoxes`

这是经典的“先 stencil，后 cover”路径填充方案。

### 3. `PathInnerTriangulateOp`

适合启发式判断下更值得 CPU 先做内部扇区三角化的复杂路径。

它的特点是：

- 内部区域由 `GrInnerFanTriangulator` 做 fan triangulation；
- 外部曲线边界仍然用 `PathCurveTessellator` 处理；
- 最后还可能再做 hull cover。

典型 pass 形态包括：

- `kStencilCurvePatches`
- `kStencilFanTriangles`
- `kFillFanTriangles`
- `kCoverHulls`

这条路径本质上是“内部先三角化，边界仍保留曲线 patch”。

## 4.4 Stroke 的 patch 化原理

描边主线走 `StrokeTessellateOp` -> `StrokeTessellator`。

`ported_skia_demo/ported_skia/src/gpu/ganesh/tessellate/StrokeTessellator.cpp` 会：

- 用 `StrokeIterator` 遍历 path 的描边片段；
- 为 patch 增加 `JoinControlPoint`；
- 需要时加入 `StrokeParams`；
- 根据 stroke 半径和切线角速度估算 radial segments；
- 最终写成固定拓扑 patch 实例。

也就是说，stroke 并不是简单扩边成普通三角条，而是保留了更接近“曲线描边语义”的 patch 形式，让 GPU 在 shader 中完成更准确的边缘构造。

## 5. Runtime 如何在 CPU 上“抓计划”

## 5.1 不是直接读内部成员，而是模拟一次 prepare/execute

`SkiaTessCapture.cpp` 的思路很关键：

1. 先创建假的 `GrRecordingContext`、`GrRenderTargetProxy`、`SurfaceDrawContext`。
2. 用 `TessellationPathRenderer::drawPath()` 把对应的 Ganesh op 加进 `SurfaceDrawContext`。
3. 再用 `CpuOpFlushState` 去执行这些 op 的：
   - `finalize`
   - `prepare`
   - `execute`
4. 在这个过程中，CPU 版的 flush state 会把：
   - 当前 program
   - vertex/index/instance buffer
   - draw command
   - stencil/program/layout 信息
   都记录下来。

这一步非常重要，因为它说明 Runtime 并不是只“抄源码算法”，而是尽量保留了原版 Ganesh op 的执行语义。

## 5.2 `CpuOpFlushState` / `CpuGpuBuffer` 的角色

这几个文件构成了 CPU 捕获桥：

- `SkiaCpuGpuBuffers.h`
  - 提供 CPU 内存版 `GrGpuBuffer`
  - 提供 `CpuResourceProvider`
- `SkiaCpuOpFlushState.h/.cpp`
  - 提供 CPU 版 `GrOpFlushState`
  - 能记录 draw command 和绑定的 buffer
- `SkiaSimpleHardClip.h`
  - 提供简化版 clip / stencil clip 语义

这样一来，移植过来的 Ganesh tessellator / op 代码无需大改，就能在 CPU 上“跑一遍 prepare 和 execute”，最终导出计划数据。

## 5.3 `TessCapturePlan` 里真正保存了什么

`SkiaPathMeshPort.h` 中定义的 `TessCapturePlan` / `TessPassPlan` 非常关键。

它保存的不是某个单一 mesh，而是完整的“回放合同”：

- 当前 op 类型
- 当前 path 的基础信息
- 节点样式/paint
- 每个 pass 的 primitive type
- vertex / instance 布局
- stencil 规则
- patch attribute mask
- shader matrix
- patch/triangle/instance 数据
- draw command 列表

这意味着 Runtime 传递给 Vulkan 的不是“高层 SVG 语义”，而是一份**已经被 Skia/Ganesh 解释过的低层渲染计划**。

## 6. GPU 上传与 Vulkan 回放

## 6.1 `SkiaTessPlanVk.cpp`：把 pass 变成可上传字节

`BuildTessPassUploadBytes()` 会按 pass 类型分类：

- patch 类 pass
  - 使用固定模板 vertex/index buffer
  - 外加 patch instance data
- triangle 类 pass
  - 直接把 `MeshData` 展平成顶点字节
- bounding box 类 pass
  - 使用 unit quad/fallback 顶点模板
  - 外加 bbox instance data

所以 GPU 端看到的并不是统一格式，而是“按 pass 各自最合适的 buffer 组织方式”。

## 6.2 `SkiaVkBufferUtils.cpp`：通用 Vulkan buffer 上传工具

这层负责：

- 创建 host visible staging buffer
- 创建 device local buffer
- 提交一次性 command buffer
- `vkCmdCopyBuffer`
- `vkQueueSubmit + vkQueueWaitIdle`

它是 plan upload 的基础设施。

## 6.3 `SkiaVkTessPlanExecutor.cpp`：把抽象计划翻译成 Vulkan pipeline 和 draw

这是 Vulkan 回放的核心。

它会根据 `TessProgramInfo` 选择 shader route：

- `kBoundingBox`
- `kHull`
- `kStroke`
- `kSimpleTriangles`
- `kMiddleOutTriangles`
- `kPatches`

然后动态拼出对应的 Vulkan pipeline：

- vertex input layout
- primitive topology
- tessellation stage 是否启用
- multisample 状态
- depth/stencil 状态
- blend 状态

其中一个很关键的设计是：

它不会硬编码“某个 pass 一定怎么画”，而是根据 plan 中提取出的：

- primitive type
- layout kind
- patch attrib mask
- stencil 设置
- stroke 参数

去构建和缓存 pipeline。

这说明这套 Runtime 的真正抽象边界是：

- **Skia/Ganesh 负责解释路径并产出结构化计划**
- **自定义 Vulkan executor 负责忠实回放该计划**

## 6.4 push constants 的意义

`TessPushConstants` 里除了常规 viewport scale 之外，还包含：

- `maxResolveLevel`
- `shaderMatrix`
- `strokeTessArgs`
- 当前 shape/pass 的 probe 信息

其中最重要的是：

- `viewportScaleX/Y`
  - 用于从设备空间换算到裁剪空间
- `maxResolveLevel`
  - 控制 tessellation 细分等级上限
- `shaderMatrix`
  - 保持与 Skia 端 shader/view 变换一致
- `strokeTessArgs`
  - 让 stroke shader 知道圆角、半径、径向分段等参数

## 7. `SkiaPathMeshCopied.cpp` 在这套工程里的定位

虽然当前 Demo 的 live SVG 主线没有直接调用 `BuildPathPatchBufferCopiedSkia()`，但这个文件仍然很关键，因为它体现了“从移植的 PatchWriter 直接产出 patch buffer”的独立思路。

它做了几件事：

1. 把 `Path` / `SkPath` 按曲线类型遍历。
2. 对 fill 选择：
   - curve patch 模式
   - wedge patch 模式
3. 用 `PatchWriter` 写入 CPU patch chunk。
4. 生成 fixed-count 顶点/索引模板。
5. 统计 patch stride / patch count / resolve level / max vertex count。

它还有一个 `BuildPathPatchBufferReferenceSkiaNativeFlow()`，说明作者在做两件事：

- 一方面要有真正能独立跑的 copied 版本；
- 另一方面也要有一个尽量贴近原版 prepare 数据流的 reference 版本用于对照。

因此这个文件更像是：

- “独立 patch 生成器”
- “对照工具基础”
- “脱离正式 capture/replay 主线的备用路径”

而当前 Demo 打开 SVG 后的正式路径，已经转向 `SkiaTessCapture.cpp` 这套更接近原版 Ganesh 执行语义的 capture/replay 方案。

## 8. 曲线展平在这套工程里到底发生在哪

如果只看工程名，容易以为这里所有路径都会先 flatten。

实际上要分三种情况：

### 1. Fill 主链

主链**不是完全 flatten**。

它做的是：

- Wang 公式估算
- 必要时 pre-chop
- 保留曲线控制点，写成 patch
- 交给 GPU tessellation / 相应 shader 路由处理

### 2. `PathInnerTriangulateOp`

这里会对**内部区域**做三角化，但外边界曲线仍保留为 curve patch。

也就是说它是“局部 triangulate + 曲线 patch 混合”。

### 3. SVG stroke / marker / debug overlay

这里确实会做明显的 flatten：

- `SkiaSvgPathLoader.cpp` 会把 stroke 路径保留为 polyline 点列，供 marker 和本地调试使用。
- `SkiaPathMeshCopiedDemo.cpp` 里也有 `FlattenQuadRecursive` / `FlattenCubicRecursive` / `FlattenConicRecursive`，但这主要服务于 debug overlay 路径。

因此，用户说“曲线展平”时，在这套工程里更准确的表述应该是：

- 主 fill 渲染链：以 patch/tessellation 为主，只做必要的预切分；
- 内部填充辅助路径：局部 triangulate；
- debug/stroke overlay：完整 flatten。

## 9. 兼容层与最小子集裁剪策略

`Skia*Compat.cpp` 这批文件体现了一个很明确的裁剪思路：

- 只保留当前链路真正需要的行为；
- 对不会走到的 API，做最小可链接桩实现；
- 尽量不让未使用的复杂 Skia 子系统进入这套最小运行时。

例如：

- `SkiaFlattenableCompat.cpp`
  - 大量序列化/注册逻辑直接返回空或 no-op。
- `SkiaShaderCompat.cpp`
  - 本地矩阵/颜色过滤等接口基本返回 self-ref。
- `SkiaColorFilterCompat.cpp`
  - 保留最小的 virtual dispatch 外壳，工厂函数多为 `nullptr`。
- `SkiaDataCompat.cpp`
  - 由于 SVG/XML/文件加载真的要用到，所以实现相对完整。

这说明这套 Runtime 的目标不是“补全一个通用 Skia”，而是“让 Path Tessellation + SVG 这条主链能在最小依赖下独立工作”。

## 10. 当前代码中的辅助/残留路径

当前 Demo 代码里仍保留了一些历史/调试痕迹：

- `kEnableDebugMeshOverlay`
  - 默认关闭；关闭时主链完全走 tessellation plan。
- `CreatePatchPipeline()` 以及 `m_patchInstances` / `m_patchBatches`
  - 仍保留在 Demo 中，但当前主命令录制主要走 `m_planExecutor->execute(...)`。
- `SkiaPatchVkUpload.cpp`
  - 仍然是通用 patch-only 上传工具，但当前 SVG live 主线直接走的是 `SkiaTessPlanVk.cpp + SkiaVkBufferUtils.cpp`。
- `SkiaCpuPrePrepare.*`
  - 头文件里已经明确标注：现在主要作为低层 debug/assert helper，正式 tessellation plan 来自 `SkiaTessCapture.cpp`。

所以阅读这套代码时，最好把它分成两部分理解：

1. 当前真正驱动 Demo 渲染的主链。
2. 为对照、回归、调试、独立 patch 生成保留的辅助链路。

## 11. 最终理解

从工程设计上看，`PathMeshCopiedSkiaDemo + PathMeshCopiedRuntime` 的本质是：

- 在不链接原版 Skia 库的前提下，
- 保留原版 Ganesh Path Tessellation 的核心行为，
- 把“路径解释 + pass 拆分 + stencil 语义 + patch 布局 + draw 参数”抽取成结构化计划，
- 再由自定义 Vulkan 执行器把这份计划回放出来。

因此它更像一个：

- “Skia path tessellation 最小运行时”
- “Skia Ganesh draw plan 捕获与 Vulkan 回放器”
- “SVG 到现代 GPU tessellation 的实验性移植框架”

而不只是一个单纯的 SVG 显示 Demo。

如果后续要继续深入，最值得继续盯的主链文件就是：

- `SkiaSvgPathLoader.cpp`
- `SkiaTessCapture.cpp`
- `ported_skia_demo/ported_skia/src/gpu/ganesh/ops/TessellationPathRenderer.cpp`
- `ported_skia_demo/ported_skia/src/gpu/ganesh/ops/PathStencilCoverOp.cpp`
- `ported_skia_demo/ported_skia/src/gpu/ganesh/ops/PathInnerTriangulateOp.cpp`
- `ported_skia_demo/ported_skia/src/gpu/ganesh/ops/PathTessellateOp.cpp`
- `ported_skia_demo/ported_skia/src/gpu/ganesh/ops/StrokeTessellateOp.cpp`
- `ported_skia_demo/ported_skia/src/gpu/ganesh/tessellate/PathTessellator.cpp`
- `ported_skia_demo/ported_skia/src/gpu/ganesh/tessellate/StrokeTessellator.cpp`
- `ported_skia_demo/ported_skia/src/gpu/tessellate/Tessellation.h/.cpp`
- `SkiaTessPlanVk.cpp`
- `SkiaVkTessPlanExecutor.cpp`

这几处连起来，基本就是这套最小运行时的核心骨架。
