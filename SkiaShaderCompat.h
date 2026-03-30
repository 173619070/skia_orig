#pragma once

#include "include/core/SkShader.h"

class SkShaderBase : public SkShader {
public:
    Factory getFactory() const override { return nullptr; }
    const char* getTypeName() const override { return "SkShaderBase"; }
    SkFlattenable::Type getFlattenableType() const override { return kSkShader_Type; }
};
