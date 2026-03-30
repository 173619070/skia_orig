#include "src/gpu/ganesh/GrStyle.h"

#include "include/core/SkPath.h"
#include "include/core/SkPathBuilder.h"
#include "src/utils/SkDashPathPriv.h"

#include <cstring>

int GrStyle::KeySize(const GrStyle& style, Apply apply, uint32_t flags) {
    static_assert(sizeof(uint32_t) == sizeof(SkScalar));
    int size = 0;
    if (style.isDashed()) {
        size += 2 + style.dashIntervalCnt();
    } else if (style.pathEffect()) {
        return -1;
    }

    if (apply == Apply::kPathEffectOnly) {
        return size;
    }

    if (style.strokeRec().needToApply()) {
        size += 4;
    }
    return size;
}

void GrStyle::WriteKey(uint32_t* key,
                       const GrStyle& style,
                       Apply apply,
                       SkScalar scale,
                       uint32_t flags) {
    SkASSERT(key);
    SkASSERT(KeySize(style, apply, flags) >= 0);
    static_assert(sizeof(uint32_t) == sizeof(SkScalar));

    int i = 0;
    if (style.isDashed()) {
        SkScalar phase = style.dashPhase();
        std::memcpy(&key[i++], &scale, sizeof(scale));
        std::memcpy(&key[i++], &phase, sizeof(phase));

        const int count = style.dashIntervalCnt();
        SkASSERT(0 == (count & 1));
        const int byteCount = count * sizeof(SkScalar);
        std::memcpy(&key[i], style.dashIntervals(), byteCount);
        i += count;
    } else {
        SkASSERT(!style.pathEffect());
    }

    if (apply == Apply::kPathEffectAndStrokeRec && style.strokeRec().needToApply()) {
        std::memcpy(&key[i++], &scale, sizeof(scale));

        static constexpr uint32_t kStyleBits = 2;
        static constexpr uint32_t kJoinBits = 2;
        static constexpr uint32_t kCapBits = 32 - kStyleBits - kJoinBits;
        static constexpr uint32_t kJoinShift = kStyleBits;
        static constexpr uint32_t kCapShift = kJoinShift + kJoinBits;

        SkPaint::Cap cap = SkPaint::kDefault_Cap;
        if (!(flags & kClosed_KeyFlag) || style.pathEffect()) {
            cap = style.strokeRec().getCap();
        }

        SkScalar miter = -1.f;
        SkPaint::Join join = SkPaint::kDefault_Join;
        if (!(flags & kNoJoins_KeyFlag) || style.hasNonDashPathEffect()) {
            join = style.strokeRec().getJoin();
            if (join == SkPaint::kMiter_Join) {
                miter = style.strokeRec().getMiter();
            }
        }

        key[i++] = style.strokeRec().getStyle() |
                   (static_cast<uint32_t>(join) << kJoinShift) |
                   (static_cast<uint32_t>(cap) << kCapShift);

        std::memcpy(&key[i++], &miter, sizeof(miter));

        SkScalar width = style.strokeRec().getWidth();
        std::memcpy(&key[i++], &width, sizeof(width));
    }

    SkASSERT(i == KeySize(style, apply, flags));
}

void GrStyle::initPathEffect(sk_sp<SkPathEffect> pathEffect) {
    SkASSERT(!fPathEffect);
    SkASSERT(fDashInfo.fType == DashType::kNone);
    SkASSERT(0 == fDashInfo.fIntervals.count());
    if (!pathEffect) {
        return;
    }

    if (auto info = as_PEB(pathEffect.get())->asADash()) {
        const SkStrokeRec::Style style = fStrokeRec.getStyle();
        if (style != SkStrokeRec::kFill_Style &&
            style != SkStrokeRec::kStrokeAndFill_Style) {
            fDashInfo.fType = DashType::kDash;
            fDashInfo.fIntervals.reset(SkToInt(info->fIntervals.size()));
            std::memcpy(fDashInfo.fIntervals.data(), info->fIntervals.data(),
                        info->fIntervals.size_bytes());
            fDashInfo.fPhase = info->fPhase;
            fPathEffect = std::move(pathEffect);
        }
    } else {
        fPathEffect = std::move(pathEffect);
    }
}

bool GrStyle::applyPathEffect(SkPath* dst, SkStrokeRec* strokeRec, const SkPath& src) const {
    if (!fPathEffect) {
        return false;
    }
    if (fPathEffect->needsCTM()) {
        return false;
    }

    SkPathBuilder builder;
    if (fDashInfo.fType == DashType::kDash) {
        SkScalar initialDashLength = 0;
        size_t initialDashIndex = 0;
        SkScalar intervalLength = 0;
        SkDashPath::CalcDashParameters(fDashInfo.fPhase,
                                       {fDashInfo.fIntervals.data(),
                                        SkToSizeT(fDashInfo.fIntervals.count())},
                                       &initialDashLength, &initialDashIndex, &intervalLength);
        if (!SkDashPath::InternalFilter(&builder, src, strokeRec, nullptr,
                                        {fDashInfo.fIntervals.data(),
                                         SkToSizeT(fDashInfo.fIntervals.count())},
                                        initialDashLength, SkToS32(initialDashIndex),
                                        intervalLength, fDashInfo.fPhase,
                                        SkDashPath::StrokeRecApplication::kDisallow)) {
            return false;
        }
    } else if (!fPathEffect->filterPath(&builder, src, strokeRec, nullptr, SkMatrix::I())) {
        return false;
    }

    *dst = builder.detach();
    dst->setIsVolatile(true);
    return true;
}

bool GrStyle::applyPathEffectToPath(SkPath* dst,
                                    SkStrokeRec* remainingStroke,
                                    const SkPath& src,
                                    SkScalar scale) const {
    SkASSERT(dst);
    SkASSERT(remainingStroke);

    SkStrokeRec strokeRec = fStrokeRec;
    strokeRec.setResScale(scale);
    if (!this->applyPathEffect(dst, &strokeRec, src)) {
        return false;
    }
    *remainingStroke = strokeRec;
    return true;
}

bool GrStyle::applyToPath(SkPath* dst,
                          SkStrokeRec::InitStyle* fillOrHairline,
                          const SkPath& src,
                          SkScalar scale) const {
    SkASSERT(dst);
    SkASSERT(fillOrHairline);

    SkStrokeRec strokeRec = fStrokeRec;
    strokeRec.setResScale(scale);
    const SkPath* pathForStrokeRec = &src;

    if (this->applyPathEffect(dst, &strokeRec, src)) {
        pathForStrokeRec = dst;
    } else if (fPathEffect) {
        return false;
    }

    if (strokeRec.needToApply()) {
        SkPathBuilder builder;
        if (!strokeRec.applyToPath(&builder, *pathForStrokeRec)) {
            return false;
        }
        *dst = builder.detach();
        dst->setIsVolatile(true);
        *fillOrHairline = SkStrokeRec::kFill_InitStyle;
    } else if (!fPathEffect) {
        return false;
    } else {
        *fillOrHairline = strokeRec.getStyle() == SkStrokeRec::kFill_Style
                ? SkStrokeRec::kFill_InitStyle
                : SkStrokeRec::kHairline_InitStyle;
    }

    return true;
}
