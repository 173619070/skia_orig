#include "SkiaColorFilterCompat.h"
#include "SkiaCompatInternal.h"

namespace {

static const SkColorFilterBase* as_compat_color_filter(const SkColorFilter* filter) {
    return dynamic_cast<const SkColorFilterBase*>(filter);
}

}  // namespace

bool SkColorFilter::asAColorMode(SkColor* color, SkBlendMode* mode) const {
    if (auto* compat = as_compat_color_filter(this)) {
        return compat->onAsAColorMode(color, mode);
    }
    return false;
}

bool SkColorFilter::asAColorMatrix(float matrix[20]) const {
    if (auto* compat = as_compat_color_filter(this)) {
        return compat->onAsAColorMatrix(matrix);
    }
    return false;
}

bool SkColorFilter::isAlphaUnchanged() const {
    if (auto* compat = as_compat_color_filter(this)) {
        return compat->onIsAlphaUnchanged();
    }
    return false;
}

SkColor4f SkColorFilter::filterColor4f(const SkColor4f& srcColor,
                                       SkColorSpace* srcCS,
                                       SkColorSpace* dstCS) const {
    if (auto* compat = as_compat_color_filter(this)) {
        return compat->onFilterColor4f(srcColor, srcCS, dstCS);
    }
    return srcColor;
}

sk_sp<SkColorFilter> SkColorFilter::makeComposed(sk_sp<SkColorFilter>) const {
    return sk_ref_sp(const_cast<SkColorFilter*>(this));
}

sk_sp<SkColorFilter> SkColorFilter::Deserialize(const void* data,
                                                size_t size,
                                                const SkDeserialProcs* procs) {
    return SkiaCompatDeserialize<SkColorFilter>(kSkColorFilter_Type, data, size, procs);
}

sk_sp<SkColorFilter> SkColorFilters::Blend(SkColor, SkBlendMode) {
    return nullptr;
}

sk_sp<SkColorFilter> SkColorFilters::Matrix(const SkColorMatrix&, Clamp) {
    return nullptr;
}

sk_sp<SkColorFilter> SkColorFilters::Matrix(const float[20], Clamp) {
    return nullptr;
}

sk_sp<SkColorFilter> SkColorFilters::HSLAMatrix(const SkColorMatrix&) {
    return nullptr;
}

sk_sp<SkColorFilter> SkColorFilters::HSLAMatrix(const float[20]) {
    return nullptr;
}

sk_sp<SkColorFilter> SkColorFilters::LinearToSRGBGamma() {
    return nullptr;
}

sk_sp<SkColorFilter> SkColorFilters::SRGBToLinearGamma() {
    return nullptr;
}

sk_sp<SkColorFilter> SkColorFilters::Lerp(float, sk_sp<SkColorFilter>, sk_sp<SkColorFilter>) {
    return nullptr;
}

sk_sp<SkColorFilter> SkColorFilters::Table(const uint8_t[256]) {
    return nullptr;
}

sk_sp<SkColorFilter> SkColorFilters::TableARGB(const uint8_t[256],
                                               const uint8_t[256],
                                               const uint8_t[256],
                                               const uint8_t[256]) {
    return nullptr;
}

sk_sp<SkColorFilter> SkColorFilters::Lighting(SkColor, SkColor) {
    return nullptr;
}
