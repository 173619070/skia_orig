/*
 * Minimal SkCanvas compatibility shim for ported SVG DOM sources.
 */

#ifndef SkCanvas_DEFINED
#define SkCanvas_DEFINED

#include "include/core/SkMatrix.h"
#include "include/core/SkPaint.h"
#include "include/core/SkRect.h"

#include <algorithm>
#include <vector>

class SkPath;
class SkRRect;
struct SkPoint;

class SkCanvas {
public:
    SkCanvas() = default;

    SkCanvas(int width, int height, const void* = nullptr)
            : fBounds(SkIRect::MakeWH(std::max(width, 0), std::max(height, 0))) {}

    explicit SkCanvas(const SkIRect& bounds)
            : fBounds(bounds.isEmpty() ? SkIRect::MakeEmpty() : bounds) {}

    virtual ~SkCanvas() = default;

    int save() {
        fMatrixStack.push_back(fMatrix);
        ++fSaveCount;
        return fSaveCount - 1;
    }

    int saveLayer(const SkRect*, const SkPaint*) { return this->save(); }
    int saveLayer(const SkRect&, const SkPaint*) { return this->save(); }

    int getSaveCount() const { return fSaveCount; }

    void restoreToCount(int count) {
        count = std::max(count, 1);
        while (fSaveCount > count && !fMatrixStack.empty()) {
            fMatrix = fMatrixStack.back();
            fMatrixStack.pop_back();
            --fSaveCount;
        }
        if (fSaveCount < count) {
            fSaveCount = count;
        }
    }

    void concat(const SkMatrix& matrix) {
        if (!matrix.isIdentity()) {
            fMatrix.preConcat(matrix);
        }
    }

    SkMatrix getTotalMatrix() const { return fMatrix; }
    void clipPath(const SkPath&, bool) {}
    void clipRect(const SkRect&, bool) {}
    void drawCircle(SkScalar, SkScalar, SkScalar, const SkPaint&) {}
    void drawLine(const SkPoint&, const SkPoint&, const SkPaint&) {}
    void drawOval(const SkRect&, const SkPaint&) {}
    void drawPath(const SkPath&, const SkPaint&) {}
    void drawRRect(const SkRRect&, const SkPaint&) {}

protected:
    SkIRect bounds() const { return fBounds; }

private:
    SkIRect fBounds = SkIRect::MakeEmpty();
    int fSaveCount = 1;
    SkMatrix fMatrix = SkMatrix::I();
    std::vector<SkMatrix> fMatrixStack;
};

#endif  // SkCanvas_DEFINED
