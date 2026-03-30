#pragma once

#include "include/core/SkColorFilter.h"

class SkColorFilterBase : public SkColorFilter {
public:
    Factory getFactory() const override { return nullptr; }
    const char* getTypeName() const override { return "SkColorFilterBase"; }
    SkFlattenable::Type getFlattenableType() const override { return kSkColorFilter_Type; }

    virtual bool onIsAlphaUnchanged() const { return false; }
    virtual bool onAsAColorMode(SkColor*, SkBlendMode*) const { return false; }
    virtual bool onAsAColorMatrix(float[20]) const { return false; }
    virtual SkColor4f onFilterColor4f(const SkColor4f& src,
                                      SkColorSpace*,
                                      SkColorSpace*) const {
        return src;
    }
};
