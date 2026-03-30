# Patch Dump 实施结果

日期：2026-03-13

本次改造完成了两件事：

1. `ported` fill patch dump 对齐到与 `official` 相同的 `curve/wedge` 选路。
2. 建立 `official/ported patch dump` 的批量 byte compare 回归入口。

落地文件：

- `SkiaPortedPatchDump.cpp`
- `SkiaOfficialPatchDump.cpp`
- `SkiaPathMeshCopied.cpp`
- `RunPatchDumpRegression.ps1`
- `patch_cases/manifest.json`
- `CMakeLists.txt`

关键对齐点：

- `ported` 侧补齐了 `FixedCountWedges` 静态模板导出。
- `kFanPoint` 路径下的 `maxFixedCountVertexCount` 已与 `official` 语义对齐。
- `prechop` case 下，patch dump 导出已规约为单一连续 chunk，避免仅因 chunk 元数据不同导致 byte diff。

当前验收结果：

- `build/patch_dump_regression/Debug/patch_dump_regression_summary.md`
- `8/8 PASS`

关键 case：

- `primitive_rect_fill`: `724 vs 724`
- `primitive_circle_fill`: `724 vs 724`
- `prechop_fill`: `812 vs 812`
- `prechop_fill_no_gate`: `812 vs 812`
- `spaces_full`: `203472 vs 203472`
