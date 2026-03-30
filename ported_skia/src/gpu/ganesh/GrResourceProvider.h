/*
 * Minimal ResourceProvider interface for CPU path tessellation capture.
 */

#ifndef GrResourceProvider_DEFINED
#define GrResourceProvider_DEFINED

#include "include/core/SkRefCnt.h"
#include "include/private/gpu/ganesh/GrTypesPriv.h"
#include "src/gpu/BufferWriter.h"
#include "src/gpu/ResourceKey.h"

#include <cstddef>
#include <cstdint>

class GrGpuBuffer;

class GrResourceProvider {
public:
    using InitializeBufferFn = void(*)(skgpu::VertexWriter, size_t bufferSize);

    virtual ~GrResourceProvider() = default;

    virtual uint32_t contextUniqueID() const = 0;

    virtual sk_sp<const GrGpuBuffer> findOrMakeStaticBuffer(GrGpuBufferType intendedType,
                                                            size_t size,
                                                            const skgpu::UniqueKey& key,
                                                            InitializeBufferFn) = 0;

    virtual sk_sp<const GrGpuBuffer> findOrMakeStaticBuffer(GrGpuBufferType intendedType,
                                                            size_t size,
                                                            const void* staticData,
                                                            const skgpu::UniqueKey& key) = 0;
};

#endif
