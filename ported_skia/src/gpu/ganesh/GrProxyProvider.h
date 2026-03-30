/*
 * Minimal proxy-provider shell for ported Ganesh runtime adapters.
 */

#ifndef GrProxyProvider_DEFINED
#define GrProxyProvider_DEFINED

#include "include/core/SkRefCnt.h"
#include "include/gpu/GpuTypes.h"
#include "include/gpu/ganesh/GrTypes.h"
#include "include/private/gpu/ganesh/GrTypesPriv.h"
#include "src/gpu/ganesh/GrCaps.h"
#include "src/gpu/ganesh/GrResourceProvider.h"
#include "src/gpu/ganesh/GrSurfaceProxy.h"
#include "src/gpu/SkBackingFit.h"

#include <functional>
#include <memory>
#include <utility>
#include <vector>

class GrProxyProvider {
public:
    using UseAllocator = GrSurfaceProxy::UseAllocator;
    using LazyInstantiationKeyMode = GrSurfaceProxy::LazyInstantiationKeyMode;
    using LazySurfaceDesc = GrSurfaceProxy::LazySurfaceDesc;
    using LazyCallbackResult = GrSurfaceProxy::LazyCallbackResult;
    using LazyInstantiateCallback = GrSurfaceProxy::LazyInstantiateCallback;

    struct TextureInfo {
        skgpu::Mipmapped fMipmapped = skgpu::Mipmapped::kNo;
        GrTextureType fTextureType = GrTextureType::k2D;
    };

    explicit GrProxyProvider(const GrCaps* caps = nullptr)
            : fCaps(caps) {}

    GrRenderTargetProxy* createLazyRenderTargetProxy(LazyInstantiateCallback&& callback,
                                                     const GrBackendFormat& format,
                                                     SkISize dimensions,
                                                     int renderTargetSampleCnt,
                                                     GrInternalSurfaceFlags surfaceFlags,
                                                     const TextureInfo* textureInfo,
                                                     GrMipmapStatus mipmapStatus,
                                                     SkBackingFit fit,
                                                     skgpu::Budgeted budgeted,
                                                     GrProtected isProtected,
                                                     bool wrapsVkSecondaryCB,
                                                     UseAllocator) {
        auto proxy = std::make_unique<LazyRenderTargetProxy>(dimensions.width(),
                                                             dimensions.height(),
                                                             renderTargetSampleCnt,
                                                             format,
                                                             fit,
                                                             mipmapStatus,
                                                             budgeted,
                                                             isProtected,
                                                             textureInfo,
                                                             std::move(callback));
        proxy->setWrapsVkSecondaryCB(wrapsVkSecondaryCB);
        proxy->setSupportsVkInputAttachment(
                surfaceFlags & GrInternalSurfaceFlags::kVkRTSupportsInputAttachment);
        auto* raw = proxy.get();
        fLazyRenderTargets.push_back(std::move(proxy));
        return raw;
    }

    const GrCaps* caps() const { return fCaps; }

private:
    class LazyRenderTargetProxy final : public GrRenderTargetProxy {
    public:
        LazyRenderTargetProxy(int width,
                              int height,
                              int sampleCount,
                              const GrBackendFormat& backendFormat,
                              SkBackingFit fit,
                              GrMipmapStatus mipmapStatus,
                              skgpu::Budgeted budgeted,
                              GrProtected isProtected,
                              const TextureInfo* textureInfo,
                              LazyInstantiateCallback&& callback)
                : GrRenderTargetProxy(width, height, sampleCount, -1, -1, backendFormat)
                , fFit(fit)
                , fMipmapStatus(mipmapStatus)
                , fBudgeted(budgeted)
                , fProtected(isProtected)
                , fTextureInfo(textureInfo ? *textureInfo : TextureInfo{})
                , fTextureProxy(textureInfo
                                        ? sk_sp<GrTextureProxy>(new GrTextureProxy(width,
                                                                                   height,
                                                                                   -1,
                                                                                   -1,
                                                                                   backendFormat,
                                                                                   fTextureInfo.fMipmapped,
                                                                                   mipmapStatus,
                                                                                   fTextureInfo.fTextureType))
                                        : nullptr)
                , fCallback(std::move(callback)) {
            this->setInstantiated(false);
            if (fTextureProxy) {
                fTextureProxy->setInstantiated(false);
            }
        }

        ~LazyRenderTargetProxy() override {
            if (fCallback) {
                fCallback(nullptr, this->callbackDesc());
            }
        }

        GrTextureProxy* asTextureProxy() override { return fTextureProxy.get(); }
        const GrTextureProxy* asTextureProxy() const override { return fTextureProxy.get(); }
        bool isLazy() const override { return static_cast<bool>(fCallback); }
        bool instantiate(GrResourceProvider* resourceProvider) override {
            if (this->isInstantiated()) {
                return true;
            }
            if (!fCallback) {
                return false;
            }

            LazyCallbackResult result = fCallback(resourceProvider, this->callbackDesc());
            if (!result.fTextureProxy) {
                return false;
            }

            if (fTextureProxy &&
                result.fKeyMode == LazyInstantiationKeyMode::kSynced &&
                fTextureProxy->getUniqueKey().isValid()) {
                if (result.fTextureProxy->getUniqueKey().isValid() &&
                    result.fTextureProxy->getUniqueKey() != fTextureProxy->getUniqueKey()) {
                    return false;
                }
                result.fTextureProxy->setUniqueKey(fTextureProxy->getUniqueKey());
            }

            fTextureProxy = std::move(result.fTextureProxy);
            fTextureProxy->setInstantiated(true);
            this->setDimensions(fTextureProxy->width(), fTextureProxy->height());
            this->setBackingStoreDimensions(fTextureProxy->backingStoreDimensions().width(),
                                            fTextureProxy->backingStoreDimensions().height());
            if (fTextureProxy->backendFormat().isValid()) {
                this->setBackendFormat(fTextureProxy->backendFormat());
            }
            this->setInstantiated(true);
            if (result.fReleaseCallback) {
                fCallback = {};
            }
            return true;
        }
        const TextureInfo& textureInfo() const { return fTextureInfo; }
        const LazyInstantiateCallback& callback() const { return fCallback; }
        LazySurfaceDesc callbackDesc() const {
            return LazySurfaceDesc{this->dimensions(),
                                   fFit,
                                   GrRenderable::kYes,
                                   fTextureInfo.fMipmapped,
                                   this->numSamples(),
                                   this->backendFormat(),
                                   fTextureInfo.fTextureType,
                                   fProtected,
                                   fBudgeted};
        }

    private:
        SkBackingFit fFit = SkBackingFit::kExact;
        GrMipmapStatus fMipmapStatus = GrMipmapStatus::kNotAllocated;
        skgpu::Budgeted fBudgeted = skgpu::Budgeted::kYes;
        GrProtected fProtected = GrProtected::kNo;
        TextureInfo fTextureInfo;
        sk_sp<GrTextureProxy> fTextureProxy;
        LazyInstantiateCallback fCallback;
    };

    const GrCaps* fCaps = nullptr;
    std::vector<std::unique_ptr<LazyRenderTargetProxy>> fLazyRenderTargets;
};

#endif
