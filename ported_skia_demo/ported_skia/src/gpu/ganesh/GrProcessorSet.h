#pragma once

#include "src/core/SkColorData.h"
#include "src/gpu/ganesh/GrProcessorAnalysis.h"
#include "src/gpu/ganesh/GrUserStencilSettings.h"
#include "src/gpu/ganesh/GrPipeline.h"

class GrCaps;
class GrAppliedClip;
class GrPaint;

class GrProcessorSet {
public:
    struct Analysis {
        bool unaffectedByDstValue() const { return fUnaffectedByDstValue; }
        bool usesLocalCoords() const { return fUsesLocalCoords; }
        bool fUnaffectedByDstValue = false;
        bool fUsesLocalCoords = true;
    };

    GrProcessorSet() = default;
    explicit GrProcessorSet(GrPaint&&) {}

    Analysis finalize(const SkPMColor4f&, GrProcessorAnalysisCoverage,
                      const GrAppliedClip*, const GrUserStencilSettings*,
                      const GrCaps&, GrClampType, SkPMColor4f*) {
        fFinalized = true;
        return Analysis{};
    }

    void visitProxies(const GrVisitProxyFunc&) const {}

    bool isFinalized() const { return fFinalized; }

    bool operator!=(const GrProcessorSet&) const { return true; }
    bool operator==(const GrProcessorSet&) const { return false; }

private:
    bool fFinalized = false;
};
