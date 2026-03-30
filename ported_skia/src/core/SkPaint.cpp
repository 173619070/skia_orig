#include "include/core/SkPaint.h"

#include "include/core/SkBlendMode.h"
#include "include/core/SkBlender.h"
#include "include/core/SkColorFilter.h"
#include "include/core/SkImageFilter.h"
#include "include/core/SkMaskFilter.h"
#include "include/core/SkPathEffect.h"
#include "include/core/SkRect.h"
#include "include/core/SkShader.h"
#include "include/core/SkStrokeRec.h"
#include "SkiaMaskFilterCompat.h"
#include "include/private/base/SkTPin.h"
#include "src/core/SkBlenderBase.h"
#include "src/core/SkPaintDefaults.h"
#include "src/core/SkPathEffectBase.h"

#include <utility>

namespace {

bool affects_alpha(const SkColorFilter* colorFilter) {
    return colorFilter && !colorFilter->isAlphaUnchanged();
}

bool affects_alpha(const SkImageFilter* imageFilter) {
    return imageFilter != nullptr;
}

}  // namespace

SkPaint::SkPaint()
        : fColor4f{0, 0, 0, 1}
        , fWidth{0}
        , fMiterLimit{SkPaintDefaults_MiterLimit}
        , fBitfields{static_cast<unsigned>(false),
                     static_cast<unsigned>(false),
                     static_cast<unsigned>(SkPaint::kDefault_Cap),
                     static_cast<unsigned>(SkPaint::kDefault_Join),
                     static_cast<unsigned>(SkPaint::kFill_Style),
                     0} {
    static_assert(sizeof(fBitfields) == sizeof(fBitfieldsUInt), "");
}

SkPaint::SkPaint(const SkColor4f& color, SkColorSpace* colorSpace) : SkPaint() {
    this->setColor(color, colorSpace);
}

SkPaint::SkPaint(const SkPaint& paint) = default;
SkPaint::SkPaint(SkPaint&& paint) = default;
SkPaint::~SkPaint() = default;
SkPaint& SkPaint::operator=(const SkPaint& paint) = default;
SkPaint& SkPaint::operator=(SkPaint&& paint) = default;

bool operator==(const SkPaint& a, const SkPaint& b) {
#define EQUAL(field) (a.field == b.field)
    return EQUAL(fPathEffect) &&
           EQUAL(fShader) &&
           EQUAL(fMaskFilter) &&
           EQUAL(fColorFilter) &&
           EQUAL(fBlender) &&
           EQUAL(fImageFilter) &&
           EQUAL(fColor4f) &&
           EQUAL(fWidth) &&
           EQUAL(fMiterLimit) &&
           EQUAL(fBitfieldsUInt);
#undef EQUAL
}

void SkPaint::reset() {
    *this = SkPaint();
}

sk_sp<SkColorFilter> SkPaint::refColorFilter() const { return fColorFilter; }
sk_sp<SkBlender> SkPaint::refBlender() const { return fBlender; }
sk_sp<SkImageFilter> SkPaint::refImageFilter() const { return fImageFilter; }
sk_sp<SkMaskFilter> SkPaint::refMaskFilter() const { return fMaskFilter; }
sk_sp<SkPathEffect> SkPaint::refPathEffect() const { return fPathEffect; }
sk_sp<SkShader> SkPaint::refShader() const { return fShader; }

void SkPaint::setColorFilter(sk_sp<SkColorFilter> colorFilter) {
    fColorFilter = std::move(colorFilter);
}

void SkPaint::setBlender(sk_sp<SkBlender> blender) {
    fBlender = std::move(blender);
}

void SkPaint::setImageFilter(sk_sp<SkImageFilter> imageFilter) {
    fImageFilter = std::move(imageFilter);
}

void SkPaint::setMaskFilter(sk_sp<SkMaskFilter> maskFilter) {
    fMaskFilter = std::move(maskFilter);
}

void SkPaint::setPathEffect(sk_sp<SkPathEffect> pathEffect) {
    fPathEffect = std::move(pathEffect);
}

void SkPaint::setShader(sk_sp<SkShader> shader) {
    fShader = std::move(shader);
}

void SkPaint::setStyle(Style style) {
    if (static_cast<unsigned>(style) < kStyleCount) {
        fBitfields.fStyle = style;
    }
}

void SkPaint::setStroke(bool isStroke) {
    fBitfields.fStyle = isStroke ? kStroke_Style : kFill_Style;
}

void SkPaint::setColor(SkColor color) {
    fColor4f = SkColor4f::FromColor(color);
}

void SkPaint::setColor(const SkColor4f& color, SkColorSpace*) {
    fColor4f = color.pinAlpha();
}

void SkPaint::setAlphaf(float a) {
    fColor4f.fA = SkTPin(a, 0.0f, 1.0f);
}

void SkPaint::setARGB(U8CPU a, U8CPU r, U8CPU g, U8CPU b) {
    this->setColor(SkColorSetARGB(a, r, g, b));
}

std::optional<SkBlendMode> SkPaint::asBlendMode() const {
    return fBlender ? as_BB(fBlender)->asBlendMode() : SkBlendMode::kSrcOver;
}

SkBlendMode SkPaint::getBlendMode_or(SkBlendMode defaultMode) const {
    return this->asBlendMode().value_or(defaultMode);
}

bool SkPaint::isSrcOver() const {
    return !fBlender || as_BB(fBlender)->asBlendMode() == SkBlendMode::kSrcOver;
}

void SkPaint::setBlendMode(SkBlendMode mode) {
    this->setBlender(mode == SkBlendMode::kSrcOver ? nullptr : SkBlender::Mode(mode));
}

void SkPaint::setStrokeWidth(SkScalar width) {
    if (width >= 0) {
        fWidth = width;
    }
}

void SkPaint::setStrokeMiter(SkScalar limit) {
    if (limit >= 0) {
        fMiterLimit = limit;
    }
}

void SkPaint::setStrokeCap(Cap ct) {
    if (static_cast<unsigned>(ct) < kCapCount) {
        fBitfields.fCapType = static_cast<unsigned>(ct);
    }
}

void SkPaint::setStrokeJoin(Join jt) {
    if (static_cast<unsigned>(jt) < kJoinCount) {
        fBitfields.fJoinType = static_cast<unsigned>(jt);
    }
}

bool SkPaint::nothingToDraw() const {
    auto blendMode = this->asBlendMode();
    if (!blendMode) {
        return false;
    }
    switch (blendMode.value()) {
        case SkBlendMode::kSrcOver:
        case SkBlendMode::kSrcATop:
        case SkBlendMode::kDstOut:
        case SkBlendMode::kDstOver:
        case SkBlendMode::kPlus:
            if (0 == this->getAlpha()) {
                return !affects_alpha(fColorFilter.get()) && !affects_alpha(fImageFilter.get());
            }
            break;
        case SkBlendMode::kDst:
            return true;
        default:
            break;
    }
    return false;
}

bool SkPaint::canComputeFastBounds() const {
    if (this->getImageFilter() && !this->getImageFilter()->canComputeFastBounds()) {
        return false;
    }
    if (this->getPathEffect() && !as_PEB(this->getPathEffect())->computeFastBounds(nullptr)) {
        return false;
    }
    return true;
}

const SkRect& SkPaint::computeFastBounds(const SkRect& orig, SkRect* storage) const {
    SkASSERT(orig.isSorted());

    const SkPaint::Style style = this->getStyle();
    if (kFill_Style == style) {
        uintptr_t effects = 0;
        effects |= reinterpret_cast<uintptr_t>(this->getMaskFilter());
        effects |= reinterpret_cast<uintptr_t>(this->getPathEffect());
        effects |= reinterpret_cast<uintptr_t>(this->getImageFilter());
        if (!effects) {
            return orig;
        }
    }

    return this->doComputeFastBounds(orig, storage, style);
}

const SkRect& SkPaint::doComputeFastBounds(const SkRect& orig,
                                          SkRect* storage,
                                          Style style) const {
    SkASSERT(storage);

    const SkRect* src = &orig;
    SkRect tmpSrc;
    if (this->getPathEffect()) {
        tmpSrc = orig;
        SkAssertResult(as_PEB(this->getPathEffect())->computeFastBounds(&tmpSrc));
        src = &tmpSrc;
    }

    const SkScalar radius = SkStrokeRec::GetInflationRadius(*this, style);
    *storage = src->makeOutset(radius, radius);

    if (this->getMaskFilter()) {
        SkiaMaskFilterCompatComputeFastBounds(this->getMaskFilter(), *storage, storage);
    }

    if (this->getImageFilter()) {
        *storage = this->getImageFilter()->computeFastBounds(*storage);
    }

    return *storage;
}
