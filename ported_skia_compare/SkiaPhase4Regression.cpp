#include "include/core/SkBlendMode.h"
#include "include/core/SkBlender.h"
#include "include/core/SkColorFilter.h"
#include "include/core/SkImageFilter.h"
#include "include/core/SkMaskFilter.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPathEffect.h"
#include "include/core/SkRect.h"
#include "include/core/SkStrokeRec.h"
#include "SkiaColorFilterCompat.h"
#include "SkiaImageFilterCompat.h"
#include "SkiaMaskFilterCompat.h"
#include "src/core/SkBlenderBase.h"
#include "src/core/SkPathEffectBase.h"

#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

class UnknownBlender final : public SkBlenderBase {
public:
    Factory getFactory() const override { return nullptr; }
    const char* getTypeName() const override { return "UnknownBlender"; }
    BlenderType type() const override { return BlenderType::kRuntime; }
    bool onAppendStages(const SkStageRec&) const override { return false; }
};

class AlphaPreservingColorFilter final : public SkColorFilterBase {
public:
    bool onIsAlphaUnchanged() const override { return true; }
};

class AlphaChangingColorFilter final : public SkColorFilterBase {
public:
    const char* getTypeName() const override { return "AlphaChangingColorFilter"; }
};

class OutsetPathEffect final : public SkPathEffectBase {
public:
    explicit OutsetPathEffect(SkScalar outset) : fOutset(outset) {}

    Factory getFactory() const override { return nullptr; }
    const char* getTypeName() const override { return "OutsetPathEffect"; }

    bool onFilterPath(SkPathBuilder*, const SkPath&, SkStrokeRec*, const SkRect*,
                      const SkMatrix&) const override {
        return false;
    }

    bool computeFastBounds(SkRect* bounds) const override {
        if (!bounds) {
            return true;
        }
        bounds->outset(fOutset, fOutset);
        return true;
    }

private:
    SkScalar fOutset;
};

class RejectFastBoundsPathEffect final : public SkPathEffectBase {
public:
    Factory getFactory() const override { return nullptr; }
    const char* getTypeName() const override { return "RejectFastBoundsPathEffect"; }

    bool onFilterPath(SkPathBuilder*, const SkPath&, SkStrokeRec*, const SkRect*,
                      const SkMatrix&) const override {
        return false;
    }

    bool computeFastBounds(SkRect* bounds) const override {
        (void)bounds;
        return false;
    }
};

class OutsetMaskFilter final : public SkiaMaskFilterCompatBase {
public:
    explicit OutsetMaskFilter(SkScalar outset) : fOutset(outset) {}

    void computeFastBounds(const SkRect& src, SkRect* dst) const override {
        if (dst) {
            *dst = src.makeOutset(fOutset, fOutset);
        }
    }

private:
    SkScalar fOutset;
};

class OutsetImageFilter final : public SkiaImageFilterCompatBase {
public:
    explicit OutsetImageFilter(SkScalar outset) : fOutset(outset) {}

    SkRect computeFastBounds(const SkRect& bounds) const override {
        return bounds.makeOutset(fOutset, fOutset);
    }

private:
    bool onCanComputeFastBounds() const override { return true; }

    SkScalar fOutset;
};

class RejectFastBoundsImageFilter final : public SkiaImageFilterCompatBase {
public:
    const char* getTypeName() const override { return "RejectFastBoundsImageFilter"; }
};

struct TestResult {
    std::string name;
    bool passed = false;
    std::string detail;
};

static std::string rect_to_string(const SkRect& rect) {
    std::ostringstream oss;
    oss << "[" << rect.left() << ", " << rect.top() << ", "
        << rect.right() << ", " << rect.bottom() << "]";
    return oss.str();
}

static bool nearly_equal(SkScalar a, SkScalar b) {
    return SkScalarNearlyEqual(a, b);
}

static bool rect_nearly_equal(const SkRect& a, const SkRect& b) {
    return nearly_equal(a.left(), b.left()) &&
           nearly_equal(a.top(), b.top()) &&
           nearly_equal(a.right(), b.right()) &&
           nearly_equal(a.bottom(), b.bottom());
}

static TestResult make_result(std::string name, bool passed, std::string detail) {
    TestResult result;
    result.name = std::move(name);
    result.passed = passed;
    result.detail = std::move(detail);
    return result;
}

static TestResult test_blend_mode_roundtrip() {
    SkPaint paint;
    const bool defaultOk = paint.asBlendMode().has_value() &&
                           paint.asBlendMode().value() == SkBlendMode::kSrcOver &&
                           paint.getBlendMode_or(SkBlendMode::kDst) == SkBlendMode::kSrcOver &&
                           paint.isSrcOver() &&
                           paint.getBlender() == nullptr;

    paint.setBlendMode(SkBlendMode::kSrc);
    const bool srcOk = paint.asBlendMode().has_value() &&
                       paint.asBlendMode().value() == SkBlendMode::kSrc &&
                       paint.getBlendMode_or(SkBlendMode::kDst) == SkBlendMode::kSrc &&
                       !paint.isSrcOver() &&
                       paint.getBlender() != nullptr;

    paint.setBlendMode(SkBlendMode::kSrcOver);
    const bool resetOk = paint.asBlendMode().has_value() &&
                         paint.asBlendMode().value() == SkBlendMode::kSrcOver &&
                         paint.isSrcOver() &&
                         paint.getBlender() == nullptr;

    const bool ok = defaultOk && srcOk && resetOk;
    return make_result("blend_mode_roundtrip",
                       ok,
                       ok ? "default/src/srcOver blend-mode semantics matched upstream"
                          : "SkPaint blend-mode roundtrip did not match expected behavior");
}

static TestResult test_custom_blender_unknown_mode() {
    SkPaint paint;
    paint.setBlender(sk_sp<SkBlender>(new UnknownBlender()));

    const bool ok = !paint.asBlendMode().has_value() &&
                    paint.getBlendMode_or(SkBlendMode::kDst) == SkBlendMode::kDst &&
                    !paint.isSrcOver();
    return make_result("custom_blender_unknown_mode",
                       ok,
                       ok ? "custom blender stayed non-representable as SkBlendMode"
                          : "custom blender was incorrectly treated as a known blend mode");
}

static TestResult test_nothing_to_draw_zero_alpha_srcover() {
    SkPaint paint;
    paint.setAlpha(0);

    const bool ok = paint.nothingToDraw();
    return make_result("nothing_to_draw_zero_alpha_srcover",
                       ok,
                       ok ? "transparent SrcOver paint correctly suppressed drawing"
                          : "transparent SrcOver paint still claimed to draw");
}

static TestResult test_nothing_to_draw_respects_alpha_filters() {
    SkPaint paint;
    paint.setAlpha(0);
    paint.setColorFilter(sk_sp<SkColorFilter>(new AlphaPreservingColorFilter()));
    const bool preservingOk = paint.nothingToDraw();

    paint.setColorFilter(sk_sp<SkColorFilter>(new AlphaChangingColorFilter()));
    const bool changingOk = !paint.nothingToDraw();

    paint.setColorFilter(nullptr);
    paint.setImageFilter(sk_sp<SkImageFilter>(new OutsetImageFilter(1)));
    const bool imageFilterOk = !paint.nothingToDraw();

    const bool ok = preservingOk && changingOk && imageFilterOk;
    return make_result("nothing_to_draw_respects_alpha_filters",
                       ok,
                       ok ? "alpha-changing filters blocked nothingToDraw as expected"
                          : "nothingToDraw did not respect alpha-affecting filters");
}

static TestResult test_nothing_to_draw_dst_blend() {
    SkPaint paint;
    paint.setAlpha(255);
    paint.setBlendMode(SkBlendMode::kDst);

    const bool ok = paint.nothingToDraw();
    return make_result("nothing_to_draw_dst_blend",
                       ok,
                       ok ? "Dst blend correctly suppressed source drawing"
                          : "Dst blend did not suppress drawing");
}

static TestResult test_compute_fast_bounds_fill_returns_orig() {
    SkPaint paint;
    const SkRect orig = SkRect::MakeLTRB(10, 20, 40, 50);
    SkRect storage = SkRect::MakeEmpty();
    const SkRect& result = paint.computeFastBounds(orig, &storage);

    const bool ok = &result == &orig && rect_nearly_equal(result, orig);
    return make_result("compute_fast_bounds_fill_returns_orig",
                       ok,
                       ok ? rect_to_string(result)
                          : "fill fast-bounds path did not return the original rect");
}

static TestResult test_compute_fast_bounds_stroke_outsets_geometry() {
    SkPaint paint;
    paint.setStyle(SkPaint::kStroke_Style);
    paint.setStrokeWidth(10);
    paint.setStrokeJoin(SkPaint::kMiter_Join);
    paint.setStrokeMiter(4);
    paint.setStrokeCap(SkPaint::kSquare_Cap);

    const SkRect orig = SkRect::MakeLTRB(10, 20, 40, 50);
    SkRect storage;
    const SkRect& result = paint.computeFastBounds(orig, &storage);
    const SkScalar radius = SkStrokeRec::GetInflationRadius(paint, paint.getStyle());
    const SkRect expected = orig.makeOutset(radius, radius);

    const bool ok = &result == &storage && rect_nearly_equal(result, expected);
    return make_result("compute_fast_bounds_stroke_outsets_geometry",
                       ok,
                       ok ? rect_to_string(result)
                          : "expected " + rect_to_string(expected) + ", got " +
                                    rect_to_string(result));
}

static TestResult test_compute_fast_bounds_applies_effect_chain() {
    SkPaint paint;
    paint.setPathEffect(sk_sp<SkPathEffect>(new OutsetPathEffect(1)));
    paint.setMaskFilter(sk_sp<SkMaskFilter>(new OutsetMaskFilter(2)));
    paint.setImageFilter(sk_sp<SkImageFilter>(new OutsetImageFilter(3)));

    const SkRect orig = SkRect::MakeLTRB(10, 20, 40, 50);
    SkRect storage;
    const SkRect& result = paint.computeFastBounds(orig, &storage);
    const SkRect expected = orig.makeOutset(6, 6);

    const bool ok = rect_nearly_equal(result, expected);
    return make_result("compute_fast_bounds_applies_effect_chain",
                       ok,
                       ok ? rect_to_string(result)
                          : "expected " + rect_to_string(expected) + ", got " +
                                    rect_to_string(result));
}

static TestResult test_can_compute_fast_bounds_rejects_unknown_effects() {
    SkPaint pathEffectPaint;
    pathEffectPaint.setPathEffect(sk_sp<SkPathEffect>(new RejectFastBoundsPathEffect()));

    SkPaint imageFilterPaint;
    imageFilterPaint.setImageFilter(sk_sp<SkImageFilter>(new RejectFastBoundsImageFilter()));

    const bool ok = !pathEffectPaint.canComputeFastBounds() &&
                    !imageFilterPaint.canComputeFastBounds();
    return make_result("can_compute_fast_bounds_rejects_unknown_effects",
                       ok,
                       ok ? "unsupported path/image filters correctly blocked fast bounds"
                          : "SkPaint accepted fast bounds for unsupported effects");
}

static TestResult test_stroke_rec_from_paint_semantics() {
    SkPaint strokeAndFillZero;
    strokeAndFillZero.setStyle(SkPaint::kStrokeAndFill_Style);
    strokeAndFillZero.setStrokeWidth(0);
    strokeAndFillZero.setStrokeCap(SkPaint::kRound_Cap);
    strokeAndFillZero.setStrokeJoin(SkPaint::kBevel_Join);
    strokeAndFillZero.setStrokeMiter(7);
    const SkStrokeRec fillRec(strokeAndFillZero);

    SkPaint strokeAndFill;
    strokeAndFill.setStyle(SkPaint::kStrokeAndFill_Style);
    strokeAndFill.setStrokeWidth(5);
    strokeAndFill.setStrokeCap(SkPaint::kSquare_Cap);
    strokeAndFill.setStrokeJoin(SkPaint::kRound_Join);
    strokeAndFill.setStrokeMiter(9);
    const SkStrokeRec strokeAndFillRec(strokeAndFill);

    SkPaint hairline;
    hairline.setStyle(SkPaint::kStroke_Style);
    hairline.setStrokeWidth(0);
    const SkStrokeRec hairlineRec(hairline);

    const bool ok = fillRec.getStyle() == SkStrokeRec::kFill_Style &&
                    fillRec.getCap() == SkPaint::kRound_Cap &&
                    fillRec.getJoin() == SkPaint::kBevel_Join &&
                    nearly_equal(fillRec.getMiter(), 7) &&
                    strokeAndFillRec.getStyle() == SkStrokeRec::kStrokeAndFill_Style &&
                    nearly_equal(strokeAndFillRec.getWidth(), 5) &&
                    strokeAndFillRec.getCap() == SkPaint::kSquare_Cap &&
                    strokeAndFillRec.getJoin() == SkPaint::kRound_Join &&
                    nearly_equal(strokeAndFillRec.getMiter(), 9) &&
                    hairlineRec.getStyle() == SkStrokeRec::kHairline_Style;

    return make_result("stroke_rec_from_paint_semantics",
                       ok,
                       ok ? "SkStrokeRec preserved fill/hairline/stroke-and-fill semantics"
                          : "SkStrokeRec no longer matched expected SkPaint style semantics");
}

static std::string render_summary(const std::vector<TestResult>& results) {
    size_t passCount = 0;
    for (const TestResult& result : results) {
        if (result.passed) {
            ++passCount;
        }
    }

    std::ostringstream oss;
    oss << "# Phase 4 Regression Summary\n\n";
    oss << "- Cases: " << results.size() << "\n";
    oss << "- Passed: " << passCount << "\n";
    oss << "- Failed: " << (results.size() - passCount) << "\n\n";
    oss << "| Case | Status | Detail |\n";
    oss << "| --- | --- | --- |\n";
    for (const TestResult& result : results) {
        oss << "| " << result.name << " | "
            << (result.passed ? "PASS" : "FAIL") << " | "
            << result.detail << " |\n";
    }
    return oss.str();
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<TestResult> results;
    results.push_back(test_blend_mode_roundtrip());
    results.push_back(test_custom_blender_unknown_mode());
    results.push_back(test_nothing_to_draw_zero_alpha_srcover());
    results.push_back(test_nothing_to_draw_respects_alpha_filters());
    results.push_back(test_nothing_to_draw_dst_blend());
    results.push_back(test_compute_fast_bounds_fill_returns_orig());
    results.push_back(test_compute_fast_bounds_stroke_outsets_geometry());
    results.push_back(test_compute_fast_bounds_applies_effect_chain());
    results.push_back(test_can_compute_fast_bounds_rejects_unknown_effects());
    results.push_back(test_stroke_rec_from_paint_semantics());

    const std::string summary = render_summary(results);

    if (argc >= 2 && argv[1] && argv[1][0] != '\0') {
        std::ofstream out(argv[1], std::ios::binary);
        out << summary;
    }

    bool allPassed = true;
    for (const TestResult& result : results) {
        if (!result.passed) {
            allPassed = false;
            break;
        }
    }
    return allPassed ? 0 : 1;
}
