#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "include/core/SkMatrix.h"
#include "include/core/SkPath.h"
#include "include/core/SkRect.h"
#include "src/core/SkPathPriv.h"
#include "src/gpu/BufferWriter.h"
#include "src/gpu/tessellate/FixedCountBufferUtils.h"
#include "src/gpu/tessellate/MidpointContourParser.h"
#include "src/gpu/tessellate/PatchWriter.h"
#include "src/gpu/tessellate/Tessellation.h"
#include "src/gpu/tessellate/WangsFormula.h"

#include "SkiaPatchDumpIO.h"
#include "SkiaSvgPathLoader.h"

namespace {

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
        const size_t oldSize = fOutBytes->size();
        fOutBytes->resize(oldSize + fStride);
        return skgpu::VertexWriter(fOutBytes->data() + oldSize, fStride);
    }

private:
    size_t fStride = 0;
    skgpu::tess::LinearTolerances* fWorstCaseTolerances = nullptr;
    std::vector<uint8_t>* fOutBytes = nullptr;
};

struct ToolConfig {
    std::string svgPath;
    std::string dumpPath;
};

static void set_error(std::string* error, const std::string& text) {
    if (error) {
        *error = text;
    }
}

enum class FillPatchMode {
    kCurves,
    kWedges,
};

static bool load_svg_fill_paths(const std::string& svgPath,
                                std::vector<SkPath>* outPaths,
                                std::vector<std::string>* outIds,
                                std::string* error) {
    if (!outPaths) {
        set_error(error, "outPaths is null");
        return false;
    }

    std::vector<skia_port::SvgFillShape> fillShapes;
    if (!skia_port::LoadSvgFileToFillShapes(svgPath, &fillShapes, error)) {
        return false;
    }

    outPaths->clear();
    if (outIds) {
        outIds->clear();
    }
    outPaths->reserve(fillShapes.size());
    if (outIds) {
        outIds->reserve(fillShapes.size());
    }
    for (auto& shape : fillShapes) {
        if (!shape.skPath.isEmpty()) {
            outPaths->push_back(std::move(shape.skPath));
            if (outIds) {
                outIds->push_back("");
            }
        }
    }

    if (outPaths->empty()) {
        set_error(error, "SVG has no visible filled path contours");
        return false;
    }
    return true;
}

static void print_usage(const char* label) {
    std::cerr
            << "Usage: " << label << " <svgPath> [dumpPath] [options]\n"
            << "Options:\n";
}

static std::string default_dump_path_for_svg(const std::string& svgPath) {
    return svgPath + ".skia_official.patchbin";
}

static bool parse_args(int argc, char** argv, ToolConfig* outConfig, std::string* error) {
    if (!outConfig) {
        set_error(error, "outConfig is null");
        return false;
    }

    ToolConfig config;
    std::vector<std::string> positional;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = (argv[i] != nullptr) ? argv[i] : "";
        if (arg.empty()) {
            continue;
        }
        if (arg == "--help" || arg == "-h") {
            print_usage("SkiaOfficialPatchDump");
            return false;
        }
        if (arg[0] == '-') {
            set_error(error, "unknown option: " + arg);
            return false;
        }
        positional.push_back(arg);
    }

    if (positional.empty()) {
        print_usage("SkiaOfficialPatchDump");
        set_error(error, "missing svgPath");
        return false;
    }

    config.svgPath = positional[0];
    config.dumpPath = (positional.size() >= 2) ? positional[1] : default_dump_path_for_svg(config.svgPath);
    *outConfig = std::move(config);
    return true;
}

static bool maybe_prechop(const SkPath& path, SkPath* outPath, std::string* error) {
    if (!outPath) {
        set_error(error, "outPath is null");
        return false;
    }

    *outPath = path;
    if (path.getSegmentMasks() == SkPath::kLine_SegmentMask) {
        return true;
    }

    const SkRect pathBounds = path.getBounds();
    if (pathBounds.isEmpty()) {
        set_error(error, "path bounds are empty");
        return false;
    }

    const float n4 = skgpu::wangs_formula::worst_case_cubic_p4(
        skgpu::tess::kPrecision, pathBounds.width(), pathBounds.height());
    if (n4 <= skgpu::tess::kMaxSegmentsPerCurve_p4) {
        return true;
    }

    if (skgpu::wangs_formula::worst_case_cubic(
                skgpu::tess::kPrecision, pathBounds.width(), pathBounds.height()) >
        skgpu::tess::kMaxSegmentsPerCurve) {
        set_error(error, "path bounds too large for max curve segments");
        return false;
    }

    *outPath = skgpu::tess::PreChopPathCurves(skgpu::tess::kPrecision, path, SkMatrix::I(), pathBounds);
    return true;
}

static const char* fill_patch_mode_name(FillPatchMode mode) {
    switch (mode) {
        case FillPatchMode::kCurves:
            return "curves";
        case FillPatchMode::kWedges:
            return "wedges";
    }
    return "unknown";
}

static FillPatchMode choose_fill_patch_mode(const SkPath& path) {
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

static void build_fixed_templates(skgpu::tess::PatchAttribs attribs,
                                  skia_port::PatchBufferData* outPatch) {
    if (!outPatch) {
        return;
    }
    using namespace skgpu::tess;
    const bool usesFanPoint = static_cast<bool>(attribs & PatchAttribs::kFanPoint);
    const size_t vbSize =
        usesFanPoint ? FixedCountWedges::VertexBufferSize() : FixedCountCurves::VertexBufferSize();
    const size_t ibSize =
        usesFanPoint ? FixedCountWedges::IndexBufferSize() : FixedCountCurves::IndexBufferSize();

    outPatch->fixedVertexBufferTemplate.resize(vbSize);
    outPatch->fixedIndexBufferTemplate.resize(ibSize);
    if (vbSize > 0) {
        skgpu::VertexWriter vw(outPatch->fixedVertexBufferTemplate.data(), vbSize);
        if (usesFanPoint) {
            FixedCountWedges::WriteVertexBuffer(std::move(vw), vbSize);
        } else {
            FixedCountCurves::WriteVertexBuffer(std::move(vw), vbSize);
        }
    }
    if (ibSize > 0) {
        skgpu::VertexWriter iw(outPatch->fixedIndexBufferTemplate.data(), ibSize);
        if (usesFanPoint) {
            FixedCountWedges::WriteIndexBuffer(std::move(iw), ibSize);
        } else {
            FixedCountCurves::WriteIndexBuffer(std::move(iw), ibSize);
        }
    }

    outPatch->fixedVertexStrideBytes =
        static_cast<uint32_t>(usesFanPoint ? FixedCountWedges::VertexBufferStride()
                                           : FixedCountCurves::VertexBufferStride());
    outPatch->fixedVertexCount =
        static_cast<uint32_t>(usesFanPoint ? FixedCountWedges::VertexBufferVertexCount()
                                           : FixedCountCurves::VertexBufferVertexCount());
    outPatch->fixedIndexCount = static_cast<uint32_t>(ibSize / sizeof(uint16_t));
}

template <typename Writer>
static void write_curve_patches(Writer* writer, const SkPath& path) {
    if (!writer) {
        return;
    }
    for (auto [verb, pts, w] : SkPathPriv::Iterate(path)) {
        switch (verb) {
            case SkPathVerb::kQuad:
                writer->writeQuadratic(pts);
                break;
            case SkPathVerb::kConic:
                writer->writeConic(pts, *w);
                break;
            case SkPathVerb::kCubic:
                writer->writeCubic(pts);
                break;
            default:
                break;
        }
    }
}

template <typename Writer>
static void write_wedge_patches(Writer* writer, const SkPath& path) {
    if (!writer) {
        return;
    }
    skgpu::tess::MidpointContourParser parser(path);
    while (parser.parseNextContour()) {
        writer->updateFanPointAttrib(parser.currentMidpoint());
        SkPoint lastPoint = {0.0f, 0.0f};
        SkPoint startPoint = {0.0f, 0.0f};
        for (auto [verb, pts, w] : parser.currentContour()) {
            switch (verb) {
                case SkPathVerb::kMove:
                    startPoint = lastPoint = pts[0];
                    break;
                case SkPathVerb::kLine:
                    writer->writeLine(pts[0], pts[1]);
                    lastPoint = pts[1];
                    break;
                case SkPathVerb::kQuad:
                    writer->writeQuadratic(pts);
                    lastPoint = pts[2];
                    break;
                case SkPathVerb::kConic:
                    writer->writeConic(pts, *w);
                    lastPoint = pts[2];
                    break;
                case SkPathVerb::kCubic:
                    writer->writeCubic(pts);
                    lastPoint = pts[3];
                    break;
                case SkPathVerb::kClose:
                    break;
                default:
                    break;
            }
        }
        if (lastPoint != startPoint) {
            writer->writeLine(lastPoint, startPoint);
        }
    }
}

static bool build_patch_buffer_for_path_mode(const SkPath& path,
                                             FillPatchMode mode,
                                             skia_port::PatchBufferData* outPatch,
                                             std::string* error) {
    if (!outPatch) {
        set_error(error, "outPatch is null");
        return false;
    }
    *outPatch = {};

    SkPath choppedPath;
    if (!maybe_prechop(path, &choppedPath, error)) {
        return false;
    }

    using namespace skgpu::tess;
    using CurveWriter = PatchWriter<CpuLinearPatchAllocator,
                                    Optional<PatchAttribs::kColor>,
                                    Optional<PatchAttribs::kWideColorIfEnabled>,
                                    Optional<PatchAttribs::kExplicitCurveType>,
                                    AddTrianglesWhenChopping,
                                    DiscardFlatCurves>;
    using WedgeWriter = PatchWriter<CpuLinearPatchAllocator,
                                    Required<PatchAttribs::kFanPoint>,
                                    Optional<PatchAttribs::kColor>,
                                    Optional<PatchAttribs::kWideColorIfEnabled>,
                                    Optional<PatchAttribs::kExplicitCurveType>>;

    PatchAttribs attribs = PatchAttribs::kExplicitCurveType;
    if (mode == FillPatchMode::kWedges) {
        attribs |= PatchAttribs::kFanPoint;
        outPatch->preallocPatchCount =
            static_cast<uint32_t>(std::max(0, FixedCountWedges::PreallocCount(choppedPath.countVerbs())));
    } else {
        outPatch->preallocPatchCount =
            static_cast<uint32_t>(std::max(0, FixedCountCurves::PreallocCount(choppedPath.countVerbs())));
    }

    LinearTolerances worstCaseTolerances;
    std::vector<uint8_t> bytes;
    if (mode == FillPatchMode::kWedges) {
        WedgeWriter writer{attribs, &worstCaseTolerances, &bytes};
        writer.setShaderTransform(skgpu::wangs_formula::VectorXform{SkMatrix::I()});
        write_wedge_patches(&writer, choppedPath);
    } else {
        CurveWriter writer{attribs, &worstCaseTolerances, &bytes};
        writer.setShaderTransform(skgpu::wangs_formula::VectorXform{SkMatrix::I()});
        write_curve_patches(&writer, choppedPath);
    }

    const size_t stride = PatchStride(attribs);
    if (stride == 0 || bytes.empty() || bytes.size() % stride != 0) {
        set_error(error,
                  "PatchWriter produced invalid patch payload"
                  " (mode=" + std::string(fill_patch_mode_name(mode)) +
                  ", stride=" + std::to_string(stride) +
                  ", bytes=" + std::to_string(bytes.size()) + ")");
        return false;
    }

    outPatch->data = std::move(bytes);
    outPatch->patchStrideBytes = static_cast<uint32_t>(stride);
    outPatch->patchCount = static_cast<uint32_t>(outPatch->data.size() / stride);
    outPatch->attribMask = static_cast<uint32_t>(attribs);
    outPatch->requiredResolveLevel = worstCaseTolerances.requiredResolveLevel();
    outPatch->maxFixedCountVertexCount = static_cast<bool>(attribs & PatchAttribs::kFanPoint)
                                                 ? FixedCountWedges::VertexCount(worstCaseTolerances)
                                                 : FixedCountCurves::VertexCount(worstCaseTolerances);

    skia_port::PatchBufferData::Chunk chunk;
    chunk.basePatch = 0;
    chunk.patchCount = outPatch->patchCount;
    chunk.byteOffset = 0;
    chunk.byteSize = static_cast<uint32_t>(outPatch->data.size());
    outPatch->chunks.push_back(chunk);

    build_fixed_templates(attribs, outPatch);
    return true;
}

static bool build_patch_buffer_for_path(const SkPath& path,
                                        skia_port::PatchBufferData* outPatch,
                                        FillPatchMode* outMode,
                                        std::string* error) {
    const FillPatchMode primaryMode = choose_fill_patch_mode(path);
    if (build_patch_buffer_for_path_mode(path, primaryMode, outPatch, error)) {
        if (outMode) {
            *outMode = primaryMode;
        }
        return true;
    }

    if (primaryMode == FillPatchMode::kCurves) {
        std::string curveError = error ? *error : std::string();
        if (build_patch_buffer_for_path_mode(path, FillPatchMode::kWedges, outPatch, error)) {
            if (outMode) {
                *outMode = FillPatchMode::kWedges;
            }
            return true;
        }
        if (error && !curveError.empty()) {
            *error = "curve mode failed: " + curveError + "; wedge fallback failed: " + *error;
        }
    }
    return false;
}

}  // namespace

int main(int argc, char** argv) {
    ToolConfig config;
    std::string argError;
    if (!parse_args(argc, argv, &config, &argError)) {
        if (!argError.empty()) {
            std::cerr << "[official][error] " << argError << std::endl;
            return 1;
        }
        return 0;
    }

    std::vector<SkPath> paths;
    std::vector<std::string> ids;
    std::string loadError;
    if (!load_svg_fill_paths(config.svgPath, &paths, &ids, &loadError)) {
        std::cerr << "[official][error] load svg failed: " << loadError << std::endl;
        return 1;
    }
    std::cout << "[official] svg: " << config.svgPath
              << ", fillShapes=" << paths.size()
              << std::endl;

    std::vector<skia_port::PatchBufferData> patches;
    patches.reserve(paths.size());

    uint32_t okCount = 0;
    uint32_t failCount = 0;
    uint64_t totalPatchCount = 0;
    uint64_t totalBytes = 0;
    for (size_t i = 0; i < paths.size(); ++i) {
        skia_port::PatchBufferData patch;
        FillPatchMode patchMode = FillPatchMode::kCurves;
        std::string err;
        const std::string id = (i < ids.size()) ? ids[i] : "";
        if (!build_patch_buffer_for_path(paths[i], &patch, &patchMode, &err)) {
            ++failCount;
            std::cout << "[official][shape " << i << "] id=" << id << " failed: " << err << std::endl;
            continue;
        }
        ++okCount;
        totalPatchCount += patch.patchCount;
        totalBytes += patch.data.size();
        std::cout << "[official][shape " << i << "] id=" << id
                  << ", patches=" << patch.patchCount
                  << ", mode=" << fill_patch_mode_name(patchMode)
                  << ", stride=" << patch.patchStrideBytes
                  << ", bytes=" << patch.data.size()
                  << ", resolveLevel=" << patch.requiredResolveLevel
                  << ", fixedVB=" << patch.fixedVertexBufferTemplate.size()
                  << ", fixedIB=" << patch.fixedIndexBufferTemplate.size()
                  << std::endl;
        patches.push_back(std::move(patch));
    }

    std::string dumpError;
    if (!skia_port::WritePatchDumpFile(config.dumpPath, patches, &dumpError)) {
        std::cerr << "[official][error] write dump failed: " << dumpError << std::endl;
        return 1;
    }

    std::cout << "[official] dump written: " << config.dumpPath
              << ", okShapes=" << okCount
              << ", failedShapes=" << failCount
              << ", totalPatches=" << totalPatchCount
              << ", totalPatchBytes=" << totalBytes
              << std::endl;
    return 0;
}
