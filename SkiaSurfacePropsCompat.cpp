#include "include/core/SkSurfaceProps.h"

SkSurfaceProps::SkSurfaceProps()
    : SkSurfaceProps(0, kUnknown_SkPixelGeometry) {}

SkSurfaceProps::SkSurfaceProps(uint32_t flags, SkPixelGeometry pg)
    : SkSurfaceProps(flags, pg, SK_GAMMA_CONTRAST, SK_GAMMA_EXPONENT) {}

SkSurfaceProps::SkSurfaceProps(uint32_t flags,
                               SkPixelGeometry pg,
                               SkScalar textContrast,
                               SkScalar textGamma)
    : fFlags(flags)
    , fPixelGeometry(pg)
    , fTextContrast(textContrast)
    , fTextGamma(textGamma) {}
