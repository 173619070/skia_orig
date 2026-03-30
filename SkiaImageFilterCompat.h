#pragma once

#include "include/core/SkImageFilter.h"

class SkiaImageFilterCompatBase : public SkImageFilter {
public:
    Factory getFactory() const override { return nullptr; }
    const char* getTypeName() const override { return "SkiaImageFilterCompatBase"; }
    SkFlattenable::Type getFlattenableType() const override { return kSkImageFilter_Type; }
    virtual bool onCanComputeFastBounds() const { return false; }
};
