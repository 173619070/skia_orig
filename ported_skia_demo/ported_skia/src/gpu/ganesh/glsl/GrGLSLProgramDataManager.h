#pragma once

#include "src/gpu/ganesh/glsl/GrGLSLUniformHandler.h"

class GrGLSLProgramDataManager {
public:
    using UniformHandle = GrGLSLUniformHandler::UniformHandle;

    void set1f(UniformHandle, float) const {}
    void set2f(UniformHandle, float, float) const {}
    void set3f(UniformHandle, float, float, float) const {}
    void set4f(UniformHandle, float, float, float, float) const {}
    void set4fv(UniformHandle, int, const float*) const {}
};
