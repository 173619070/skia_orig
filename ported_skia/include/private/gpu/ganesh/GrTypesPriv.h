/*
 * Minimal Ganesh private type header for ported CPU tessellation adapters.
 */

#ifndef GrTypesPriv_DEFINED
#define GrTypesPriv_DEFINED

#include "include/core/SkPath.h"
#include "include/core/SkPathTypes.h"
#include "include/private/base/SkMacros.h"

#include <cstddef>
#include <cstdint>
#include <functional>

class GrSurfaceProxy;

namespace skgpu {
enum class Mipmapped : bool;
}

using GrVisitProxyFunc = std::function<void(GrSurfaceProxy*, skgpu::Mipmapped)>;

enum class GrPrimitiveType : uint8_t {
    kTriangles,
    kTriangleStrip,
    kPatches,
    kPoints,
    kLines,
    kLineStrip,
};

enum class GrAAType : unsigned {
    kNone,
    kCoverage,
    kMSAA,
    kLast = kMSAA,
};

static const int kGrAATypeCount = static_cast<int>(GrAAType::kLast) + 1;

static constexpr bool GrAATypeIsHW(GrAAType type) {
    switch (type) {
        case GrAAType::kNone:
            return false;
        case GrAAType::kCoverage:
            return false;
        case GrAAType::kMSAA:
            return true;
    }
    return false;
}

enum class GrAA : bool {
    kNo = false,
    kYes = true,
};

enum class GrScissorTest : bool {
    kDisabled = false,
    kEnabled = true,
};

enum class GrClampType {
    kAuto,
    kManual,
};

enum class GrPrimitiveRestart : bool {
    kNo = false,
    kYes = true,
};

enum class GrGpuBufferType {
    kVertex,
    kIndex,
    kDrawIndirect,
    kXferCpuToGpu,
    kXferGpuToCpu,
    kUniform,
};

enum GrAccessPattern {
    kDynamic_GrAccessPattern,
    kStatic_GrAccessPattern,
    kStream_GrAccessPattern,
};

enum class GrLoadOp {
    kLoad,
    kClear,
    kDiscard,
};

enum class GrFillRule : bool {
    kNonzero,
    kEvenOdd,
};

inline GrFillRule GrFillRuleForPathFillType(SkPathFillType fillType) {
    switch (fillType) {
        case SkPathFillType::kWinding:
        case SkPathFillType::kInverseWinding:
            return GrFillRule::kNonzero;
        case SkPathFillType::kEvenOdd:
        case SkPathFillType::kInverseEvenOdd:
            return GrFillRule::kEvenOdd;
    }
    return GrFillRule::kNonzero;
}

inline GrFillRule GrFillRuleForSkPath(const SkPath& path) {
    return GrFillRuleForPathFillType(path.getFillType());
}

enum class GrXferBarrierFlags {
    kNone    = 0,
    kTexture = 1 << 0,
    kBlend   = 1 << 1,
};
SK_MAKE_BITFIELD_CLASS_OPS(GrXferBarrierFlags)

enum class GrDstSampleFlags {
    kNone = 0,
    kRequiresTextureBarrier = 1 << 0,
    kAsInputAttachment = 1 << 1,
};
SK_MAKE_BITFIELD_CLASS_OPS(GrDstSampleFlags)

enum class GrInternalSurfaceFlags {
    kNone = 0,
    kReadOnly = 1 << 0,
    kGLRTFBOIDIs0 = 1 << 1,
    kRequiresManualMSAAResolve = 1 << 2,
    kFramebufferOnly = 1 << 3,
    kVkRTSupportsInputAttachment = 1 << 4,
};
SK_MAKE_BITFIELD_CLASS_OPS(GrInternalSurfaceFlags)

enum class GrMipmapStatus {
    kNotAllocated,
    kDirty,
    kValid,
};

enum class GrColorType {
    kUnknown,
    kAlpha_8,
    kBGR_565,
    kRGB_565,
    kABGR_4444,
    kRGBA_8888,
    kRGBA_8888_SRGB,
    kRGB_888x,
    kRG_88,
    kBGRA_8888,
    kRGBA_1010102,
    kBGRA_1010102,
    kRGB_101010x,
    kRGBA_10x6,
    kGray_8,
    kGrayAlpha_88,
    kAlpha_F16,
    kRGBA_F16,
    kRGB_F16F16F16x,
    kRGBA_F16_Clamped,
    kRGBA_F32,
    kAlpha_16,
    kRG_1616,
    kRG_F16,
    kRGBA_16161616,
    kAlpha_8xxx,
    kAlpha_F32xxx,
    kGray_8xxx,
    kR_8xxx,
    kRGB_888,
    kR_8,
    kR_16,
    kR_F16,
    kGray_F16,
    kBGRA_4444,
    kARGB_4444,
    kLast = kARGB_4444,
};

static const int kGrColorTypeCnt = static_cast<int>(GrColorType::kLast) + 1;

#endif
