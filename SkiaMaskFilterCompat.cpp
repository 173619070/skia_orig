#include "SkiaMaskFilterCompat.h"
#include "SkiaCompatInternal.h"

sk_sp<SkMaskFilter> SkMaskFilter::MakeBlur(SkBlurStyle, SkScalar, bool) {
    return nullptr;
}

sk_sp<SkMaskFilter> SkMaskFilter::Deserialize(const void* data,
                                              size_t size,
                                              const SkDeserialProcs* procs) {
    return SkiaCompatDeserialize<SkMaskFilter>(kSkMaskFilter_Type, data, size, procs);
}
