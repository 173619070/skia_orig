#include "SkiaImageFilterCompat.h"

#include "include/core/SkColorFilter.h"
#include "include/core/SkMatrix.h"
#include "include/core/SkRect.h"

namespace {

static const SkiaImageFilterCompatBase* as_compat_image_filter(const SkImageFilter* filter) {
    return dynamic_cast<const SkiaImageFilterCompatBase*>(filter);
}

}  // namespace

SkIRect SkImageFilter::filterBounds(const SkIRect& src,
                                    const SkMatrix&,
                                    MapDirection,
                                    const SkIRect*) const {
    return src;
}

bool SkImageFilter::isColorFilterNode(SkColorFilter**) const {
    return false;
}

bool SkImageFilter::asAColorFilter(SkColorFilter**) const {
    return false;
}

int SkImageFilter::countInputs() const {
    return 0;
}

const SkImageFilter* SkImageFilter::getInput(int) const {
    return nullptr;
}

SkRect SkImageFilter::computeFastBounds(const SkRect& bounds) const {
    return bounds;
}

bool SkImageFilter::canComputeFastBounds() const {
    if (auto* compat = as_compat_image_filter(this)) {
        return compat->onCanComputeFastBounds();
    }
    return false;
}

sk_sp<SkImageFilter> SkImageFilter::makeWithLocalMatrix(const SkMatrix&) const {
    return sk_ref_sp(const_cast<SkImageFilter*>(this));
}
