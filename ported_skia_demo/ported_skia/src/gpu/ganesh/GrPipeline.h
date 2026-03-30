#pragma once

#include "include/private/gpu/ganesh/GrTypesPriv.h"
#include "src/gpu/ganesh/GrAppliedClip.h"

#include <cstdint>

class GrPipeline {
public:
    enum class InputFlags : uint8_t {
        kNone = 0,
        kWireframe = 1,
    };

    GrPipeline() = default;
    GrPipeline(const GrAppliedHardClip& clip, InputFlags flags, bool stencilOnly)
            : fHasStencilClip(clip.hasStencilClip())
            , fScissorEnabled(clip.scissorState().enabled())
            , fWireframe(flags == InputFlags::kWireframe)
            , fStencilOnly(stencilOnly) {}

    bool hasStencilClip() const { return fHasStencilClip; }
    bool isScissorTestEnabled() const { return fScissorEnabled; }
    bool isWireframe() const { return fWireframe; }
    bool isStencilOnly() const { return fStencilOnly; }

    void visitProxies(const GrVisitProxyFunc&) const {}

private:
    bool fHasStencilClip = false;
    bool fScissorEnabled = false;
    bool fWireframe = false;
    bool fStencilOnly = false;
};
