#include "SkiaPathMeshPort.h"

#include <ported_skia/include/core/SkPath.h>
#include <ported_skia/include/core/SkMatrix.h>
#include <ported_skia/include/core/SkRect.h>
#include <ported_skia/src/core/SkPathPriv.h>
#include <ported_skia/src/gpu/BufferWriter.h>
#include <ported_skia/src/gpu/tessellate/FixedCountBufferUtils.h>
#include <ported_skia/src/gpu/tessellate/MidpointContourParser.h>
#include <ported_skia/src/gpu/tessellate/PatchWriter.h>
#include <ported_skia/src/gpu/tessellate/Tessellation.h>
#include <ported_skia/src/gpu/tessellate/WangsFormula.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace skia_port {

namespace {

enum class FillPatchMode {
    kCurves,
    kWedges,
};

struct CpuPatchChunk {
    std::vector<uint8_t> bytes;
    uint32_t basePatch = 0;
    uint32_t patchCount = 0;
};

class CpuChunkPatchAllocator {
public:
    CpuChunkPatchAllocator(size_t stride,
                           skgpu::tess::LinearTolerances* worstCaseTolerances,
                           std::vector<CpuPatchChunk>* outChunks,
                           int minPatchesPerChunk)
            : fStride(stride)
            , fWorstCaseTolerances(worstCaseTolerances)
            , fOutChunks(outChunks)
            , fMinPatchesPerChunk(std::max(1, minPatchesPerChunk)) {
        if (fOutChunks) {
            fOutChunks->clear();
        }
    }

    skgpu::VertexWriter append(const skgpu::tess::LinearTolerances& tolerances) {
        if (!fOutChunks || fStride == 0 || !this->ensureChunk()) {
            return skgpu::VertexWriter(nullptr, static_cast<size_t>(0));
        }
        if (fWorstCaseTolerances) {
            fWorstCaseTolerances->accumulate(tolerances);
        }
        CpuPatchChunk& chunk = fOutChunks->back();
        const size_t offset = chunk.bytes.size();
        chunk.bytes.resize(offset + fStride);
        ++chunk.patchCount;
        ++fCurrChunkCount;
        ++fTotalPatchCount;
        return skgpu::VertexWriter(chunk.bytes.data() + offset, fStride);
    }

private:
    bool ensureChunk() {
        if (!fOutChunks) {
            return false;
        }
        if (!fOutChunks->empty() && fCurrChunkCount < fCurrChunkCapacity) {
            return true;
        }

        int nextCapacity = fMinPatchesPerChunk;
        if (fCurrChunkCapacity > 0) {
            nextCapacity = std::max(nextCapacity, fCurrChunkCapacity * 2);
        }

        CpuPatchChunk chunk;
        chunk.basePatch = fTotalPatchCount;
        chunk.bytes.reserve(static_cast<size_t>(nextCapacity) * fStride);
        fOutChunks->push_back(std::move(chunk));
        fCurrChunkCapacity = nextCapacity;
        fCurrChunkCount = 0;
        return true;
    }

    size_t fStride = 0;
    skgpu::tess::LinearTolerances* fWorstCaseTolerances = nullptr;
    std::vector<CpuPatchChunk>* fOutChunks = nullptr;
    int fMinPatchesPerChunk = 1;
    int fCurrChunkCapacity = 0;
    int fCurrChunkCount = 0;
    uint32_t fTotalPatchCount = 0;
};

class CpuLinearPatchAllocator {
public:
    CpuLinearPatchAllocator(size_t stride,
                            skgpu::tess::LinearTolerances* worstCaseTolerances,
                            std::vector<uint8_t>* outBytes)
            : fStride(stride)
            , fWorstCaseTolerances(worstCaseTolerances)
            , fOutBytes(outBytes) {
        if (fOutBytes) {
            fOutBytes->clear();
        }
    }

    skgpu::VertexWriter append(const skgpu::tess::LinearTolerances& tolerances) {
        if (!fOutBytes || fStride == 0) {
            return skgpu::VertexWriter(nullptr, static_cast<size_t>(0));
        }
        if (fWorstCaseTolerances) {
            fWorstCaseTolerances->accumulate(tolerances);
        }
        const size_t offset = fOutBytes->size();
        fOutBytes->resize(offset + fStride);
        return skgpu::VertexWriter(fOutBytes->data() + offset, fStride);
    }

private:
    size_t fStride = 0;
    skgpu::tess::LinearTolerances* fWorstCaseTolerances = nullptr;
    std::vector<uint8_t>* fOutBytes = nullptr;
};

static SkMatrix to_sk_matrix(const Mat3& m) {
    SkScalar values[9] = {
        m.v[0], m.v[1], m.v[2],
        m.v[3], m.v[4], m.v[5],
        m.v[6], m.v[7], m.v[8],
    };
    SkMatrix out;
    out.set9(values);
    return out;
}

static SkRect to_sk_rect(const RectF& r) {
    return SkRect::MakeLTRB(r.left, r.top, r.right, r.bottom);
}

static bool maybe_prechop_path_for_patch_prepare(const SkPath& path,
                                                 const PatchPrepareOptions& prepareOptions,
                                                 SkPath* outPath,
                                                 std::string* error) {
    if (!outPath) {
        if (error) {
            *error = "outPath is null";
        }
        return false;
    }
    *outPath = path;
    if (!prepareOptions.preChopCurvesIfNecessary) {
        return true;
    }

    const SkMatrix viewMatrix = to_sk_matrix(prepareOptions.viewMatrix);
    const SkRect pathDevBounds = viewMatrix.mapRect(path.getBounds());
    const float n4 = skgpu::wangs_formula::worst_case_cubic_p4(
        skgpu::tess::kPrecision,
        pathDevBounds.width(),
        pathDevBounds.height());
    if (n4 <= skgpu::tess::kMaxSegmentsPerCurve_p4 ||
        path.getSegmentMasks() == SkPath::kLine_SegmentMask) {
        return true;
    }

    SkRect viewport = prepareOptions.hasClipConservativeBounds
                              ? to_sk_rect(prepareOptions.clipConservativeBounds)
                              : pathDevBounds;
    if (viewport.isEmpty()) {
        if (error) {
            *error = "clip/path viewport is empty for PreChopPathCurves";
        }
        return false;
    }

    if (skgpu::wangs_formula::worst_case_cubic(
                skgpu::tess::kPrecision,
                viewport.width(),
                viewport.height()) > skgpu::tess::kMaxSegmentsPerCurve) {
        if (error) {
            *error = "ChopPathIfNecessary failed: viewport too large for max curve segments";
        }
        return false;
    }

    *outPath = skgpu::tess::PreChopPathCurves(skgpu::tess::kPrecision, path, viewMatrix, viewport);
    return true;
}

static FillPatchMode choose_fill_patch_mode(const SkPath& path,
                                            const PatchPrepareOptions& prepareOptions) {
    if (!prepareOptions.extraTriangles.empty()) {
        return FillPatchMode::kCurves;
    }

    const bool lineOnly = path.getSegmentMasks() == SkPath::kLine_SegmentMask;
    if ((path.isConvex() && !path.isInverseFillType()) || lineOnly) {
        return FillPatchMode::kWedges;
    }

    const SkRect bounds = path.getBounds();
    if (path.countVerbs() > 50 && !bounds.isEmpty() &&
        bounds.width() * bounds.height() > 256.0f * 256.0f) {
        return FillPatchMode::kCurves;
    }

    return FillPatchMode::kWedges;
}

static SkPoint map_point(const SkMatrix& matrix, const SkPoint& point) {
    SkPoint mapped = point;
    matrix.mapPoints({&mapped, 1}, {&point, 1});
    return mapped;
}

template <size_t N>
static void map_points(const SkMatrix& matrix, const SkPoint (&src)[N], SkPoint (&dst)[N]) {
    matrix.mapPoints({dst, N}, {src, N});
}

template <size_t N>
static void map_points(const SkMatrix& matrix, const SkPoint* src, SkPoint (&dst)[N]) {
    matrix.mapPoints({dst, N}, {src, N});
}

template <typename Writer>
static void write_curve_patches(Writer* writer, const SkPath& path, const SkMatrix& pathMatrix) {
    if (!writer) {
        return;
    }
    for (auto [verb, p, w] : SkPathPriv::Iterate(path)) {
        switch (verb) {
            case SkPathVerb::kQuad: {
                SkPoint mapped[3];
                map_points(pathMatrix, p, mapped);
                writer->writeQuadratic(mapped);
                break;
            }
            case SkPathVerb::kConic: {
                SkPoint mapped[3];
                map_points(pathMatrix, p, mapped);
                writer->writeConic(mapped, *w);
                break;
            }
            case SkPathVerb::kCubic: {
                SkPoint mapped[4];
                map_points(pathMatrix, p, mapped);
                writer->writeCubic(mapped);
                break;
            }
            default:
                break;
        }
    }
}

template <typename Writer>
static void write_wedge_patches(Writer* writer, const SkPath& path, const SkMatrix& pathMatrix) {
    if (!writer) {
        return;
    }
    skgpu::tess::MidpointContourParser parser(path);
    while (parser.parseNextContour()) {
        writer->updateFanPointAttrib(map_point(pathMatrix, parser.currentMidpoint()));
        SkPoint lastPoint = {0.0f, 0.0f};
        SkPoint startPoint = {0.0f, 0.0f};
        bool hasStartPoint = false;
        for (auto [verb, pts, w] : parser.currentContour()) {
            switch (verb) {
                case SkPathVerb::kMove:
                    startPoint = lastPoint = map_point(pathMatrix, pts[0]);
                    hasStartPoint = true;
                    break;
                case SkPathVerb::kLine: {
                    SkPoint mapped[2];
                    map_points(pathMatrix, pts, mapped);
                    writer->writeLine(mapped[0], mapped[1]);
                    lastPoint = mapped[1];
                    break;
                }
                case SkPathVerb::kQuad: {
                    SkPoint mapped[3];
                    map_points(pathMatrix, pts, mapped);
                    writer->writeQuadratic(mapped);
                    lastPoint = mapped[2];
                    break;
                }
                case SkPathVerb::kConic: {
                    SkPoint mapped[3];
                    map_points(pathMatrix, pts, mapped);
                    writer->writeConic(mapped, *w);
                    lastPoint = mapped[2];
                    break;
                }
                case SkPathVerb::kCubic: {
                    SkPoint mapped[4];
                    map_points(pathMatrix, pts, mapped);
                    writer->writeCubic(mapped);
                    lastPoint = mapped[3];
                    break;
                }
                case SkPathVerb::kClose:
                    break;
                default:
                    break;
            }
        }
        if (hasStartPoint && lastPoint != startPoint) {
            writer->writeLine(lastPoint, startPoint);
        }
    }
}

static void build_fixed_templates(skgpu::tess::PatchAttribs attribs, PatchBufferData* outPatches) {
    if (!outPatches) {
        return;
    }
    using namespace skgpu::tess;
    const bool usesFanPoint = static_cast<bool>(attribs & PatchAttribs::kFanPoint);
    const size_t vbSize =
        usesFanPoint ? FixedCountWedges::VertexBufferSize() : FixedCountCurves::VertexBufferSize();
    const size_t ibSize =
        usesFanPoint ? FixedCountWedges::IndexBufferSize() : FixedCountCurves::IndexBufferSize();

    outPatches->fixedVertexBufferTemplate.resize(vbSize);
    outPatches->fixedIndexBufferTemplate.resize(ibSize);
    if (vbSize > 0) {
        skgpu::VertexWriter vw(outPatches->fixedVertexBufferTemplate.data(), vbSize);
        if (usesFanPoint) {
            FixedCountWedges::WriteVertexBuffer(std::move(vw), vbSize);
        } else {
            FixedCountCurves::WriteVertexBuffer(std::move(vw), vbSize);
        }
    }
    if (ibSize > 0) {
        skgpu::VertexWriter iw(outPatches->fixedIndexBufferTemplate.data(), ibSize);
        if (usesFanPoint) {
            FixedCountWedges::WriteIndexBuffer(std::move(iw), ibSize);
        } else {
            FixedCountCurves::WriteIndexBuffer(std::move(iw), ibSize);
        }
    }

    outPatches->fixedVertexStrideBytes =
        static_cast<uint32_t>(usesFanPoint ? FixedCountWedges::VertexBufferStride()
                                           : FixedCountCurves::VertexBufferStride());
    outPatches->fixedVertexCount =
        static_cast<uint32_t>(usesFanPoint ? FixedCountWedges::VertexBufferVertexCount()
                                           : FixedCountCurves::VertexBufferVertexCount());
    outPatches->fixedIndexCount = static_cast<uint32_t>(ibSize / sizeof(uint16_t));
}

}  // namespace

bool BuildPathPatchBufferCopiedSkia(const Path& path,
                                    const MeshBuildOptions& options,
                                    PatchBufferData* outPatches,
                                    std::string* error) {
    PatchPrepareOptions prepareOptions;
    return BuildPathPatchBufferCopiedSkia(ToSkPath(path),
                                          options,
                                          prepareOptions,
                                          outPatches,
                                          error);
}

bool BuildPathPatchBufferCopiedSkia(const SkPath& path,
                                    const MeshBuildOptions& options,
                                    PatchBufferData* outPatches,
                                    std::string* error) {
    PatchPrepareOptions prepareOptions;
    return BuildPathPatchBufferCopiedSkia(path, options, prepareOptions, outPatches, error);
}

bool BuildPathPatchBufferCopiedSkia(const Path& path,
                                    const MeshBuildOptions& options,
                                    const PatchPrepareOptions& prepareOptions,
                                    PatchBufferData* outPatches,
                                    std::string* error) {
    return BuildPathPatchBufferCopiedSkia(ToSkPath(path),
                                          options,
                                          prepareOptions,
                                          outPatches,
                                          error);
}

bool BuildPathPatchBufferCopiedSkia(const SkPath& path,
                                    const MeshBuildOptions& options,
                                    const PatchPrepareOptions& prepareOptions,
                                    PatchBufferData* outPatches,
                                    std::string* error) {
    if (!outPatches) {
        if (error) {
            *error = "outPatches is null";
        }
        return false;
    }
    outPatches->data.clear();
    outPatches->chunks.clear();
    outPatches->patchStrideBytes = 0;
    outPatches->patchCount = 0;
    outPatches->attribMask = 0;
    outPatches->preallocPatchCount = 0;
    outPatches->requiredResolveLevel = 0;
    outPatches->maxFixedCountVertexCount = 0;
    outPatches->fixedVertexBufferTemplate.clear();
    outPatches->fixedIndexBufferTemplate.clear();
    outPatches->fixedVertexStrideBytes = 0;
    outPatches->fixedVertexCount = 0;
    outPatches->fixedIndexCount = 0;

    SkRect pathBounds = path.computeTightBounds();
    if (pathBounds.isEmpty()) {
        pathBounds = path.getBounds();
    }
    if (pathBounds.isEmpty()) {
        if (error) {
            *error = "path bounds are empty";
        }
        return false;
    }

    SkPath choppedPath;
    if (!maybe_prechop_path_for_patch_prepare(path, prepareOptions, &choppedPath, error)) {
        return false;
    }

    using namespace skgpu::tess;
    using CurvePatchWriter = PatchWriter<CpuChunkPatchAllocator,
                                         Optional<PatchAttribs::kColor>,
                                         Optional<PatchAttribs::kWideColorIfEnabled>,
                                         Optional<PatchAttribs::kExplicitCurveType>,
                                         AddTrianglesWhenChopping,
                                         DiscardFlatCurves>;
    using WedgePatchWriter = PatchWriter<CpuChunkPatchAllocator,
                                         Required<PatchAttribs::kFanPoint>,
                                         Optional<PatchAttribs::kColor>,
                                         Optional<PatchAttribs::kWideColorIfEnabled>,
                                         Optional<PatchAttribs::kExplicitCurveType>>;

    const FillPatchMode patchMode = choose_fill_patch_mode(choppedPath, prepareOptions);
    PatchAttribs attribs = PatchAttribs::kNone;
    if (!prepareOptions.infinitySupport) {
        attribs |= PatchAttribs::kExplicitCurveType;
    }
    if (patchMode == FillPatchMode::kWedges) {
        attribs |= PatchAttribs::kFanPoint;
    }

    const int totalCombinedPathVerbCnt = choppedPath.countVerbs();
    const int patchPreallocCount = (patchMode == FillPatchMode::kWedges)
                                           ? FixedCountWedges::PreallocCount(totalCombinedPathVerbCnt)
                                           : (FixedCountCurves::PreallocCount(totalCombinedPathVerbCnt) +
                                              static_cast<int>(prepareOptions.extraTriangles.size()));
    outPatches->preallocPatchCount = static_cast<uint32_t>(std::max(0, patchPreallocCount));
    if (patchPreallocCount <= 0) {
        if (error) {
            *error = "Input path has no verbs to prepare.";
        }
        return false;
    }

    LinearTolerances worstCaseTolerances;
    std::vector<CpuPatchChunk> chunkStorage;

    const SkMatrix shaderMatrix = to_sk_matrix(prepareOptions.shaderMatrix);
    const SkMatrix pathMatrix = to_sk_matrix(prepareOptions.pathMatrix);
    if (patchMode == FillPatchMode::kWedges) {
        WedgePatchWriter writer{attribs, &worstCaseTolerances, &chunkStorage, patchPreallocCount};
        writer.setShaderTransform(skgpu::wangs_formula::VectorXform{shaderMatrix});
        write_wedge_patches(&writer, choppedPath, pathMatrix);
    } else {
        CurvePatchWriter writer{attribs, &worstCaseTolerances, &chunkStorage, patchPreallocCount};
        writer.setShaderTransform(skgpu::wangs_formula::VectorXform{shaderMatrix});

        // Equivalent to PathCurveTessellator::prepareWithTriangles(..., extraTriangles, ...).
        for (const Triangle& tri : prepareOptions.extraTriangles) {
            const SkPoint p0 = {tri.p0.x, tri.p0.y};
            const SkPoint p1 = {tri.p1.x, tri.p1.y};
            const SkPoint p2 = {tri.p2.x, tri.p2.y};
            if ((p0.fX == p1.fX && p1.fX == p2.fX) ||
                (p0.fY == p1.fY && p1.fY == p2.fY)) {
                continue;
            }
            writer.writeTriangle(p0, p1, p2);
        }
        write_curve_patches(&writer, choppedPath, pathMatrix);
    }

    const size_t stride = PatchStride(attribs);
    if (stride == 0 || chunkStorage.empty()) {
        if (error) {
            *error = "PatchWriter produced no patch instances.";
        }
        return false;
    }

    size_t totalBytes = 0;
    uint32_t totalPatches = 0;
    for (const CpuPatchChunk& chunk : chunkStorage) {
        if ((chunk.bytes.size() % stride) != 0) {
            if (error) {
                *error = "PatchWriter output size is not aligned to patch stride.";
            }
            return false;
        }
        if (chunk.patchCount != static_cast<uint32_t>(chunk.bytes.size() / stride)) {
            if (error) {
                *error = "Patch chunk metadata is inconsistent with payload size.";
            }
            return false;
        }
        if (chunk.patchCount == 0) {
            continue;
        }

        PatchBufferData::Chunk outChunk;
        outChunk.basePatch = chunk.basePatch;
        outChunk.patchCount = chunk.patchCount;
        outChunk.byteOffset = static_cast<uint32_t>(totalBytes);
        outChunk.byteSize = static_cast<uint32_t>(chunk.bytes.size());
        outPatches->chunks.push_back(outChunk);

        const size_t oldSize = outPatches->data.size();
        outPatches->data.resize(oldSize + chunk.bytes.size());
        std::memcpy(outPatches->data.data() + oldSize, chunk.bytes.data(), chunk.bytes.size());

        totalBytes += chunk.bytes.size();
        totalPatches += chunk.patchCount;
    }
    if (totalPatches == 0) {
        if (error) {
            *error = "PatchWriter produced only discarded/empty chunks.";
        }
        return false;
    }

    outPatches->chunks.clear();
    PatchBufferData::Chunk mergedChunk;
    mergedChunk.basePatch = 0;
    mergedChunk.patchCount = totalPatches;
    mergedChunk.byteOffset = 0;
    mergedChunk.byteSize = static_cast<uint32_t>(totalBytes);
    outPatches->chunks.push_back(mergedChunk);

    outPatches->patchStrideBytes = static_cast<uint32_t>(stride);
    outPatches->patchCount = totalPatches;
    outPatches->attribMask = static_cast<uint32_t>(attribs);
    outPatches->requiredResolveLevel = worstCaseTolerances.requiredResolveLevel();
    outPatches->maxFixedCountVertexCount = static_cast<bool>(attribs & PatchAttribs::kFanPoint)
                                                   ? FixedCountWedges::VertexCount(worstCaseTolerances)
                                                   : FixedCountCurves::VertexCount(worstCaseTolerances);
    build_fixed_templates(attribs, outPatches);
    return true;
}

bool BuildPathPatchBufferReferenceSkiaNativeFlow(const Path& path,
                                                 const MeshBuildOptions& options,
                                                 const PatchPrepareOptions& prepareOptions,
                                                 PatchBufferData* outPatches,
                                                 std::string* error) {
    return BuildPathPatchBufferReferenceSkiaNativeFlow(ToSkPath(path),
                                                       options,
                                                       prepareOptions,
                                                       outPatches,
                                                       error);
}

bool BuildPathPatchBufferReferenceSkiaNativeFlow(const SkPath& path,
                                                 const MeshBuildOptions& options,
                                                 const PatchPrepareOptions& prepareOptions,
                                                 PatchBufferData* outPatches,
                                                 std::string* error) {
    (void)options;
    if (!outPatches) {
        if (error) {
            *error = "outPatches is null";
        }
        return false;
    }
    outPatches->data.clear();
    outPatches->chunks.clear();
    outPatches->patchStrideBytes = 0;
    outPatches->patchCount = 0;
    outPatches->attribMask = 0;
    outPatches->preallocPatchCount = 0;
    outPatches->requiredResolveLevel = 0;
    outPatches->maxFixedCountVertexCount = 0;
    outPatches->fixedVertexBufferTemplate.clear();
    outPatches->fixedIndexBufferTemplate.clear();
    outPatches->fixedVertexStrideBytes = 0;
    outPatches->fixedVertexCount = 0;
    outPatches->fixedIndexCount = 0;

    SkRect bounds = path.computeTightBounds();
    if (bounds.isEmpty()) {
        bounds = path.getBounds();
    }
    if (bounds.isEmpty()) {
        if (error) {
            *error = "path bounds are empty";
        }
        return false;
    }

    SkPath choppedPath;
    if (!maybe_prechop_path_for_patch_prepare(path, prepareOptions, &choppedPath, error)) {
        return false;
    }

    using namespace skgpu::tess;
    using ReferenceCurveWriter = PatchWriter<CpuLinearPatchAllocator,
                                             Optional<PatchAttribs::kColor>,
                                             Optional<PatchAttribs::kWideColorIfEnabled>,
                                             Optional<PatchAttribs::kExplicitCurveType>,
                                             AddTrianglesWhenChopping,
                                             DiscardFlatCurves>;
    using ReferenceWedgeWriter = PatchWriter<CpuLinearPatchAllocator,
                                             Required<PatchAttribs::kFanPoint>,
                                             Optional<PatchAttribs::kColor>,
                                             Optional<PatchAttribs::kWideColorIfEnabled>,
                                             Optional<PatchAttribs::kExplicitCurveType>>;

    const FillPatchMode patchMode = choose_fill_patch_mode(choppedPath, prepareOptions);
    PatchAttribs attribs = PatchAttribs::kNone;
    if (!prepareOptions.infinitySupport) {
        attribs |= PatchAttribs::kExplicitCurveType;
    }
    if (patchMode == FillPatchMode::kWedges) {
        attribs |= PatchAttribs::kFanPoint;
    }

    const int totalCombinedPathVerbCnt = choppedPath.countVerbs();
    const int patchPreallocCount = (patchMode == FillPatchMode::kWedges)
                                           ? FixedCountWedges::PreallocCount(totalCombinedPathVerbCnt)
                                           : (FixedCountCurves::PreallocCount(totalCombinedPathVerbCnt) +
                                              static_cast<int>(prepareOptions.extraTriangles.size()));
    outPatches->preallocPatchCount = static_cast<uint32_t>(std::max(0, patchPreallocCount));
    if (patchPreallocCount <= 0) {
        if (error) {
            *error = "Input path has no verbs to prepare.";
        }
        return false;
    }

    LinearTolerances worstCase;
    std::vector<uint8_t> bytes;
    const SkMatrix pathMatrix = to_sk_matrix(prepareOptions.pathMatrix);
    if (patchMode == FillPatchMode::kWedges) {
        ReferenceWedgeWriter writer{attribs, &worstCase, &bytes};
        writer.setShaderTransform(
            skgpu::wangs_formula::VectorXform{to_sk_matrix(prepareOptions.shaderMatrix)});
        write_wedge_patches(&writer, choppedPath, pathMatrix);
    } else {
        ReferenceCurveWriter writer{attribs, &worstCase, &bytes};
        writer.setShaderTransform(
            skgpu::wangs_formula::VectorXform{to_sk_matrix(prepareOptions.shaderMatrix)});

        for (const Triangle& tri : prepareOptions.extraTriangles) {
            const SkPoint p0 = {tri.p0.x, tri.p0.y};
            const SkPoint p1 = {tri.p1.x, tri.p1.y};
            const SkPoint p2 = {tri.p2.x, tri.p2.y};
            if ((p0.fX == p1.fX && p1.fX == p2.fX) ||
                (p0.fY == p1.fY && p1.fY == p2.fY)) {
                continue;
            }
            writer.writeTriangle(p0, p1, p2);
        }
        write_curve_patches(&writer, choppedPath, pathMatrix);
    }

    const size_t stride = PatchStride(attribs);
    if (stride == 0 || bytes.empty() || (bytes.size() % stride) != 0) {
        if (error) {
            *error = "reference writer produced invalid patch payload";
        }
        return false;
    }

    outPatches->data = bytes;
    outPatches->patchStrideBytes = static_cast<uint32_t>(stride);
    outPatches->patchCount = static_cast<uint32_t>(bytes.size() / stride);
    outPatches->attribMask = static_cast<uint32_t>(attribs);
    outPatches->requiredResolveLevel = worstCase.requiredResolveLevel();
    outPatches->maxFixedCountVertexCount = static_cast<bool>(attribs & PatchAttribs::kFanPoint)
                                                   ? FixedCountWedges::VertexCount(worstCase)
                                                   : FixedCountCurves::VertexCount(worstCase);

    PatchBufferData::Chunk chunk;
    chunk.basePatch = 0;
    chunk.patchCount = outPatches->patchCount;
    chunk.byteOffset = 0;
    chunk.byteSize = static_cast<uint32_t>(bytes.size());
    outPatches->chunks.push_back(chunk);

    build_fixed_templates(attribs, outPatches);
    return true;
}

}  // namespace skia_port
