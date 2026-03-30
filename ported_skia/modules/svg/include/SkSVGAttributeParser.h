/*
 * Copyright 2016 Google Inc.
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#ifndef SkSVGAttributeParser_DEFINED
#define SkSVGAttributeParser_DEFINED

#include "include/core/SkColor.h"
#include "include/core/SkScalar.h"
#include "include/core/SkTypes.h"
#include "include/private/base/SkNoncopyable.h"
#include "modules/svg/include/SkSVGTypes.h"

#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

class SkMatrix;

class SkSVGAttributeParser : public SkNoncopyable {
public:
    explicit SkSVGAttributeParser(const char[]);

    bool parseViewBox(SkSVGViewBoxType*);
    bool parsePreserveAspectRatio(SkSVGPreserveAspectRatio*);

    template <typename T> using ParseResult = std::optional<T>;

    template <typename T> static ParseResult<T> parse(const char* value) {
        T parsedValue;
        if (SkSVGAttributeParser(value).parse(&parsedValue)) {
            return parsedValue;
        }
        return {};
    }

private:
    class RestoreCurPos {
    public:
        explicit RestoreCurPos(SkSVGAttributeParser* self)
            : fSelf(self), fCurPos(self->fCurPos) {}

        ~RestoreCurPos() {
            if (fSelf) {
                fSelf->fCurPos = this->fCurPos;
            }
        }

        void clear() { fSelf = nullptr; }
    private:
        SkSVGAttributeParser* fSelf;
        const char* fCurPos;

        RestoreCurPos(           const RestoreCurPos&) = delete;
        RestoreCurPos& operator=(const RestoreCurPos&) = delete;
    };

    // Stack-only
    void* operator new(size_t) = delete;
    void* operator new(size_t, void*) = delete;

    template <typename T>
    bool parse(T*);

    template <typename F>
    bool advanceWhile(F func);

    bool parseWSToken();
    bool parseEOSToken();
    bool parseSepToken();
    bool parseCommaWspToken();
    bool parseExpectedStringToken(const char*);
    bool parseScalarToken(SkScalar*);
    bool parseLengthUnitToken(SkSVGLength::Unit*);
    bool parseHexColorToken(SkColor*);
    bool parseSVGColor(SkSVGColor*);
    bool parseSVGColorType(SkSVGColorType*);

    template <typename T, size_t N>
    bool parseKeywords(const char* const (&names)[N], const T (&values)[N], T* result) {
        for (size_t i = 0; i < N; ++i) {
            if (this->parseExpectedStringToken(names[i])) {
                *result = values[i];
                return true;
            }
        }
        return false;
    }

    // The current position in the input string.
    const char* fCurPos;
    const char* fEndPos;

    using INHERITED = SkNoncopyable;
};

#endif // SkSVGAttributeParser_DEFINED
