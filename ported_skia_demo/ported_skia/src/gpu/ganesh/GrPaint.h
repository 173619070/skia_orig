#pragma once

#include "src/core/SkColorData.h"

class GrPaint {
public:
    GrPaint() = default;

    SkPMColor4f getColor4f() const { return fColor; }
    void setColor4f(const SkPMColor4f& c) { fColor = c; }

    void setXPFactory(const void*) {}

private:
    SkPMColor4f fColor = {1, 1, 1, 1};
};
