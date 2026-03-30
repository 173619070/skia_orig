#pragma once

#include "include/core/SkMatrix.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPathEffect.h"
#include "include/core/SkRect.h"
#include "include/core/SkScalar.h"
#include "include/core/SkStrokeRec.h"
#include "include/private/base/SkAssert.h"
#include "include/private/base/SkMalloc.h"
#include "include/private/base/SkTemplates.h"
#include "include/private/base/SkTo.h"
#include "src/core/SkPathEffectBase.h"

#include <cstddef>
#include <cstdint>
#include <utility>

class SkPath;

class GrStyle {
public:
    static const GrStyle& SimpleFill() {
        static const GrStyle kFill(SkStrokeRec::kFill_InitStyle);
        return kFill;
    }

    static const GrStyle& SimpleHairline() {
        static const GrStyle kHairline(SkStrokeRec::kHairline_InitStyle);
        return kHairline;
    }

    enum class Apply {
        kPathEffectOnly,
        kPathEffectAndStrokeRec
    };

    enum KeyFlags {
        kClosed_KeyFlag = 0x1,
        kNoJoins_KeyFlag = 0x2
    };

    static int KeySize(const GrStyle&, Apply, uint32_t flags = 0);
    static void WriteKey(uint32_t*, const GrStyle&, Apply, SkScalar scale, uint32_t flags = 0);

    GrStyle() : GrStyle(SkStrokeRec::kFill_InitStyle) {}

    explicit GrStyle(SkStrokeRec::InitStyle initStyle) : fStrokeRec(initStyle) {}

    explicit GrStyle(const SkStrokeRec& strokeRec) : fStrokeRec(strokeRec) {}

    GrStyle(const SkStrokeRec& strokeRec, sk_sp<SkPathEffect> pathEffect) : fStrokeRec(strokeRec) {
        this->initPathEffect(std::move(pathEffect));
    }

    GrStyle(const SkStrokeRec& strokeRec, std::nullptr_t) : fStrokeRec(strokeRec) {}

    GrStyle(const GrStyle& that)
            : fStrokeRec(that.fStrokeRec)
            , fPathEffect(that.fPathEffect)
            , fDashInfo(that.fDashInfo) {}

    explicit GrStyle(const SkPaint& paint) : fStrokeRec(paint) {
        this->initPathEffect(paint.refPathEffect());
    }

    explicit GrStyle(const SkPaint& paint, SkPaint::Style overrideStyle)
            : fStrokeRec(paint, overrideStyle) {
        this->initPathEffect(paint.refPathEffect());
    }

    GrStyle& operator=(const GrStyle& that) {
        fPathEffect = that.fPathEffect;
        fDashInfo = that.fDashInfo;
        fStrokeRec = that.fStrokeRec;
        return *this;
    }

    void resetToInitStyle(SkStrokeRec::InitStyle fillOrHairline) {
        fDashInfo.reset();
        fPathEffect.reset();
        if (fillOrHairline == SkStrokeRec::kFill_InitStyle) {
            fStrokeRec.setFillStyle();
        } else {
            fStrokeRec.setHairlineStyle();
        }
    }

    bool isSimpleFill() const { return fStrokeRec.isFillStyle() && !fPathEffect; }
    bool isSimpleHairline() const { return fStrokeRec.isHairlineStyle() && !fPathEffect; }

    SkPathEffect* pathEffect() const { return fPathEffect.get(); }
    sk_sp<SkPathEffect> refPathEffect() const { return fPathEffect; }

    bool hasPathEffect() const { return SkToBool(fPathEffect.get()); }
    bool hasNonDashPathEffect() const { return fPathEffect.get() && !this->isDashed(); }
    bool isDashed() const { return fDashInfo.fType == DashType::kDash; }

    SkScalar dashPhase() const {
        SkASSERT(this->isDashed());
        return fDashInfo.fPhase;
    }

    int dashIntervalCnt() const {
        SkASSERT(this->isDashed());
        return fDashInfo.fIntervals.count();
    }

    const SkScalar* dashIntervals() const {
        SkASSERT(this->isDashed());
        return fDashInfo.fIntervals.get();
    }

    const SkStrokeRec& strokeRec() const { return fStrokeRec; }

    bool applies() const {
        return this->pathEffect() || (!fStrokeRec.isFillStyle() && !fStrokeRec.isHairlineStyle());
    }

    static SkScalar MatrixToScaleFactor(const SkMatrix& matrix) {
        return SkScalarAbs(matrix.getMaxScale());
    }

    [[nodiscard]] bool applyPathEffectToPath(SkPath*, SkStrokeRec*, const SkPath&, SkScalar) const;

    [[nodiscard]] bool applyToPath(SkPath* dst,
                                   SkStrokeRec::InitStyle* fillOrHairline,
                                   const SkPath& src,
                                   SkScalar scale) const;

    void adjustBounds(SkRect* dst, const SkRect& src) const {
        *dst = src;
        if (fPathEffect && !as_PEB(fPathEffect)->computeFastBounds(dst)) {
            *dst = src;
        }
        SkScalar radius = fStrokeRec.getInflationRadius();
        dst->outset(radius, radius);
    }

private:
    enum class DashType {
        kNone,
        kDash,
    };

    struct DashInfo {
        DashInfo() = default;
        DashInfo(const DashInfo& that) { *this = that; }

        DashInfo& operator=(const DashInfo& that) {
            fType = that.fType;
            fPhase = that.fPhase;
            fIntervals.reset(that.fIntervals.count());
            sk_careful_memcpy(fIntervals.get(), that.fIntervals.get(),
                              sizeof(SkScalar) * that.fIntervals.count());
            return *this;
        }

        void reset() {
            fType = DashType::kNone;
            fPhase = 0;
            fIntervals.reset(0);
        }

        DashType fType = DashType::kNone;
        SkScalar fPhase = 0;
        skia_private::AutoSTArray<4, SkScalar> fIntervals;
    };

    void initPathEffect(sk_sp<SkPathEffect>);
    bool applyPathEffect(SkPath* dst, SkStrokeRec* strokeRec, const SkPath& src) const;

    SkStrokeRec fStrokeRec;
    sk_sp<SkPathEffect> fPathEffect;
    DashInfo fDashInfo;
};
