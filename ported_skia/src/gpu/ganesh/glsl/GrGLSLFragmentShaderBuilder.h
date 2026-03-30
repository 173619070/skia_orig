#pragma once

#include <cstdarg>
#include <cstdio>
#include <string>

class GrGLSLFPFragmentBuilder {
public:
    void codeAppend(const char* text) {
        if (text) {
            fCode += text;
        }
    }

    void codeAppendf(const char* format, ...) {
        char buffer[4096];
        va_list args;
        va_start(args, format);
        vsnprintf(buffer, sizeof(buffer), format, args);
        va_end(args);
        fCode += buffer;
    }

private:
    std::string fCode;
};
