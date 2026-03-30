#pragma once

#include "include/core/SkSize.h"
#include "include/gpu/ganesh/GrTypes.h"
#include "src/gpu/Swizzle.h"
#include "src/gpu/ganesh/GrSurfaceProxy.h"

#include <type_traits>
#include <utility>

class GrTextureProxy;

class GrSurfaceProxyView {
public:
    GrSurfaceProxyView() = default;

    GrSurfaceProxyView(GrSurfaceProxy* proxy, GrSurfaceOrigin origin, skgpu::Swizzle swizzle)
            : fProxy(proxy), fOrigin(origin), fSwizzle(swizzle) {}

    explicit GrSurfaceProxyView(GrSurfaceProxy* proxy)
            : fProxy(proxy), fOrigin(kTopLeft_GrSurfaceOrigin) {}

    explicit GrSurfaceProxyView(GrRenderTargetProxy* rtProxy)
            : GrSurfaceProxyView(static_cast<GrSurfaceProxy*>(rtProxy)) {}

    explicit operator bool() const { return fProxy != nullptr; }

    bool operator==(const GrSurfaceProxyView& view) const {
        return fProxy == view.fProxy && fOrigin == view.fOrigin && fSwizzle == view.fSwizzle;
    }
    bool operator!=(const GrSurfaceProxyView& other) const { return !(*this == other); }

    int width() const { return this->proxy() ? this->proxy()->width() : 0; }
    int height() const { return this->proxy() ? this->proxy()->height() : 0; }
    SkISize dimensions() const {
        return this->proxy() ? this->proxy()->dimensions() : SkISize::Make(0, 0);
    }

    GrSurfaceProxy* proxy() const { return fProxy; }

    GrTextureProxy* asTextureProxy() const {
        return fProxy ? fProxy->asTextureProxy() : nullptr;
    }

    GrRenderTargetProxy* asRenderTargetProxy() const {
        return fProxy ? fProxy->asRenderTargetProxy() : nullptr;
    }

    GrSurfaceOrigin origin() const { return fOrigin; }
    skgpu::Swizzle swizzle() const { return fSwizzle; }

    void concatSwizzle(skgpu::Swizzle swizzle) {
        fSwizzle = skgpu::Swizzle::Concat(fSwizzle, swizzle);
    }

    GrSurfaceProxyView makeSwizzle(skgpu::Swizzle swizzle) const& {
        GrSurfaceProxyView view = *this;
        view.concatSwizzle(swizzle);
        return view;
    }

    GrSurfaceProxyView makeSwizzle(skgpu::Swizzle swizzle) && {
        this->concatSwizzle(swizzle);
        return std::move(*this);
    }

    void reset() { fProxy = nullptr; }

    using sk_is_trivially_relocatable = std::true_type;

private:
    GrSurfaceProxy* fProxy = nullptr;
    GrSurfaceOrigin fOrigin = kTopLeft_GrSurfaceOrigin;
    skgpu::Swizzle fSwizzle;

    static_assert(::sk_is_trivially_relocatable<decltype(fProxy)>::value);
    static_assert(::sk_is_trivially_relocatable<decltype(fOrigin)>::value);
    static_assert(::sk_is_trivially_relocatable<decltype(fSwizzle)>::value);
};
