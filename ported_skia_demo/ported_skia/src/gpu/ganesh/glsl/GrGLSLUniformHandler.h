#pragma once

#include "src/core/SkSLTypeShared.h"

enum GrShaderFlags {
    kVertex_GrShaderFlag = 1 << 0,
    kFragment_GrShaderFlag = 1 << 1,
};

class GrGLSLUniformHandler {
public:
    struct UniformHandle {
        int fID = -1;
    };

    UniformHandle addUniform(const void*,
                             int,
                             SkSLType,
                             const char* name,
                             const char** outName = nullptr) {
        if (outName) {
            *outName = name;
        }
        return {++fNextID};
    }

private:
    int fNextID = 0;
};
