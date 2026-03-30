/*
 * Minimal SkNoDrawCanvas compatibility shim for ported SVG DOM sources.
 */

#ifndef SkNoDrawCanvas_DEFINED
#define SkNoDrawCanvas_DEFINED

#include "include/core/SkCanvas.h"

class SkNoDrawCanvas : public SkCanvas {
public:
    SkNoDrawCanvas(int width, int height)
            : SkCanvas(width, height) {}

    explicit SkNoDrawCanvas(const SkIRect& bounds)
            : SkCanvas(bounds) {}

    void resetCanvas(int w, int h) { *this = SkNoDrawCanvas(w, h); }
    void resetCanvas(const SkIRect& rect) { *this = SkNoDrawCanvas(rect); }
};

#endif  // SkNoDrawCanvas_DEFINED
