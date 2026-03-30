#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include "ported_skia/src/gpu/tessellate/Tessellation.h"

#include "SkiaPatchDumpIO.h"
#include "SkiaPathMeshPort.h"
#include "SkiaSvgPathLoader.h"

namespace {

struct ToolConfig {
    std::string svgPath;
    std::string dumpPath;
};

static void set_error(std::string* error, const std::string& text) {
    if (error) {
        *error = text;
    }
}

static void print_usage(const char* label) {
    std::cerr
            << "Usage: " << label << " <svgPath> [dumpPath] [options]\n"
            << "Options:\n";
}

static std::string default_dump_path_for_svg(const std::string& svgPath) {
    return svgPath + ".skia_ported.patchbin";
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
            print_usage("SkiaPortedPatchDump");
            return false;
        }
        if (arg[0] == '-') {
            set_error(error, "unknown option: " + arg);
            return false;
        }
        positional.push_back(arg);
    }

    if (positional.empty()) {
        print_usage("SkiaPortedPatchDump");
        set_error(error, "missing svgPath");
        return false;
    }

    config.svgPath = positional[0];
    config.dumpPath = (positional.size() >= 2) ? positional[1] : default_dump_path_for_svg(config.svgPath);
    *outConfig = std::move(config);
    return true;
}

static const char* patch_mode_name(const skia_port::PatchBufferData& patch) {
    using skgpu::tess::PatchAttribs;
    const auto attribMask = static_cast<PatchAttribs>(patch.attribMask);
    return (attribMask & PatchAttribs::kFanPoint) ? "wedges" : "curves";
}

}  // namespace

int main(int argc, char** argv) {
    ToolConfig config;
    std::string argError;
    if (!parse_args(argc, argv, &config, &argError)) {
        if (!argError.empty()) {
            std::cerr << "[ported][error] " << argError << std::endl;
            return 1;
        }
        return 0;
    }

    std::vector<skia_port::SvgFillShape> fillShapes;
    std::string loadError;
    if (!skia_port::LoadSvgFileToFillShapes(config.svgPath, &fillShapes, &loadError)) {
        std::cerr << "[ported][error] load svg failed: " << loadError << std::endl;
        return 1;
    }

    std::cout << "[ported] svg: " << config.svgPath
              << ", fillShapes=" << fillShapes.size()
              << std::endl;

    skia_port::MeshBuildOptions meshOptions;
    skia_port::PatchPrepareOptions prepareOptions;
    prepareOptions.preChopCurvesIfNecessary = true;

    std::vector<skia_port::PatchBufferData> patches;
    patches.reserve(fillShapes.size());

    uint32_t okCount = 0;
    uint32_t failCount = 0;
    uint64_t totalPatchCount = 0;
    uint64_t totalBytes = 0;
    for (size_t i = 0; i < fillShapes.size(); ++i) {
        if (fillShapes[i].skPath.isEmpty()) {
            continue;
        }

        skia_port::PatchBufferData patch;
        std::string error;
        if (!skia_port::BuildPathPatchBufferCopiedSkia(fillShapes[i].skPath,
                                                       meshOptions,
                                                       prepareOptions,
                                                       &patch,
                                                       &error)) {
            ++failCount;
            std::cout << "[ported][shape " << i << "] failed: " << error << std::endl;
            continue;
        }

        ++okCount;
        totalPatchCount += patch.patchCount;
        totalBytes += patch.data.size();
        std::cout << "[ported][shape " << i << "]"
                  << " patches=" << patch.patchCount
                  << ", mode=" << patch_mode_name(patch)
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
        std::cerr << "[ported][error] write dump failed: " << dumpError << std::endl;
        return 1;
    }

    std::cout << "[ported] dump written: " << config.dumpPath
              << ", okShapes=" << okCount
              << ", failedShapes=" << failCount
              << ", totalPatches=" << totalPatchCount
              << ", totalPatchBytes=" << totalBytes
              << std::endl;
    return 0;
}
