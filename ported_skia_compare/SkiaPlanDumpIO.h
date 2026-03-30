#pragma once

#include "SkiaPathMeshPort.h"

#include <cstdint>
#include <string>
#include <vector>

namespace skia_port {

bool WritePlanDumpFile(const std::string& dumpPath,
                       const std::vector<TessCapturePlan>& plans,
                       std::string* error = nullptr);

bool ReadPlanDumpFile(const std::string& dumpPath,
                      std::vector<TessCapturePlan>* outPlans,
                      std::string* error = nullptr);

bool CompareBinaryFiles(const std::string& lhsPath,
                        const std::string& rhsPath,
                        bool* outEqual,
                        uint64_t* outFirstDiffOffset = nullptr,
                        uint64_t* outLhsSize = nullptr,
                        uint64_t* outRhsSize = nullptr,
                        std::string* error = nullptr);

}  // namespace skia_port
