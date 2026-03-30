/*
 * Copyright 2016 Google Inc.
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "modules/svg/include/SkSVGAttributeParser.h"

#include "include/core/SkMatrix.h"
#include "include/core/SkPoint.h"
#include "include/core/SkRect.h"
#include "include/utils/SkParse.h"
#include "modules/svg/include/SkSVGTypes.h"

#include <cctype>
#include <math.h>
#include <utility>

namespace {

// TODO: these should be shared with SkParse.cpp

inline bool is_between(char c, char min, char max) {
    SkASSERT(min <= max);
    return (unsigned)(c - min) <= (unsigned)(max - min);
}

inline bool is_ws(char c) {
    return is_between(c, 1, 32);
}

inline bool is_sep(char c) {
    return is_ws(c) || c == ',' || c == ';';
}

inline bool is_hex(char c) {
    return is_between(c, 'a', 'f') ||
           is_between(c, 'A', 'F') ||
           is_between(c, '0', '9');
}

inline int hex_to_nibble(char c) {
    if (is_between(c, '0', '9')) {
        return c - '0';
    }
    if (is_between(c, 'a', 'f')) {
        return 10 + (c - 'a');
    }
    if (is_between(c, 'A', 'F')) {
        return 10 + (c - 'A');
    }
    return -1;
}

}  // namespace

SkSVGAttributeParser::SkSVGAttributeParser(const char attributeString[])
    // TODO: need actual UTF-8 with length.
    : fCurPos(attributeString), fEndPos(fCurPos + strlen(attributeString)) {}

template <typename F>
inline bool SkSVGAttributeParser::advanceWhile(F f) {
    auto initial = fCurPos;
    while (fCurPos < fEndPos && f(*fCurPos)) {
        fCurPos++;
    }
    return fCurPos != initial;
}

bool SkSVGAttributeParser::parseEOSToken() {
    return fCurPos == fEndPos;
}

bool SkSVGAttributeParser::parseSepToken() {
    return this->advanceWhile(is_sep);
}

bool SkSVGAttributeParser::parseWSToken() {
    return this->advanceWhile(is_ws);
}

bool SkSVGAttributeParser::parseCommaWspToken() {
    // comma-wsp:
    //     (wsp+ comma? wsp*) | (comma wsp*)
    return this->parseWSToken() || this->parseExpectedStringToken(",");
}

bool SkSVGAttributeParser::parseExpectedStringToken(const char* expected) {
    const size_t len = std::strlen(expected);
    if (static_cast<size_t>(fEndPos - fCurPos) < len || std::strncmp(fCurPos, expected, len) != 0) {
        return false;
    }
    fCurPos += len;
    return true;
}

bool SkSVGAttributeParser::parseScalarToken(SkScalar* res) {
    if (const char* next = SkParse::FindScalar(fCurPos, res)) {
        fCurPos = next;
        return true;
    }
    return false;
}

bool SkSVGAttributeParser::parseLengthUnitToken(SkSVGLength::Unit* unit) {
    static const struct {
        const char*       fUnitName;
        SkSVGLength::Unit fUnit;
    } gUnitInfo[] = {
        { "%" , SkSVGLength::Unit::kPercentage },
        { "px", SkSVGLength::Unit::kPX         },
    };

    for (size_t i = 0; i < std::size(gUnitInfo); ++i) {
        if (this->parseExpectedStringToken(gUnitInfo[i].fUnitName)) {
            *unit = gUnitInfo[i].fUnit;
            return true;
        }
    }
    return false;
}

bool SkSVGAttributeParser::parseHexColorToken(SkColor* c) {
    RestoreCurPos restoreCurPos(this);

    if (!this->parseExpectedStringToken("#")) {
        return false;
    }
    const char* start = fCurPos;
    const char* end = start;
    while (end < fEndPos && is_hex(*end)) {
        ++end;
    }
    const size_t len = static_cast<size_t>(end - start);
    if (len != 3 && len != 6) {
        return false;
    }
    uint32_t v = 0;
    for (const char* p = start; p < end; ++p) {
        const int nibble = hex_to_nibble(*p);
        if (nibble < 0) {
            return false;
        }
        v = (v << 4) | static_cast<uint32_t>(nibble);
    }
    if (len == 3) {
        v = ((v << 12) & 0x00f00000) |
            ((v <<  8) & 0x000ff000) |
            ((v <<  4) & 0x00000ff0) |
            ((v <<  0) & 0x0000000f);
    }
    *c = v | 0xff000000;
    fCurPos = end;

    restoreCurPos.clear();
    return true;
}

bool SkSVGAttributeParser::parseSVGColorType(SkSVGColorType* color) {
    SkColor c;
    if (!this->parseHexColorToken(&c)) {
        return false;
    }
    *color = SkSVGColorType(c);
    return true;
}

// https://www.w3.org/TR/SVG11/types.html#DataTypeColor
// And https://www.w3.org/TR/CSS2/syndata.html#color-units for the alternative
// forms supported by SVG (e.g. RGB percentages).
template <>
bool SkSVGAttributeParser::parse(SkSVGColorType* color) {
    this->parseWSToken();
    if (!this->parseSVGColorType(color)) {
        return false;
    }
    this->parseWSToken();
    return this->parseEOSToken();
}

bool SkSVGAttributeParser::parseSVGColor(SkSVGColor* color) {
    if (SkSVGColorType c; this->parseSVGColorType(&c)) {
        *color = SkSVGColor(c);
        return true;
    }
    if (this->parseExpectedStringToken("currentColor")) {
        *color = SkSVGColor(SkSVGColor::Type::kCurrentColor);
        return true;
    }
    return false;
}

// https://www.w3.org/TR/SVG11/types.html#InterfaceSVGColor
template <>
bool SkSVGAttributeParser::parse(SkSVGColor* color) {
    this->parseWSToken();
    if (!this->parseSVGColor(color)) {
        return false;
    }
    this->parseWSToken();
    return this->parseEOSToken();
}

// https://www.w3.org/TR/SVG11/types.html#DataTypeNumber
template <>
bool SkSVGAttributeParser::parse(SkSVGNumberType* number) {
    // consume WS
    this->parseWSToken();

    SkScalar s;
    if (this->parseScalarToken(&s)) {
        *number = SkSVGNumberType(s);
        // consume trailing separators
        this->parseSepToken();
        return true;
    }

    return false;
}

// https://www.w3.org/TR/SVG11/types.html#DataTypeLength
template <>
bool SkSVGAttributeParser::parse(SkSVGLength* length) {
    SkScalar s;
    SkSVGLength::Unit u = SkSVGLength::Unit::kNumber;

    if (this->parseScalarToken(&s) &&
        (this->parseLengthUnitToken(&u) || this->parseSepToken() || this->parseEOSToken())) {
        *length = SkSVGLength(s, u);
        // consume trailing separators
        this->parseSepToken();
        return true;
    }

    return false;
}

// https://www.w3.org/TR/SVG11/coords.html#ViewBoxAttribute
bool SkSVGAttributeParser::parseViewBox(SkSVGViewBoxType* vb) {
    SkScalar x, y, w, h;
    this->parseWSToken();

    bool parsedValue = false;
    if (this->parseScalarToken(&x) && this->parseSepToken() &&
        this->parseScalarToken(&y) && this->parseSepToken() &&
        this->parseScalarToken(&w) && this->parseSepToken() &&
        this->parseScalarToken(&h)) {

        *vb = SkSVGViewBoxType(SkRect::MakeXYWH(x, y, w, h));
        parsedValue = true;
        // consume trailing whitespace
        this->parseWSToken();
    }
    return parsedValue && this->parseEOSToken();
}

// https://www.w3.org/TR/SVG11/coords.html#TransformAttribute
template <>
bool SkSVGAttributeParser::parse(SkSVGTransformType* t) {
    SkMatrix matrix = SkMatrix::I();
    auto parseTransformCall = [this](const char* prefix, auto&& parseBody, SkMatrix* out) {
        RestoreCurPos restoreCurPos(this);

        this->parseWSToken();
        if (!this->parseExpectedStringToken(prefix)) {
            return false;
        }
        this->parseWSToken();
        if (!this->parseExpectedStringToken("(")) {
            return false;
        }
        this->parseWSToken();
        if (!parseBody(out)) {
            return false;
        }
        this->parseWSToken();
        if (!this->parseExpectedStringToken(")")) {
            return false;
        }

        restoreCurPos.clear();
        return true;
    };

    bool parsed = false;
    while (true) {
        SkMatrix m;

        if (!( parseTransformCall("matrix", [this](SkMatrix* out) {
                    SkScalar scalars[6];
                    for (int i = 0; i < 6; ++i) {
                        if (!(this->parseScalarToken(scalars + i) &&
                              (i > 4 || this->parseSepToken()))) {
                            return false;
                        }
                    }
                    out->setAll(scalars[0], scalars[2], scalars[4],
                                scalars[1], scalars[3], scalars[5], 0, 0, 1);
                    return true;
                }, &m)
            || parseTransformCall("translate", [this](SkMatrix* out) {
                    SkScalar tx = 0.0f;
                    SkScalar ty = 0.0f;
                    this->parseWSToken();
                    if (!this->parseScalarToken(&tx)) {
                        return false;
                    }
                    if (!this->parseSepToken() || !this->parseScalarToken(&ty)) {
                        ty = 0.0f;
                    }
                    out->setTranslate(tx, ty);
                    return true;
                }, &m)
            || parseTransformCall("scale", [this](SkMatrix* out) {
                    SkScalar sx = 0.0f;
                    SkScalar sy = 0.0f;
                    if (!this->parseScalarToken(&sx)) {
                        return false;
                    }
                    if (!(this->parseSepToken() && this->parseScalarToken(&sy))) {
                        sy = sx;
                    }
                    out->setScale(sx, sy);
                    return true;
                }, &m)
            || parseTransformCall("rotate", [this](SkMatrix* out) {
                    SkScalar angle = 0.0f;
                    if (!this->parseScalarToken(&angle)) {
                        return false;
                    }
                    SkScalar cx = 0.0f;
                    SkScalar cy = 0.0f;
                    if (this->parseSepToken() && this->parseScalarToken(&cx)) {
                        if (!(this->parseSepToken() && this->parseScalarToken(&cy))) {
                            return false;
                        }
                    }
                    out->setRotate(angle, cx, cy);
                    return true;
                }, &m)
            || parseTransformCall("skewX", [this](SkMatrix* out) {
                    SkScalar angle = 0.0f;
                    if (!this->parseScalarToken(&angle)) {
                        return false;
                    }
                    out->setSkewX(tanf(SkDegreesToRadians(angle)));
                    return true;
                }, &m)
            || parseTransformCall("skewY", [this](SkMatrix* out) {
                    SkScalar angle = 0.0f;
                    if (!this->parseScalarToken(&angle)) {
                        return false;
                    }
                    out->setSkewY(tanf(SkDegreesToRadians(angle)));
                    return true;
                }, &m))) {
            break;
        }

        matrix.preConcat(m);
        parsed = true;

        this->parseCommaWspToken();
    }

    this->parseWSToken();
    if (!parsed || !this->parseEOSToken()) {
        return false;
    }

    *t = SkSVGTransformType(matrix);
    return true;
}

// https://www.w3.org/TR/SVG11/painting.html#SpecifyingPaint
template <>
bool SkSVGAttributeParser::parse(SkSVGPaint* paint) {
    SkSVGColor c;
    bool parsedValue = false;

    this->parseWSToken();
    if (this->parseSVGColor(&c)) {
        *paint = SkSVGPaint(std::move(c));
        parsedValue = true;
    } else if (this->parseExpectedStringToken("none")) {
        *paint = SkSVGPaint(SkSVGPaint::Type::kNone);
        parsedValue = true;
    }
    this->parseWSToken();
    return parsedValue && this->parseEOSToken();
}

// https://www.w3.org/TR/SVG11/painting.html#StrokeLinecapProperty
template <>
bool SkSVGAttributeParser::parse(SkSVGLineCap* cap) {
    static constexpr const char* kNames[] = {"butt", "round", "square"};
    static constexpr SkSVGLineCap kValues[] = {
        SkSVGLineCap::kButt,
        SkSVGLineCap::kRound,
        SkSVGLineCap::kSquare,
    };
    return this->parseKeywords(kNames, kValues, cap) && this->parseEOSToken();
}

// https://www.w3.org/TR/SVG11/painting.html#StrokeLinejoinProperty
template <>
bool SkSVGAttributeParser::parse(SkSVGLineJoin* join) {
    static constexpr const char* kNames[] = {"miter", "round", "bevel"};
    static constexpr SkSVGLineJoin::Type kValues[] = {
        SkSVGLineJoin::Type::kMiter,
        SkSVGLineJoin::Type::kRound,
        SkSVGLineJoin::Type::kBevel,
    };
    SkSVGLineJoin::Type type;
    return this->parseKeywords(kNames, kValues, &type) &&
           (*join = SkSVGLineJoin(type), this->parseEOSToken());
}

// https://www.w3.org/TR/SVG11/shapes.html#PolygonElementPointsAttribute
template <>
bool SkSVGAttributeParser::parse(SkSVGPointsType* points) {
    SkSVGPointsType pts;

    // Skip initial wsp.
    // list-of-points:
    //     wsp* coordinate-pairs? wsp*
    this->advanceWhile(is_ws);

    bool parsedValue = false;
    for (;;) {
        // Adjacent coordinate-pairs separated by comma-wsp.
        // coordinate-pairs:
        //     coordinate-pair
        //     | coordinate-pair comma-wsp coordinate-pairs
        if (parsedValue && !this->parseCommaWspToken()) {
            break;
        }

        SkScalar x, y;
        if (!this->parseScalarToken(&x)) {
            break;
        }

        // Coordinate values separated by comma-wsp or '-'.
        // coordinate-pair:
        //     coordinate comma-wsp coordinate
        //     | coordinate negative-coordinate
        if (!this->parseCommaWspToken() && !this->parseEOSToken() && *fCurPos != '-') {
            break;
        }

        if (!this->parseScalarToken(&y)) {
            break;
        }

        pts.push_back(SkPoint::Make(x, y));
        parsedValue = true;
    }

    if (parsedValue && this->parseEOSToken()) {
        *points = std::move(pts);
        return true;
    }

    return false;
}

// https://www.w3.org/TR/SVG11/painting.html#FillRuleProperty
template <>
bool SkSVGAttributeParser::parse(SkSVGFillRule* fillRule) {
    static constexpr const char* kNames[] = {"nonzero", "evenodd"};
    static constexpr SkSVGFillRule::Type kValues[] = {
        SkSVGFillRule::Type::kNonZero,
        SkSVGFillRule::Type::kEvenOdd,
    };
    SkSVGFillRule::Type type;
    return this->parseKeywords(kNames, kValues, &type) &&
           (*fillRule = SkSVGFillRule(type), this->parseEOSToken());
}

// https://www.w3.org/TR/SVG11/painting.html#VisibilityProperty
template <>
bool SkSVGAttributeParser::parse(SkSVGVisibility* visibility) {
    static constexpr const char* kNames[] = {"visible", "hidden"};
    static constexpr SkSVGVisibility::Type kValues[] = {
        SkSVGVisibility::Type::kVisible,
        SkSVGVisibility::Type::kHidden,
    };
    SkSVGVisibility::Type type;
    return this->parseKeywords(kNames, kValues, &type) &&
           (*visibility = SkSVGVisibility(type), this->parseEOSToken());
}

// https://www.w3.org/TR/SVG11/painting.html#StrokeDasharrayProperty
template <>
bool SkSVGAttributeParser::parse(SkSVGDashArray* dashArray) {
    bool parsedValue = false;
    if (this->parseExpectedStringToken("none")) {
        *dashArray = SkSVGDashArray(SkSVGDashArray::Type::kNone);
        parsedValue = true;
    } else {
        std::vector<SkSVGLength> dashes;
        for (;;) {
            SkSVGLength dash;
            // parseLength() also consumes trailing separators.
            if (!this->parse(&dash)) {
                break;
            }

            dashes.push_back(dash);
            parsedValue = true;
        }

        if (parsedValue) {
            *dashArray = SkSVGDashArray(std::move(dashes));
        }
    }

    return parsedValue && this->parseEOSToken();
}

// https://www.w3.org/TR/SVG11/coords.html#PreserveAspectRatioAttribute
bool SkSVGAttributeParser::parsePreserveAspectRatio(SkSVGPreserveAspectRatio* par) {
    bool parsedValue = false;

    // ignoring optional 'defer'
    this->parseExpectedStringToken("defer");
    this->parseWSToken();

    if (this->parseExpectedStringToken("none")) {
        par->fAlign = SkSVGPreserveAspectRatio::kNone;
        parsedValue = true;
    } else if (this->parseExpectedStringToken("xMinYMin")) {
        par->fAlign = SkSVGPreserveAspectRatio::kXMinYMin;
        parsedValue = true;
    } else if (this->parseExpectedStringToken("xMidYMin")) {
        par->fAlign = SkSVGPreserveAspectRatio::kXMidYMin;
        parsedValue = true;
    } else if (this->parseExpectedStringToken("xMaxYMin")) {
        par->fAlign = SkSVGPreserveAspectRatio::kXMaxYMin;
        parsedValue = true;
    } else if (this->parseExpectedStringToken("xMinYMid")) {
        par->fAlign = SkSVGPreserveAspectRatio::kXMinYMid;
        parsedValue = true;
    } else if (this->parseExpectedStringToken("xMidYMid")) {
        par->fAlign = SkSVGPreserveAspectRatio::kXMidYMid;
        parsedValue = true;
    } else if (this->parseExpectedStringToken("xMaxYMid")) {
        par->fAlign = SkSVGPreserveAspectRatio::kXMaxYMid;
        parsedValue = true;
    } else if (this->parseExpectedStringToken("xMinYMax")) {
        par->fAlign = SkSVGPreserveAspectRatio::kXMinYMax;
        parsedValue = true;
    } else if (this->parseExpectedStringToken("xMidYMax")) {
        par->fAlign = SkSVGPreserveAspectRatio::kXMidYMax;
        parsedValue = true;
    } else if (this->parseExpectedStringToken("xMaxYMax")) {
        par->fAlign = SkSVGPreserveAspectRatio::kXMaxYMax;
        parsedValue = true;
    }

    if (parsedValue) {
        parsedValue = true;

        // optional scaling selector
        this->parseWSToken();
        if (this->parseExpectedStringToken("meet")) {
            par->fScale = SkSVGPreserveAspectRatio::kMeet;
        } else if (this->parseExpectedStringToken("slice")) {
            par->fScale = SkSVGPreserveAspectRatio::kSlice;
        }
    }

    return parsedValue && this->parseEOSToken();
}

// https://www.w3.org/TR/SVG11/types.html#DataTypeCoordinates
// https://www.w3.org/TR/SVG11/painting.html#DisplayProperty
template <>
bool SkSVGAttributeParser::parse(SkSVGDisplay* display) {
    static constexpr const char* kNames[] = {"inline", "none"};
    static constexpr SkSVGDisplay kValues[] = {
        SkSVGDisplay::kInline,
        SkSVGDisplay::kNone,
    };
    return this->parseKeywords(kNames, kValues, display) && this->parseEOSToken();
}
