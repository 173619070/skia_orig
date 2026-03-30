#pragma once

#include "src/core/SkSLTypeShared.h"

#include <string>

class GrShaderVar {
public:
    GrShaderVar() = default;

    void set(SkSLType type, const char* name) {
        fType = type;
        fName = name ? name : "";
    }

    const char* name() const { return fName.c_str(); }
    SkSLType type() const { return fType; }

private:
    SkSLType fType = SkSLType::kVoid;
    std::string fName;
};
