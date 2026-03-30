#pragma once

#include "src/core/SkSLTypeShared.h"

class GrGeometryProcessor;

class GrGLSLVarying {
public:
    explicit GrGLSLVarying(SkSLType = SkSLType::kVoid) {}

    const char* vsOut() const { return "varying_vs"; }
    const char* fsIn() const { return "varying_fs"; }
};

class GrGLSLVaryingHandler {
public:
    void emitAttributes(const GrGeometryProcessor&) {}
    void addVarying(const char*, GrGLSLVarying*) {}
};
