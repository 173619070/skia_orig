#include "include/core/SkPaint.h"
#include "include/core/SkPath.h"
#include "include/core/SkPathBuilder.h"
#include "include/core/SkPathEffect.h"
#include "include/core/SkRect.h"
#include "include/core/SkStrokeRec.h"
#include "include/effects/SkDashPathEffect.h"
#include "include/gpu/ganesh/GrRecordingContext.h"
#include "include/private/SkIDChangeListener.h"
#include "include/private/gpu/ganesh/GrTypesPriv.h"
#include "src/core/SkPathPriv.h"
#include "src/gpu/ganesh/GrCaps.h"
#include "src/gpu/ganesh/GrClip.h"
#include "src/core/SkPathEffectBase.h"
#include "src/gpu/ganesh/GrSurfaceProxy.h"
#include "src/gpu/ganesh/GrUserStencilSettings.h"
#include "src/gpu/ganesh/SurfaceDrawContext.h"
#include "src/gpu/ganesh/geometry/GrStyledShape.h"
#include "src/gpu/ganesh/ops/TessellationPathRenderer.h"

#include <fstream>
#include <sstream>
#include <string>
#include <cstring>
#include <utility>
#include <vector>

using skgpu::ganesh::PathRenderer;

uint32_t GrStyledShape::testingOnly_getOriginalGenerationID() const {
    if (const auto* lp = this->originalPathForListeners()) {
        return lp->getGenerationID();
    }
    return SkPath().getGenerationID();
}

bool GrStyledShape::testingOnly_isPath() const {
    return fShape.isPath();
}

bool GrStyledShape::testingOnly_isNonVolatilePath() const {
    return fShape.isPath() && !fShape.path().isVolatile();
}

namespace {

class TranslatePathEffect final : public SkPathEffectBase {
public:
    TranslatePathEffect(SkScalar dx, SkScalar dy) : fDX(dx), fDY(dy) {}

    Factory getFactory() const override { return nullptr; }
    const char* getTypeName() const override { return "TranslatePathEffect"; }

    bool onFilterPath(SkPathBuilder* dst,
                      const SkPath& src,
                      SkStrokeRec* rec,
                      const SkRect*,
                      const SkMatrix&) const override {
        if (!dst || !rec) {
            return false;
        }
        dst->reset();
        dst->setFillType(src.getFillType());
        dst->setIsVolatile(true);
        dst->addPath(src, fDX, fDY);
        return true;
    }

    bool computeFastBounds(SkRect* bounds) const override {
        if (!bounds) {
            return true;
        }
        bounds->offset(fDX, fDY);
        return true;
    }

private:
    SkScalar fDX;
    SkScalar fDY;
};

class RejectingPathEffect final : public SkPathEffectBase {
public:
    Factory getFactory() const override { return nullptr; }
    const char* getTypeName() const override { return "RejectingPathEffect"; }

    bool onFilterPath(SkPathBuilder*,
                      const SkPath&,
                      SkStrokeRec*,
                      const SkRect*,
                      const SkMatrix&) const override {
        return false;
    }

    bool computeFastBounds(SkRect*) const override {
        return false;
    }
};

class NoopIDChangeListener final : public SkIDChangeListener {
public:
    void changed() override {}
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

static std::vector<uint32_t> make_unstyled_key(const GrStyledShape& shape) {
    const int size = shape.unstyledKeySize();
    if (size <= 0) {
        return {};
    }
    std::vector<uint32_t> key(size);
    shape.writeUnstyledKey(key.data());
    return key;
}

static SkPaint make_fill_paint(sk_sp<SkPathEffect> pathEffect = nullptr) {
    SkPaint paint;
    paint.setStyle(SkPaint::kFill_Style);
    paint.setStrokeWidth(0);
    paint.setStrokeMiter(4);
    paint.setStrokeCap(SkPaint::kButt_Cap);
    paint.setStrokeJoin(SkPaint::kMiter_Join);
    paint.setPathEffect(std::move(pathEffect));
    return paint;
}

static SkPaint make_stroke_paint(SkScalar width, sk_sp<SkPathEffect> pathEffect = nullptr) {
    SkPaint paint;
    paint.setStyle(SkPaint::kStroke_Style);
    paint.setStrokeWidth(width);
    paint.setStrokeMiter(4);
    paint.setStrokeCap(SkPaint::kRound_Cap);
    paint.setStrokeJoin(SkPaint::kRound_Join);
    paint.setPathEffect(std::move(pathEffect));
    return paint;
}

static SkPaint make_butt_stroke_paint(SkScalar width, sk_sp<SkPathEffect> pathEffect = nullptr) {
    SkPaint paint;
    paint.setStyle(SkPaint::kStroke_Style);
    paint.setStrokeWidth(width);
    paint.setStrokeMiter(4);
    paint.setStrokeCap(SkPaint::kButt_Cap);
    paint.setStrokeJoin(SkPaint::kMiter_Join);
    paint.setPathEffect(std::move(pathEffect));
    return paint;
}

static TestResult test_paint_to_grstyle_path_effect() {
    SkPaint paint = make_fill_paint(sk_sp<SkPathEffect>(new TranslatePathEffect(3, 4)));
    const GrStyle style(paint);

    const bool ok = style.hasPathEffect() &&
                    !style.isSimpleFill() &&
                    GrStyle::KeySize(style, GrStyle::Apply::kPathEffectOnly) < 0 &&
                    GrStyle::KeySize(style, GrStyle::Apply::kPathEffectAndStrokeRec) < 0;
    return make_result(
            "paint_to_grstyle_path_effect",
            ok,
            ok ? "hasPathEffect propagated from SkPaint"
               : "GrStyle did not observe generic path effect or key size stayed non-negative");
}

static TestResult test_styled_bounds_with_path_effect() {
    const SkPath path = SkPath::Rect(SkRect::MakeLTRB(10, 20, 40, 50));
    const GrStyledShape shape(path, make_fill_paint(sk_sp<SkPathEffect>(new TranslatePathEffect(3, 4))));
    const SkRect expected = SkRect::MakeLTRB(13, 24, 43, 54);
    const SkRect actual = shape.styledBounds();
    const bool ok = rect_nearly_equal(actual, expected);
    return make_result("styled_bounds_with_path_effect",
                       ok,
                       ok ? rect_to_string(actual)
                          : "expected " + rect_to_string(expected) + ", got " +
                                    rect_to_string(actual));
}

static TestResult test_dash_metadata_from_paint() {
    static constexpr SkScalar kIntervals[] = {4.0f, 2.0f};
    const SkPaint paint = make_butt_stroke_paint(
            6.0f, SkDashPathEffect::Make(kIntervals, 1.0f));
    const GrStyle style(paint);

    const bool ok = style.hasPathEffect() &&
                    !style.hasNonDashPathEffect() &&
                    style.isDashed() &&
                    style.dashIntervalCnt() == 2 &&
                    nearly_equal(style.dashPhase(), 1.0f) &&
                    nearly_equal(style.dashIntervals()[0], 4.0f) &&
                    nearly_equal(style.dashIntervals()[1], 2.0f) &&
                    GrStyle::KeySize(style, GrStyle::Apply::kPathEffectOnly) == 4 &&
                    GrStyle::KeySize(style, GrStyle::Apply::kPathEffectAndStrokeRec) == 8;
    return make_result(
            "dash_metadata_from_paint",
            ok,
            ok ? "dash metadata and key size propagated into GrStyle"
               : "GrStyle did not retain dash metadata or key size");
}

static TestResult test_dash_fill_ignored() {
    static constexpr SkScalar kIntervals[] = {4.0f, 2.0f};
    const SkPaint paint = make_fill_paint(SkDashPathEffect::Make(kIntervals, 1.0f));
    const GrStyle style(paint);

    const bool ok = style.isSimpleFill() &&
                    !style.hasPathEffect() &&
                    !style.isDashed() &&
                    GrStyle::KeySize(style, GrStyle::Apply::kPathEffectOnly) == 0;
    return make_result("dash_fill_ignored",
                       ok,
                       ok ? "dash path effect was dropped for fill style"
                          : "fill style incorrectly retained dash state");
}

static TestResult test_apply_path_effect_only() {
    const SkPath path = SkPath::Rect(SkRect::MakeLTRB(10, 20, 40, 50));
    const GrStyledShape shape(path, make_fill_paint(sk_sp<SkPathEffect>(new TranslatePathEffect(3, 4))));
    const GrStyledShape applied = shape.applyStyle(GrStyle::Apply::kPathEffectOnly, 1.0f);
    const SkRect expected = SkRect::MakeLTRB(13, 24, 43, 54);
    const bool ok = applied.style().isSimpleFill() &&
                    !applied.style().hasPathEffect() &&
                    rect_nearly_equal(applied.bounds(), expected);
    return make_result("apply_path_effect_only",
                       ok,
                       ok ? rect_to_string(applied.bounds())
                          : "expected translated fill bounds, got " +
                                    rect_to_string(applied.bounds()));
}

static TestResult test_short_path_key_uses_path_data() {
    const SkPath pathA = SkPathBuilder()
                                 .lineTo(10.f, 10.f)
                                 .conicTo(20.f, 20.f, 20.f, 30.f, 0.7f)
                                 .detach();
    const SkPath pathB = SkPathBuilder()
                                 .lineTo(10.f, 10.f)
                                 .conicTo(20.f, 20.f, 20.f, 30.f, 0.7f)
                                 .detach();
    const SkPath pathC = SkPathBuilder()
                                 .lineTo(10.f, 10.f)
                                 .conicTo(21.f, 20.f, 20.f, 30.f, 0.7f)
                                 .detach();

    const GrStyledShape shapeA(pathA);
    const GrStyledShape shapeB(pathB);
    const GrStyledShape shapeC(pathC);
    const auto keyA = make_unstyled_key(shapeA);
    const auto keyB = make_unstyled_key(shapeB);
    const auto keyC = make_unstyled_key(shapeC);

    const bool ok = pathA.getGenerationID() != pathB.getGenerationID() &&
                    !keyA.empty() &&
                    keyA == keyB &&
                    keyA != keyC;
    return make_result("short_path_key_uses_path_data",
                       ok,
                       ok ? "identical short paths keyed by path data instead of genID"
                          : "short-path unstyled key did not match upstream data-key behavior");
}

static TestResult test_volatile_path_has_no_unstyled_key() {
    SkPath path = SkPathBuilder()
                          .moveTo(10, 10)
                          .quadTo(30, 50, 60, 20)
                          .detach();
    path.setIsVolatile(true);
    const GrStyledShape shape(path);
    const int before = SkPathPriv::GenIDChangeListenersCount(path);
    shape.addGenIDChangeListener(sk_sp<SkIDChangeListener>(new NoopIDChangeListener()));
    const int after = SkPathPriv::GenIDChangeListenersCount(path);

    const bool ok = !shape.hasUnstyledKey() &&
                    shape.unstyledKeySize() < 0 &&
                    !shape.testingOnly_isNonVolatilePath() &&
                    after == before;
    return make_result("volatile_path_has_no_unstyled_key",
                       ok,
                       ok ? "volatile path dropped unstyled key and listener source"
                          : "hasKey=" + std::string(shape.hasUnstyledKey() ? "true" : "false") +
                                    " isNonVolatilePath=" +
                                    (shape.testingOnly_isNonVolatilePath() ? "true" : "false") +
                                    " listenerDelta=" + std::to_string(after - before));
}

static TestResult test_dash_apply_path_effect_to_line() {
    static constexpr SkScalar kIntervals[] = {3.0f, 2.0f};
    const GrStyle style(make_butt_stroke_paint(2.0f, SkDashPathEffect::Make(kIntervals, 0.0f)));
    const SkPath src = SkPath::Line({0, 0}, {10, 0});
    SkPath dashed;
    SkStrokeRec remaining(SkStrokeRec::kFill_InitStyle);
    const bool applied = style.applyPathEffectToPath(&dashed, &remaining, src, 1.0f);
    const auto points = dashed.points();
    const bool ok = applied &&
                    remaining.getStyle() == SkStrokeRec::kStroke_Style &&
                    dashed.countVerbs() == 4 &&
                    points.size() == 4 &&
                    nearly_equal(points[0].fX, 0.0f) &&
                    nearly_equal(points[1].fX, 3.0f) &&
                    nearly_equal(points[2].fX, 5.0f) &&
                    nearly_equal(points[3].fX, 8.0f) &&
                    nearly_equal(dashed.getBounds().right(), 8.0f);
    return make_result("dash_apply_path_effect_to_line",
                       ok,
                       ok ? "line dash filtered into two on-segments"
                          : "dash filter did not produce the expected dashed line path");
}

static TestResult test_dash_apply_path_effect_to_cubic() {
    static constexpr SkScalar kIntervals[] = {6.0f, 4.0f};
    const GrStyle style(make_butt_stroke_paint(4.0f, SkDashPathEffect::Make(kIntervals, 1.0f)));
    const SkPath src = SkPathBuilder()
                               .moveTo(0.0f, 0.0f)
                               .cubicTo(12.0f, 18.0f, 48.0f, -18.0f, 60.0f, 0.0f)
                               .detach();
    SkPath dashed;
    SkStrokeRec remaining(SkStrokeRec::kFill_InitStyle);
    const bool applied = style.applyPathEffectToPath(&dashed, &remaining, src, 1.0f);
    const SkRect srcBounds = src.getBounds();
    const SkRect dashedBounds = dashed.getBounds();
    const bool ok = applied &&
                    remaining.getStyle() == SkStrokeRec::kStroke_Style &&
                    !dashed.isEmpty() &&
                    dashed.countVerbs() > 2 &&
                    dashed.countPoints() > 2 &&
                    dashed.getSegmentMasks() != SkPath::kLine_SegmentMask &&
                    dashedBounds.left() >= srcBounds.left() - SK_ScalarNearlyZero &&
                    dashedBounds.right() <= srcBounds.right() + SK_ScalarNearlyZero;
    return make_result("dash_apply_path_effect_to_cubic",
                       ok,
                       ok ? "cubic dash filter produced curved dashed segments"
                          : "expected dashed cubic output, got verbs=" +
                                    std::to_string(dashed.countVerbs()) +
                                    " segmentMask=" +
                                    std::to_string(dashed.getSegmentMasks()));
}

static TestResult test_apply_path_effect_and_stroke() {
    const SkPath path = SkPath::Rect(SkRect::MakeLTRB(10, 20, 40, 50));
    const GrStyledShape shape(path,
                              make_stroke_paint(6.0f,
                                                sk_sp<SkPathEffect>(new TranslatePathEffect(3, 4))));
    const GrStyledShape applied = shape.applyStyle(GrStyle::Apply::kPathEffectAndStrokeRec, 1.0f);
    const SkRect expected = SkRect::MakeLTRB(10, 21, 46, 57);
    const bool ok = applied.style().isSimpleFill() &&
                    !applied.style().hasPathEffect() &&
                    rect_nearly_equal(applied.bounds(), expected);
    return make_result("apply_path_effect_and_stroke",
                       ok,
                       ok ? rect_to_string(applied.bounds())
                          : "expected stroked translated bounds " +
                                    rect_to_string(expected) + ", got " +
                                    rect_to_string(applied.bounds()));
}

static TestResult test_inherited_key_chain_matches_full_apply() {
    const SkPath path = SkPathBuilder()
                                .moveTo(10, 10)
                                .quadTo(30, 50, 60, 20)
                                .detach();
    static constexpr SkScalar kIntervals[] = {4.0f, 2.0f};
    const GrStyledShape shape(
            path,
            make_butt_stroke_paint(6.0f, SkDashPathEffect::Make(kIntervals, 1.0f)));
    const GrStyledShape full = shape.applyStyle(GrStyle::Apply::kPathEffectAndStrokeRec, 1.0f);
    const GrStyledShape peOnly = shape.applyStyle(GrStyle::Apply::kPathEffectOnly, 1.0f);
    const GrStyledShape peThenStroke =
            peOnly.applyStyle(GrStyle::Apply::kPathEffectAndStrokeRec, 1.0f);
    const auto fullKey = make_unstyled_key(full);
    const auto peThenStrokeKey = make_unstyled_key(peThenStroke);
    const bool keysEqual = fullKey == peThenStrokeKey;
    const bool boundsEqual = rect_nearly_equal(full.bounds(), peThenStroke.bounds());

    const bool ok = full.style().isSimpleFill() &&
                    peThenStroke.style().isSimpleFill() &&
                    !fullKey.empty() &&
                    keysEqual &&
                    boundsEqual;
    return make_result("inherited_key_chain_matches_full_apply",
                       ok,
                       ok ? "ApplyFullStyle(ApplyPathEffect(shape)) matched ApplyFullStyle(shape)"
                          : "fullKey=" + std::to_string(fullKey.size()) +
                                    " peThenStrokeKey=" + std::to_string(peThenStrokeKey.size()) +
                                    " keysEqual=" + (keysEqual ? "true" : "false") +
                                    " boundsEqual=" + (boundsEqual ? "true" : "false") +
                                    " fullBounds=" + rect_to_string(full.bounds()) +
                                    " peBounds=" + rect_to_string(peThenStroke.bounds()));
}

static TestResult test_path_effect_preserves_original_genid_and_listener_chain() {
    const SkPath path = SkPathBuilder()
                                .moveTo(10, 10)
                                .quadTo(30, 50, 60, 20)
                                .detach();
    const int before = SkPathPriv::GenIDChangeListenersCount(path);
    const GrStyledShape shape(path, make_fill_paint(sk_sp<SkPathEffect>(new TranslatePathEffect(3, 4))));
    const GrStyledShape applied = shape.applyStyle(GrStyle::Apply::kPathEffectOnly, 1.0f);
    applied.addGenIDChangeListener(sk_sp<SkIDChangeListener>(new NoopIDChangeListener()));
    const int after = SkPathPriv::GenIDChangeListenersCount(path);

    const bool ok = applied.testingOnly_isPath() &&
                    applied.testingOnly_getOriginalGenerationID() == path.getGenerationID() &&
                    after == before + 1;
    return make_result("path_effect_preserves_original_genid_and_listener_chain",
                       ok,
                       ok ? "derived path kept original genID/listener source"
                          : "derived path lost original genID or listener propagation");
}

static TestResult test_rejecting_path_effect_fallback() {
    const SkPath path = SkPath::Rect(SkRect::MakeLTRB(10, 20, 40, 50));
    const GrStyledShape shape(path,
                              make_stroke_paint(6.0f,
                                                sk_sp<SkPathEffect>(new RejectingPathEffect())));
    const GrStyledShape applied = shape.applyStyle(GrStyle::Apply::kPathEffectAndStrokeRec, 1.0f);
    const SkRect expected = SkRect::MakeLTRB(7, 17, 43, 53);
    const bool ok = applied.style().isSimpleFill() &&
                    !applied.style().hasPathEffect() &&
                    rect_nearly_equal(applied.bounds(), expected);
    return make_result("rejecting_path_effect_fallback",
                       ok,
                       ok ? rect_to_string(applied.bounds())
                          : "expected original stroked bounds " +
                                    rect_to_string(expected) + ", got " +
                                    rect_to_string(applied.bounds()));
}

static TestResult test_dash_line_simplify_drop_dash() {
    static constexpr SkScalar kIntervals[] = {5.0f, 0.0f};
    const GrStyledShape shape(
            SkPath::Line({0, 10}, {20, 10}),
            make_butt_stroke_paint(4.0f, SkDashPathEffect::Make(kIntervals, 0.0f)));
    const SkRect expected = SkRect::MakeLTRB(0, 8, 20, 12);
    const bool ok = shape.style().isSimpleFill() &&
                    !shape.style().hasPathEffect() &&
                    rect_nearly_equal(shape.bounds(), expected);
    return make_result("dash_line_simplify_drop_dash",
                       ok,
                       ok ? rect_to_string(shape.bounds())
                          : "expected dashed line to simplify to fill bounds " +
                                    rect_to_string(expected) + ", got " +
                                    rect_to_string(shape.bounds()));
}

static TestResult test_tessellation_path_renderer_rejects_path_effect() {
    GrCaps caps;
    GrRenderTargetProxy proxy(128, 128, 4);
    GrSurfaceDrawContext sdc(&proxy);
    skgpu::ganesh::TessellationPathRenderer renderer;

    const SkPath path = SkPath::Rect(SkRect::MakeLTRB(10, 20, 40, 50));
    const GrStyledShape shape(path, make_fill_paint(sk_sp<SkPathEffect>(new TranslatePathEffect(3, 4))));
    const SkMatrix viewMatrix = SkMatrix::I();
    const SkIRect clipBounds = SkIRect::MakeWH(128, 128);

    PathRenderer::CanDrawPathArgs args;
    args.fShape = &shape;
    args.fViewMatrix = &viewMatrix;
    args.fClipConservativeBounds = &clipBounds;
    args.fAAType = GrAAType::kMSAA;
    args.fHasUserStencilSettings = false;
    args.fCaps = &caps;
    args.fProxy = &proxy;
    args.fSurfaceProps = &sdc.surfaceProps();

    const bool ok = renderer.canDrawPath(args) == PathRenderer::CanDrawPath::kNo;
    return make_result("tessellation_path_renderer_rejects_path_effect",
                       ok,
                       ok ? "renderer rejected path-effect shape"
                          : "renderer unexpectedly accepted generic path effect");
}

static std::string render_summary(const std::vector<TestResult>& results) {
    size_t passCount = 0;
    for (const TestResult& result : results) {
        if (result.passed) {
            ++passCount;
        }
    }

    std::ostringstream oss;
    oss << "# Phase 3 Regression Summary\n\n";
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
    results.push_back(test_paint_to_grstyle_path_effect());
    results.push_back(test_styled_bounds_with_path_effect());
    results.push_back(test_dash_metadata_from_paint());
    results.push_back(test_dash_fill_ignored());
    results.push_back(test_apply_path_effect_only());
    results.push_back(test_short_path_key_uses_path_data());
    results.push_back(test_volatile_path_has_no_unstyled_key());
    results.push_back(test_dash_apply_path_effect_to_line());
    results.push_back(test_dash_apply_path_effect_to_cubic());
    results.push_back(test_apply_path_effect_and_stroke());
    results.push_back(test_inherited_key_chain_matches_full_apply());
    results.push_back(test_path_effect_preserves_original_genid_and_listener_chain());
    results.push_back(test_rejecting_path_effect_fallback());
    results.push_back(test_dash_line_simplify_drop_dash());
    results.push_back(test_tessellation_path_renderer_rejects_path_effect());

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
