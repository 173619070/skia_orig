#pragma once

#include "SkiaPathMeshPort.h"
#include "SkiaProbeTypes.h"

#include <cstdint>
#include <string>
#include <vector>

namespace skia_port {

struct GpuPassPushConstantsDump {
    float viewportScaleX = 1.0f;
    float viewportScaleY = 1.0f;
    float maxResolveLevel = 0.0f;
    float pad0 = 0.0f;
    float fillColor[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    float shaderMatrixRow0[4] = {1.0f, 0.0f, 0.0f, 0.0f};
    float shaderMatrixRow1[4] = {0.0f, 1.0f, 0.0f, 0.0f};
    float strokeTessArgs[4] = {0.0f, 0.0f, 0.0f, 0.0f};
};

struct GpuPassInputDump {
    GpuPassPushConstantsDump pushConstants;
    uint32_t vertexStrideBytes = 0;
    uint32_t instanceStrideBytes = 0;
    uint32_t indexType = 0;
    std::vector<uint8_t> vertexBytes;
    std::vector<uint8_t> indexBytes;
    std::vector<uint8_t> instanceBytes;
};

struct GpuShapeInputDump {
    std::vector<GpuPassInputDump> passes;
};

struct GpuInputDump {
    uint32_t viewportWidth = 0;
    uint32_t viewportHeight = 0;
    std::vector<GpuShapeInputDump> shapes;
};

enum GpuProbePayloadFlags : uint32_t {
    kGpuProbeHasLocalCoord = 1u << 0,
    kGpuProbeHasDeviceCoord = 1u << 1,
    kGpuProbeHasResolveLevel = 1u << 2,
    kGpuProbeHasEdgeID = 1u << 3,
    kGpuProbeHasCurveType = 1u << 4,
    kGpuProbeHasTangent = 1u << 5,
    kGpuProbeHasNormal = 1u << 6,
    kGpuProbeHasStrokeOutset = 1u << 7,
    kGpuProbeHasMiterExtent = 1u << 8,
    kGpuProbeHasParametricT = 1u << 9,
};

struct GpuProbeRecord {
    uint32_t valid = 0;
    uint32_t shapeIndex = 0;
    uint32_t passIndex = 0;
    uint32_t payloadFlags = 0;
    uint32_t vertexIndex = 0;
    uint32_t instanceIndex = 0;
    uint32_t reserved0 = 0;
    uint32_t reserved1 = 0;
    float glPosition[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float localCoord[2] = {0.0f, 0.0f};
    float deviceCoord[2] = {0.0f, 0.0f};
    float tangent[2] = {0.0f, 0.0f};
    float normal[2] = {0.0f, 0.0f};
    float resolveLevel = 0.0f;
    float edgeID = 0.0f;
    float curveType = 0.0f;
    float strokeOutset = 0.0f;
    float miterExtent = 0.0f;
    float parametricT = 0.0f;
    float reserved2 = 0.0f;
    float reserved3 = 0.0f;
};

static_assert(sizeof(GpuProbeRecord) == 112, "GpuProbeRecord must stay std430-compatible");

struct GpuProbePassDump {
    TessProbePassInfo info;
    std::vector<GpuProbeRecord> records;
};

struct GpuProbeShapeDump {
    std::vector<GpuProbePassDump> passes;
};

struct GpuProbeDump {
    uint32_t viewportWidth = 0;
    uint32_t viewportHeight = 0;
    std::vector<GpuProbeShapeDump> shapes;
};

bool BuildGpuInputDump(const std::vector<TessCapturePlan>& plans,
                       uint32_t viewportWidth,
                       uint32_t viewportHeight,
                       GpuInputDump* out,
                       std::string* error = nullptr);

bool RunGpuProbeDump(const std::vector<TessCapturePlan>& plans,
                     uint32_t viewportWidth,
                     uint32_t viewportHeight,
                     GpuProbeDump* out,
                     std::string* error = nullptr);

bool WriteGpuInputDumpFile(const std::string& dumpPath,
                           const GpuInputDump& dump,
                           std::string* error = nullptr);

bool WriteGpuProbeDumpFile(const std::string& dumpPath,
                           const GpuProbeDump& dump,
                           std::string* error = nullptr);

}  // namespace skia_port
