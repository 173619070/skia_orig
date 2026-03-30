#pragma once

#include <cstdarg>
#include <cstdio>
#include <string>

class GrGLSLVertexBuilder {
public:
    std::string& code() { return fCode; }

    void insertFunction(const char*) {}

    void codeAppend(const char* text) {
        if (text) {
            fCode += text;
        }
    }

    void codeAppendf(const char* format, ...) {
        char buffer[8192];
        va_list args;
        va_start(args, format);
        vsnprintf(buffer, sizeof(buffer), format, args);
        va_end(args);
        fCode += buffer;
    }

private:
    std::string fCode;
};
