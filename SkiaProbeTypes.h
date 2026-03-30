#pragma once

#include <cstdint>

namespace skia_port {

struct TessProbePassInfo {
    uint32_t passKind = 0;
    uint32_t vertexBase = 0;
    uint32_t vertexCount = 0;
    uint32_t instanceBase = 0;
    uint32_t instanceCount = 0;
    uint32_t recordBase = 0;
};

}  // namespace skia_port
