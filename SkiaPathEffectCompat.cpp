#include "SkiaCompatInternal.h"

#include "include/core/SkMatrix.h"
#include "include/core/SkPathEffect.h"
#include "src/core/SkPathEffectBase.h"

namespace {

static const SkPathEffectBase& path_effect_base(const SkPathEffect* effect) {
    return *as_PEB(effect);
}

}  // namespace

bool SkPathEffect::filterPath(SkPathBuilder* dst, const SkPath& src, SkStrokeRec* rec) const {
    return this->filterPath(dst, src, rec, nullptr, SkMatrix::I());
}

bool SkPathEffect::filterPath(SkPathBuilder* dst, const SkPath& src, SkStrokeRec* rec,
                              const SkRect* bounds, const SkMatrix& ctm) const {
    return path_effect_base(this).onFilterPath(dst, src, rec, bounds, ctm);
}

bool SkPathEffectBase::asPoints(PointData* results, const SkPath& src,
                                const SkStrokeRec& rec, const SkMatrix& mx,
                                const SkRect* rect) const {
    return this->onAsPoints(results, src, rec, mx, rect);
}

bool SkPathEffect::needsCTM() const {
    return path_effect_base(this).onNeedsCTM();
}

sk_sp<SkPathEffect> SkPathEffect::MakeSum(sk_sp<SkPathEffect> first, sk_sp<SkPathEffect> second) {
    return SkiaCompatKeepSingleOrNull(std::move(first), std::move(second));
}

sk_sp<SkPathEffect> SkPathEffect::MakeCompose(sk_sp<SkPathEffect> outer,
                                              sk_sp<SkPathEffect> inner) {
    return SkiaCompatKeepSingleOrNull(std::move(outer), std::move(inner));
}

void SkPathEffectBase::RegisterFlattenables() {}

sk_sp<SkPathEffect> SkPathEffect::Deserialize(const void* data, size_t size,
                                              const SkDeserialProcs* procs) {
    return SkiaCompatDeserialize<SkPathEffect>(kSkPathEffect_Type, data, size, procs);
}
