#pragma once

#include "include/core/SkFlattenable.h"
#include "include/core/SkRefCnt.h"

template <typename T>
inline sk_sp<T> SkiaCompatSelfRef(const T* self) {
    return sk_ref_sp(const_cast<T*>(self));
}

template <typename T>
inline sk_sp<T> SkiaCompatDeserialize(SkFlattenable::Type type,
                                      const void* data,
                                      size_t size,
                                      const SkDeserialProcs* procs) {
    return sk_sp<T>(static_cast<T*>(
            SkFlattenable::Deserialize(type, data, size, procs).release()));
}

template <typename T>
inline sk_sp<T> SkiaCompatKeepSingleOrNull(sk_sp<T> primary, sk_sp<T> secondary) {
    return primary ? (secondary ? nullptr : std::move(primary)) : std::move(secondary);
}
