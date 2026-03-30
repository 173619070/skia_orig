#include "SkiaShaderCompat.h"
#include "SkiaCompatInternal.h"

#include "include/core/SkColorFilter.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkMatrix.h"

SkImage* SkShader::isAImage(SkMatrix*, SkTileMode[2]) const {
    return nullptr;
}

sk_sp<SkShader> SkShader::makeWithLocalMatrix(const SkMatrix&) const {
    return SkiaCompatSelfRef(this);
}

sk_sp<SkShader> SkShader::makeWithColorFilter(sk_sp<SkColorFilter>) const {
    return SkiaCompatSelfRef(this);
}

sk_sp<SkShader> SkShader::makeWithWorkingColorSpace(sk_sp<SkColorSpace>,
                                                    sk_sp<SkColorSpace>) const {
    return SkiaCompatSelfRef(this);
}
