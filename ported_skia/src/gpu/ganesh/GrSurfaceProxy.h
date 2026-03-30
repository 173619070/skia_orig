#pragma once

#include "include/core/SkRefCnt.h"
#include "include/core/SkRect.h"
#include "include/core/SkSize.h"
#include "include/gpu/ganesh/GrTypes.h"
#include "src/gpu/ResourceKey.h"
#include "src/gpu/SkBackingFit.h"
#include "src/gpu/ganesh/GrCaps.h"

#include <algorithm>
#include <functional>

class GrRenderTargetProxy;
class GrTextureProxy;
class GrResourceProvider;

class GrSurfaceProxy {
public:
    enum class LazyInstantiationKeyMode {
        kUnsynced,
        kSynced,
    };

    struct LazySurfaceDesc {
        SkISize fDimensions;
        SkBackingFit fFit;
        GrRenderable fRenderable;
        skgpu::Mipmapped fMipmapped;
        int fSampleCnt;
        const GrBackendFormat& fFormat;
        GrTextureType fTextureType;
        GrProtected fProtected;
        skgpu::Budgeted fBudgeted;
    };

    struct LazyCallbackResult {
        LazyCallbackResult() = default;
        LazyCallbackResult(const LazyCallbackResult&) = default;
        LazyCallbackResult(LazyCallbackResult&&) = default;
        LazyCallbackResult(sk_sp<GrTextureProxy> textureProxy,
                           bool releaseCallback = true,
                           LazyInstantiationKeyMode mode = LazyInstantiationKeyMode::kSynced)
                : fTextureProxy(std::move(textureProxy))
                , fKeyMode(mode)
                , fReleaseCallback(releaseCallback) {}

        LazyCallbackResult& operator=(const LazyCallbackResult&) = default;
        LazyCallbackResult& operator=(LazyCallbackResult&&) = default;

        sk_sp<GrTextureProxy> fTextureProxy;
        LazyInstantiationKeyMode fKeyMode = LazyInstantiationKeyMode::kSynced;
        bool fReleaseCallback = true;
    };

    using LazyInstantiateCallback =
            std::function<LazyCallbackResult(GrResourceProvider*, const LazySurfaceDesc&)>;

    enum class UseAllocator {
        kNo = false,
        kYes = true,
    };

    GrSurfaceProxy() = default;
    GrSurfaceProxy(int width,
                   int height,
                   int backingWidth = -1,
                   int backingHeight = -1,
                   GrBackendFormat backendFormat = {})
            : fBackendFormat(std::move(backendFormat)) {
        this->setDimensions(width, height);
        this->setBackingStoreDimensions(backingWidth, backingHeight);
    }

    virtual ~GrSurfaceProxy() = default;

    virtual GrRenderTargetProxy* asRenderTargetProxy() { return nullptr; }
    virtual const GrRenderTargetProxy* asRenderTargetProxy() const { return nullptr; }
    virtual GrTextureProxy* asTextureProxy() { return nullptr; }
    virtual const GrTextureProxy* asTextureProxy() const { return nullptr; }
    virtual bool unique() const { return true; }
    virtual const skgpu::UniqueKey& getUniqueKey() const {
        static const skgpu::UniqueKey kInvalidKey;
        return kInvalidKey;
    }
    virtual bool isLazy() const { return false; }
    virtual bool isInstantiated() const { return true; }
    virtual bool instantiate(GrResourceProvider*) { return this->isInstantiated(); }

    SkISize dimensions() const { return SkISize::Make(fWidth, fHeight); }
    int width() const { return fWidth; }
    int height() const { return fHeight; }
    SkRect getBoundsRect() const { return SkRect::MakeIWH(fWidth, fHeight); }
    const GrBackendFormat& backendFormat() const { return fBackendFormat; }

    SkISize backingStoreDimensions() const { return SkISize::Make(fBackingWidth, fBackingHeight); }
    virtual SkRect backingStoreBoundsRect() const { return SkRect::MakeIWH(fBackingWidth, fBackingHeight); }
    SkIRect backingStoreBoundsIRect() const { return SkIRect::MakeWH(fBackingWidth, fBackingHeight); }

    void setDimensions(int width, int height) {
        fWidth = std::max(width, 0);
        fHeight = std::max(height, 0);
        if (fBackingWidth == 0 && fBackingHeight == 0) {
            fBackingWidth = fWidth;
            fBackingHeight = fHeight;
        }
    }

    void setBackingStoreDimensions(int width, int height) {
        fBackingWidth = (width > 0) ? width : fWidth;
        fBackingHeight = (height > 0) ? height : fHeight;
    }

    void setBackendFormat(const GrBackendFormat& backendFormat) {
        fBackendFormat = backendFormat;
    }

    GrTextureProxy* peekTexture() {
        return this->isInstantiated() ? this->asTextureProxy() : nullptr;
    }

    const GrTextureProxy* peekTexture() const {
        return this->isInstantiated() ? this->asTextureProxy() : nullptr;
    }

    GrRenderTargetProxy* peekRenderTarget() {
        return this->isInstantiated() ? this->asRenderTargetProxy() : nullptr;
    }

    const GrRenderTargetProxy* peekRenderTarget() const {
        return this->isInstantiated() ? this->asRenderTargetProxy() : nullptr;
    }

protected:
    int fWidth = 0;
    int fHeight = 0;
    int fBackingWidth = 0;
    int fBackingHeight = 0;
    GrBackendFormat fBackendFormat;
};

class GrRenderTargetProxy : public GrSurfaceProxy {
public:
    GrRenderTargetProxy() = default;
    GrRenderTargetProxy(int w,
                        int h,
                        int samples = 1,
                        int backingWidth = -1,
                        int backingHeight = -1,
                        GrBackendFormat backendFormat = {})
            : GrSurfaceProxy(w, h, backingWidth, backingHeight, std::move(backendFormat))
            , fSamples(std::max(samples, 1)) {}

    GrRenderTargetProxy* asRenderTargetProxy() override { return this; }
    const GrRenderTargetProxy* asRenderTargetProxy() const override { return this; }

    bool isInstantiated() const override { return fInstantiated; }
    int numSamples() const { return fSamples; }
    int maxWindowRectangles(const GrCaps& caps) const;
    bool canUseStencil(const GrCaps& caps) const;
    bool wrapsVkSecondaryCB() const { return fWrapsVkSecondaryCB; }
    bool supportsVkInputAttachment() const { return fSupportsVkInputAttachment; }

    void setCanUseStencil(bool v) { fCanUseStencil = v; }
    void setInstantiated(bool v = true) { fInstantiated = v; }
    void setWrapsVkSecondaryCB(bool v) { fWrapsVkSecondaryCB = v; }
    void setSupportsVkInputAttachment(bool v) { fSupportsVkInputAttachment = v; }
    void setNeedsStencil(bool v = true) { fNeedsStencil = v; }
    bool needsStencil() const { return fNeedsStencil; }

private:
    int fSamples = 1;
    bool fInstantiated = true;
    bool fCanUseStencil = true;
    bool fWrapsVkSecondaryCB = false;
    bool fSupportsVkInputAttachment = false;
    bool fNeedsStencil = false;
};

class GrTextureProxy : public GrSurfaceProxy, public SkNVRefCnt<GrTextureProxy> {
public:
    GrTextureProxy() = default;
    GrTextureProxy(int w,
                   int h,
                   int backingWidth = -1,
                   int backingHeight = -1,
                   GrBackendFormat backendFormat = {},
                   skgpu::Mipmapped mipmapped = skgpu::Mipmapped::kNo,
                   GrMipmapStatus mipmapStatus = GrMipmapStatus::kNotAllocated,
                   GrTextureType textureType = GrTextureType::k2D)
            : GrSurfaceProxy(w, h, backingWidth, backingHeight, std::move(backendFormat))
            , fMipmapped(mipmapped)
            , fMipmapStatus(mipmapStatus)
            , fTextureType(textureType) {}

    GrTextureProxy* asTextureProxy() override { return this; }
    const GrTextureProxy* asTextureProxy() const override { return this; }
    bool unique() const override { return SkNVRefCnt<GrTextureProxy>::unique(); }
    const skgpu::UniqueKey& getUniqueKey() const override { return fUniqueKey; }
    bool isInstantiated() const override { return fInstantiated; }
    bool instantiate(GrResourceProvider*) override {
        fInstantiated = true;
        return true;
    }

    skgpu::Mipmapped mipmapped() const { return fMipmapped; }
    bool mipmapsAreDirty() const {
        return skgpu::Mipmapped::kYes == fMipmapped && GrMipmapStatus::kValid != fMipmapStatus;
    }
    void markMipmapsDirty() {
        if (skgpu::Mipmapped::kYes == fMipmapped) {
            fMipmapStatus = GrMipmapStatus::kDirty;
        }
    }
    void markMipmapsClean() {
        if (skgpu::Mipmapped::kYes == fMipmapped) {
            fMipmapStatus = GrMipmapStatus::kValid;
        }
    }

    skgpu::Mipmapped proxyMipmapped() const { return fMipmapped; }
    GrTextureType textureType() const {
        return this->backendFormat().isValid() ? this->backendFormat().textureType() : fTextureType;
    }
    bool hasRestrictedSampling() const { return false; }

    void setUniqueKey(const skgpu::UniqueKey& key) { fUniqueKey = key; }
    void clearUniqueKey() { fUniqueKey.reset(); }
    void setInstantiated(bool instantiated = true) { fInstantiated = instantiated; }
    void setTextureType(GrTextureType textureType) { fTextureType = textureType; }

private:
    skgpu::Mipmapped fMipmapped = skgpu::Mipmapped::kNo;
    GrMipmapStatus fMipmapStatus = GrMipmapStatus::kNotAllocated;
    GrTextureType fTextureType = GrTextureType::k2D;
    skgpu::UniqueKey fUniqueKey;
    bool fInstantiated = true;
};

inline int GrRenderTargetProxy::maxWindowRectangles(const GrCaps& caps) const {
    return fWrapsVkSecondaryCB ? 0 : caps.maxWindowRectangles();
}

inline bool GrRenderTargetProxy::canUseStencil(const GrCaps& caps) const {
    return !caps.avoidStencilBuffers() && !fWrapsVkSecondaryCB && fCanUseStencil;
}
