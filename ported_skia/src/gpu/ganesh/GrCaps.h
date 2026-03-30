#pragma once

#include "include/gpu/ganesh/GrTypes.h"
#include "src/gpu/Swizzle.h"
#include "src/gpu/ganesh/GrShaderCaps.h"

#include <algorithm>
#include <tuple>

class GrCaps {
public:
    GrCaps() = default;
    explicit GrCaps(const GrShaderCaps& shaderCaps)
            : fShaderCaps(shaderCaps) {}

    const GrShaderCaps* shaderCaps() const { return &fShaderCaps; }

    bool drawInstancedSupport() const { return fDrawInstancedSupport; }
    bool avoidStencilBuffers() const { return fAvoidStencilBuffers; }
    bool disableTessellationPathRenderer() const { return fDisableTessellationPathRenderer; }
    int maxWindowRectangles() const { return fMaxWindowRectangles; }
    int internalMultisampleCount(const GrBackendFormat&) const { return fInternalMultisampleCount; }
    skgpu::Swizzle getReadSwizzle(const GrBackendFormat&, GrColorType) const {
        return skgpu::Swizzle::RGBA();
    }
    std::tuple<GrColorType, GrBackendFormat> getFallbackColorTypeAndFormat(GrColorType colorType,
                                                                           int sampleCount) const {
        if (!HasValidFallbackColorTypeRequest(colorType, sampleCount)) {
            return MakeUnknownFallbackColorTypeAndFormat();
        }
        return MakeFallbackColorTypeAndFormat(colorType);
    }

    void setDrawInstancedSupport(bool v) { fDrawInstancedSupport = v; }
    void setAvoidStencilBuffers(bool v) { fAvoidStencilBuffers = v; }
    void setDisableTessellationPathRenderer(bool v) { fDisableTessellationPathRenderer = v; }
    void setMaxWindowRectangles(int v) { fMaxWindowRectangles = ClampNonNegative(v); }
    void setInternalMultisampleCount(int v) { fInternalMultisampleCount = ClampSampleCount(v); }

private:
    static bool HasValidFallbackColorTypeRequest(GrColorType colorType, int sampleCount) {
        return sampleCount >= 1 && colorType != GrColorType::kUnknown;
    }

    static std::tuple<GrColorType, GrBackendFormat> MakeUnknownFallbackColorTypeAndFormat() {
        return {GrColorType::kUnknown, GrBackendFormat()};
    }

    static std::tuple<GrColorType, GrBackendFormat> MakeFallbackColorTypeAndFormat(
            GrColorType colorType) {
        return {colorType, GrBackendFormat::MakeMock()};
    }

    static int ClampNonNegative(int value) { return std::max(value, 0); }
    static int ClampSampleCount(int value) { return std::max(value, 1); }

    GrShaderCaps fShaderCaps;
    bool fDrawInstancedSupport = true;
    bool fAvoidStencilBuffers = false;
    bool fDisableTessellationPathRenderer = false;
    int fMaxWindowRectangles = 0;
    int fInternalMultisampleCount = 1;
};
