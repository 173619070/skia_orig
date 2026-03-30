#pragma once

#include "include/gpu/GpuTypes.h"
#include "include/private/gpu/ganesh/GrTypesPriv.h"

enum class GrBackendApi : unsigned {
    kOpenGL,
    kVulkan,
    kMetal,
    kDirect3D,
    kMock,
    kUnsupported,
    kOpenGL_GrBackend = kOpenGL,
};

typedef GrBackendApi GrBackend;

static constexpr GrBackendApi kMetal_GrBackend = GrBackendApi::kMetal;
static constexpr GrBackendApi kVulkan_GrBackend = GrBackendApi::kVulkan;
static constexpr GrBackendApi kMock_GrBackend = GrBackendApi::kMock;

using GrRenderable = skgpu::Renderable;
using GrProtected = skgpu::Protected;

enum GrSurfaceOrigin : int {
    kTopLeft_GrSurfaceOrigin,
    kBottomLeft_GrSurfaceOrigin,
};

typedef void* GrDirectContextDestroyedContext;
typedef void (*GrDirectContextDestroyedProc)(GrDirectContextDestroyedContext destroyedContext);

enum class GrTextureType : unsigned {
    kNone,
    k2D,
};

class GrBackendFormat {
public:
    GrBackendFormat() = default;

    static GrBackendFormat MakeMock(GrTextureType textureType = GrTextureType::k2D) {
        return GrBackendFormat(GrBackendApi::kMock, textureType, true);
    }

    bool operator==(const GrBackendFormat& that) const {
        return fBackend == that.fBackend &&
               fValid == that.fValid &&
               fTextureType == that.fTextureType;
    }

    bool operator!=(const GrBackendFormat& that) const { return !(*this == that); }

    GrBackendApi backend() const { return fBackend; }
    GrTextureType textureType() const { return fTextureType; }
    bool isValid() const { return fValid; }

private:
    GrBackendFormat(GrBackendApi backend, GrTextureType textureType, bool valid)
            : fBackend(backend), fValid(valid), fTextureType(textureType) {}

    GrBackendApi fBackend = GrBackendApi::kMock;
    bool fValid = false;
    GrTextureType fTextureType = GrTextureType::kNone;
};
