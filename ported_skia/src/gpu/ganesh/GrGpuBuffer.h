/*
 * Minimal CPU-backed GrGpuBuffer base class.
 */

#ifndef GrGpuBuffer_DEFINED
#define GrGpuBuffer_DEFINED

#include "include/core/SkRefCnt.h"
#include "include/private/gpu/ganesh/GrTypesPriv.h"
#include "src/gpu/ganesh/GrBuffer.h"

#include <cstddef>

class GrGpuBuffer : public SkRefCnt, public GrBuffer {
public:
    GrGpuBuffer(size_t sizeInBytes, GrGpuBufferType intendedType, GrAccessPattern accessPattern)
            : fSizeInBytes(sizeInBytes)
            , fAccessPattern(accessPattern)
            , fIntendedType(intendedType) {}

    size_t size() const final { return fSizeInBytes; }
    bool isCpuBuffer() const final { return false; }
    void ref() const final { SkRefCnt::ref(); }
    void unref() const final { SkRefCnt::unref(); }

    GrAccessPattern accessPattern() const { return fAccessPattern; }
    GrGpuBufferType intendedType() const { return fIntendedType; }

protected:
    void setSize(size_t sizeInBytes) { fSizeInBytes = sizeInBytes; }

private:
    size_t fSizeInBytes;
    GrAccessPattern fAccessPattern;
    GrGpuBufferType fIntendedType;
};

#endif
