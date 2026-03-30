#pragma once

#include "include/core/SkMaskFilter.h"
#include "include/core/SkRect.h"

class SkiaMaskFilterCompatBase : public SkMaskFilter {
public:
    Factory getFactory() const override { return nullptr; }
    const char* getTypeName() const override { return "SkiaMaskFilterCompatBase"; }
    SkFlattenable::Type getFlattenableType() const override { return kSkMaskFilter_Type; }

    virtual void computeFastBounds(const SkRect& src, SkRect* dst) const {
        if (dst) {
            *dst = src;
        }
    }
};

static inline void SkiaMaskFilterCompatComputeFastBounds(const SkMaskFilter* filter,
                                                         const SkRect& src,
                                                         SkRect* dst) {
    if (auto* compat = dynamic_cast<const SkiaMaskFilterCompatBase*>(filter)) {
        compat->computeFastBounds(src, dst);
        return;
    }
    if (dst) {
        *dst = src;
    }
}
