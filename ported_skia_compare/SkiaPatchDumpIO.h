#pragma once

#include "SkiaPathMeshPort.h"

#include <string>
#include <vector>

namespace skia_port {

bool WritePatchDumpFile(const std::string& dumpPath,
                        const std::vector<PatchBufferData>& patches,
                        std::string* error = nullptr);

bool ReadPatchDumpFile(const std::string& dumpPath,
                       std::vector<PatchBufferData>* outPatches,
                       std::string* error = nullptr);

}  // namespace skia_port

