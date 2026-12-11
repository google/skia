/*
 * Copyright 2022 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "tests/Test.h"

#include "include/core/SkBitmap.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkFont.h"
#include "include/core/SkFontTypes.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPathBuilder.h"
#include "include/core/SkPixmap.h"
#include "include/core/SkVertices.h"
#include "include/effects/SkGradient.h"
#include "include/gpu/graphite/Context.h"
#include "include/gpu/graphite/ContextOptions.h"
#include "include/gpu/graphite/GraphiteTypes.h"
#include "include/gpu/graphite/Recorder.h"
#include "include/gpu/graphite/Recording.h"
#include "include/gpu/graphite/Surface.h"

#include "src/gpu/graphite/RecorderPriv.h"
#include "src/gpu/graphite/Renderer.h"
#include "src/gpu/graphite/draw/DrawListBase.h"
#include "tests/ComparePixels.h"
#include "tools/fonts/FontToolUtils.h"

#include <functional>
#include <optional>

namespace skgpu::graphite {

// Tests that vertex transparency will affect draw order.
DEF_GRAPHITE_TEST_FOR_ALL_CONTEXTS(DeviceTestVertexTransparency, reporter, context,
                                   CtsEnforcement::kApiLevel_202404) {
    // Set up transparent vertices, in a 5px wide by 10px tall rectangle.
    static constexpr int kVertexCount = 5;
    SkPoint positions[kVertexCount];
    positions[0].set(2.5, 5);
    positions[1].set(0, 0);
    positions[2].set(5, 0);
    positions[3].set(5, 10);
    positions[4].set(0, 10);

    static constexpr int kIndexCount = 6;
    static constexpr uint16_t kIndices[kIndexCount] = {0, 1, 2, 3, 4, 1};

    SkColor colors[kVertexCount];
    for (size_t i = 0; i < kVertexCount; ++i) {
        colors[i] = 0x7F00FF00;
    }

    auto v = SkVertices::MakeCopy(SkVertices::kTriangleFan_VertexMode,
                                  kVertexCount,
                                  positions,
                                  nullptr,
                                  colors,
                                  kIndexCount,
                                  kIndices);

    // Draw vertices at x = 0.
    std::unique_ptr<Recorder> recorder = context->makeRecorder();
    SkImageInfo ii = SkImageInfo::Make(SkISize::Make(10, 10),
                                       SkColorType::kRGBA_8888_SkColorType,
                                       SkAlphaType::kPremul_SkAlphaType);
    sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(recorder.get(), ii);
    SkCanvas* canvas = surface->getCanvas();
    canvas->drawVertices(v, SkBlendMode::kDst, SkPaint());

    // Draw a square that will overlap both vertex draws.
    SkPaint redPaint;
    redPaint.setColor(SK_ColorRED);
    canvas->drawRect(SkRect::MakeXYWH(0, 0, 10, 10), redPaint);

    // Draw vertices at x = 5.
    canvas->translate(5, 0);
    canvas->drawVertices(v, SkBlendMode::kDst, SkPaint());

    // Read pixels.
    SkBitmap bitmap;
    SkPixmap pixmap;
    bitmap.allocPixels(ii);
    SkAssertResult(bitmap.peekPixels(&pixmap));
    if (!surface->readPixels(pixmap, 0, 0)) {
        ERRORF(reporter, "readPixels failed");
        return;
    }

    // Check that draws weren't reordered to put vertex draws together.
    // The second vertex draw should have been 50% green on top of red.
    SkColor color = pixmap.getColor(9, 5);
    SkColor expected = 0xFF807F00;
    REPORTER_ASSERT(
            reporter, color == expected, "Wrong color, expected %08x, found %08x", expected, color);
}

// Tests that large clip stacks flush appropriately when handleable and safely skip draws when a
// single draw's effective clip elements exceed DrawListBase::kMaxRenderSteps.
DEF_GRAPHITE_TEST_FOR_ALL_CONTEXTS(DeviceTestClipRenderStepLimits,
                                   reporter,
                                   context,
                                   CtsEnforcement::kNextRelease) {
    std::unique_ptr<Recorder> recorder = context->makeRecorder();
    SkImageInfo ii = SkImageInfo::Make(SkISize::Make(64, 64),
                                       SkColorType::kRGBA_8888_SkColorType,
                                       SkAlphaType::kPremul_SkAlphaType);
    sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(recorder.get(), ii);
    SkCanvas* canvas = surface->getCanvas();

    SkPaint paint;
    paint.setColor(SK_ColorGREEN);

    auto makeClipTriangle = [](int index) {
        float shift = index * 0.01f;
        SkPathBuilder builder;
        builder.moveTo(shift, 0.f);
        builder.lineTo(64.f, 8.f + shift * 0.5f);
        builder.lineTo(8.f, 64.f - shift);
        builder.close();
        return builder.detach();
    };

    // 1. Handleable case: accumulate clips and draws that fit within a single pass individually
    //    but require flushing across multiple batches when total render steps approach
    //    DrawListBase::kMaxRenderSteps, while also issuing multiple draws under the same clip stack
    //    to exercise already-drawn clip tracking (`undrawnClipElements < clipElements.size()`).
    for (int batch = 0; batch < 10; ++batch) {
        canvas->save();
        for (int subBatch = 0; subBatch < 2; ++subBatch) {
            for (int i = 0; i < 150; ++i) {
                canvas->clipPath(makeClipTriangle(batch * 1000 + subBatch * 150 + i),
                                 SkClipOp::kIntersect,
                                 /*doAntiAlias=*/false);
            }
            canvas->drawRect(SkRect::MakeWH(64, 64), paint);
            canvas->drawRect(SkRect::MakeWH(64, 64), paint);
        }
        canvas->restore();
    }

    // 2. Pathological case: a single draw with more effective clip elements than can fit in one
    //    DrawList even after flushing. This should be skipped without asserting or overflowing.
    constexpr int kPathologicalClipCount =
            DrawListBase::kMaxRenderSteps / Renderer::kMaxRenderSteps + 10;
    canvas->save();
    for (int i = 0; i < kPathologicalClipCount; ++i) {
        canvas->clipPath(makeClipTriangle(20000 + i), SkClipOp::kIntersect, /*doAntiAlias=*/false);
    }
    canvas->drawRect(SkRect::MakeWH(64, 64), paint);
    canvas->restore();

    // 3. Subsequent normal draw after restoring the pathological clip stack should still succeed.
    canvas->drawRect(SkRect::MakeWH(64, 64), paint);

    std::unique_ptr<Recording> recording = recorder->snap();
    REPORTER_ASSERT(reporter, recording != nullptr);
}

// Tests that promoting a full-device flood fill to clear() or discard() resets Device draw-ordering
// state so 16-bit CompressedPaintersOrder and PaintersDepth sequences do not saturate or wrap
// across clear-delimited batches.
DEF_GRAPHITE_TEST_FOR_ALL_CONTEXTS(DeviceTestClearResetsOrderingState,
                                   reporter,
                                   context,
                                   CtsEnforcement::kNextRelease) {
    if (context->supportsProtectedContent()) {
        return;
    }

    std::unique_ptr<Recorder> recorder = context->makeRecorder();
    SkImageInfo ii = SkImageInfo::Make(SkISize::Make(64, 64),
                                       SkColorType::kRGBA_8888_SkColorType,
                                       SkAlphaType::kPremul_SkAlphaType);
    sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(recorder.get(), ii);
    SkCanvas* canvas = surface->getCanvas();

    // 1. Accumulate > 65535 overlapping translucent draws across clear-delimited batches smaller
    //    than DrawListBase::kMaxRenderSteps so no automatic flush is triggered. Without resetting
    //    ordering state on clear(), CompressedPaintersOrder saturates at 0xFFFF.
    SkPaint translucentRed;
    translucentRed.setColor(0x80FF0000);
    for (int batch = 0; batch < 66; ++batch) {
        for (int i = 0; i < 1000; ++i) {
            canvas->drawRect(SkRect::MakeWH(64, 64), translucentRed);
        }
        canvas->clear(SK_ColorBLACK);
    }

    // Issue an opaque shader flood-fill, which promotes to fDC->discard() + a fullscreen draw.
    constexpr SkPoint kPts[] = {{0.f, 0.f}, {64.f, 64.f}};
    constexpr SkColor4f kGreenStops[] = {{0.f, 1.f, 0.f, 1.f}, {0.f, 0.95f, 0.f, 1.f}};
    SkPaint gradientPaint;
    gradientPaint.setShader(
            SkShaders::LinearGradient(kPts, {{kGreenStops, {}, SkTileMode::kClamp}, {}}));
    canvas->drawPaint(gradientPaint);

    // Follow with a translucent concave path using kStrokeAndFill_Style so stencil-then-cover is
    // chosen. If CompressedPaintersOrder saturated at 0xFFFF, next() wraps to 0 and this path sorts
    // ahead of the flood-fill and occludes it in the depth buffer.
    SkPath concavePath = SkPathBuilder()
                                 .moveTo(4.f, 4.f)
                                 .lineTo(60.f, 4.f)
                                 .lineTo(60.f, 60.f)
                                 .lineTo(32.f, 50.f)
                                 .lineTo(4.f, 60.f)
                                 .close()
                                 .detach();
    SkPaint pathPaint;
    pathPaint.setColor(0x80FF0000);
    pathPaint.setStyle(SkPaint::kStrokeAndFill_Style);
    pathPaint.setStrokeWidth(1.f);
    canvas->drawPath(concavePath, pathPaint);

    SkBitmap bitmap;
    SkPixmap pixmap;
    bitmap.allocPixels(ii);
    SkAssertResult(bitmap.peekPixels(&pixmap));
    if (!surface->readPixels(pixmap, 0, 0)) {
        ERRORF(reporter, "readPixels failed");
        return;
    }

    // 50% red blended over ~100% green should be opaque with both red and green ~120..135.
    SkColor center = pixmap.getColor(32, 32);
    REPORTER_ASSERT(reporter,
                    SkColorGetA(center) == 0xFF &&
                    SkColorGetR(center) >= 115 && SkColorGetR(center) <= 140 &&
                    SkColorGetG(center) >= 110 && SkColorGetG(center) <= 140 &&
                    SkColorGetB(center) == 0,
                    "Expected 50%% red over opaque green at (32, 32), found %08x",
                    center);

    // 2. Also verify PaintersDepth does not wrap across clears (e.g. even when DrawListLayer is
    //    enabled): advance 65534 depths across clears, then draw opaque blue followed by opaque
    //    green in the same pass. Without resetting fCurrentDepth on clear(), blue gets depth 0xFFFF
    //    (depthAsFloat 0.0f) and green wraps to 0 (depthAsFloat 1.0f), so green fails the depth
    //    test against the earlier blue draw.
    SkPaint opaqueBlue;
    opaqueBlue.setColor(SK_ColorBLUE);
    SkPaint opaqueGreen;
    opaqueGreen.setColor(SK_ColorGREEN);
    for (int batch = 0; batch < 65; ++batch) {
        for (int i = 0; i < 1008; ++i) {
            canvas->drawRect(SkRect::MakeXYWH(8, 8, 32, 32), opaqueGreen);
        }
        canvas->clear(SK_ColorRED);
    }
    for (int i = 0; i < 14; ++i) {
        canvas->drawRect(SkRect::MakeXYWH(8, 8, 32, 32), opaqueGreen);
    }
    canvas->clear(SK_ColorRED);
    canvas->drawRect(SkRect::MakeXYWH(8, 8, 32, 32), opaqueBlue);
    canvas->drawRect(SkRect::MakeXYWH(8, 8, 32, 32), opaqueGreen);

    if (!surface->readPixels(pixmap, 0, 0)) {
        ERRORF(reporter, "readPixels failed");
        return;
    }
    SkColor depthTestColor = pixmap.getColor(16, 16);
    REPORTER_ASSERT(reporter,
                    depthTestColor == SK_ColorGREEN,
                    "Expected opaque green at (16, 16), found %08x",
                    depthTestColor);
}

static void test_clip_restore_after_clear(skiatest::Reporter* reporter, Context* context) {
    if (context->supportsProtectedContent()) {
        return;
    }

    std::unique_ptr<Recorder> recorder = context->makeRecorder();
    constexpr int kSize = 64;
    SkImageInfo ii = SkImageInfo::Make(SkISize::Make(kSize, kSize),
                                       SkColorType::kRGBA_8888_SkColorType,
                                       SkAlphaType::kPremul_SkAlphaType);
    sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(recorder.get(), ii);
    REPORTER_ASSERT(reporter, surface);
    if (!surface) {
        return;
    }
    SkCanvas* canvas = surface->getCanvas();

    SkPaint redPaint;
    redPaint.setColor(SK_ColorRED);
    SkPaint greenPaint;
    greenPaint.setColor(SK_ColorGREEN);

    auto drawPrefill = [&]() {
        for (int i = 0; i < 6; ++i) {
            canvas->drawRect(SkRect::MakeXYWH(2 + i * 8, 32, 6, 6), redPaint);
        }
    };

    SkPath clipPolygon = SkPathBuilder()
                                 .moveTo(0.001f, -10.f)
                                 .lineTo(kSize + 10.f, -10.f)
                                 .lineTo(kSize + 20.f, kSize / 2.f)
                                 .lineTo(kSize + 10.f, kSize + 10.f)
                                 .lineTo(0.001f, kSize + 10.f)
                                 .close()
                                 .detach();
    constexpr SkRect kInnerClipRect = SkRect::MakeXYWH(0.003f, -5.f, kSize + 10.f, kSize + 10.f);

    SkBitmap bitmap;
    SkPixmap pixmap;
    bitmap.allocPixels(ii);
    SkAssertResult(bitmap.peekPixels(&pixmap));

    // Case 1: An outer clip element records an immediate depth-only draw, is invalidated by an
    // inner clip, and a full-surface overwrite clears the draw list before both clips are restored.
    drawPrefill();
    canvas->save();
    canvas->clipPath(clipPolygon, SkClipOp::kIntersect, /*doAntiAlias=*/true);
    canvas->drawRect(SkRect::MakeXYWH(0, 0, 20, 20), redPaint);

    canvas->save();
    canvas->clipRect(kInnerClipRect, SkClipOp::kIntersect, /*doAntiAlias=*/true);
    canvas->rotate(1.f);
    canvas->drawColor(SK_ColorBLUE, SkBlendMode::kSrc);
    canvas->restore();
    canvas->restore();

    // Case 2: After a full-surface clear resets the draw list, restoring the inner clip and issuing
    // another draw under the re-validated outer clip must record a fresh clip draw.
    drawPrefill();
    canvas->save();
    canvas->clipPath(clipPolygon, SkClipOp::kIntersect, /*doAntiAlias=*/true);
    canvas->drawRect(SkRect::MakeXYWH(0, 0, 20, 20), redPaint);

    canvas->save();
    canvas->clipRect(kInnerClipRect, SkClipOp::kIntersect, /*doAntiAlias=*/true);
    canvas->rotate(1.f);
    canvas->drawColor(SK_ColorBLUE, SkBlendMode::kSrc);
    canvas->restore();

    canvas->drawRect(SkRect::MakeXYWH(0, 0, 32, 32), greenPaint);
    canvas->restore();

    if (!surface->readPixels(pixmap, 0, 0)) {
        ERRORF(reporter, "readPixels failed (clear path)");
        return;
    }
    REPORTER_ASSERT(reporter,
                    pixmap.getColor(16, 16) == SK_ColorGREEN,
                    "Expected green at (16, 16), found %08x",
                    pixmap.getColor(16, 16));
    REPORTER_ASSERT(reporter,
                    pixmap.getColor(48, 48) == SK_ColorBLUE,
                    "Expected blue at (48, 48), found %08x",
                    pixmap.getColor(48, 48));

    // Case 3: Same as Case 2, but with an opaque shaded flood fill that promotes to fDC->discard()
    // instead of fDC->clear().
    constexpr SkPoint kPts[] = {{0.f, 0.f}, {kSize, kSize}};
    constexpr SkColor4f kBlueStops[] = {{0.f, 0.f, 1.f, 1.f}, {0.f, 0.f, 0.95f, 1.f}};
    SkPaint gradientPaint;
    gradientPaint.setShader(
            SkShaders::LinearGradient(kPts, {{kBlueStops, {}, SkTileMode::kClamp}, {}}));

    drawPrefill();
    canvas->save();
    canvas->clipPath(clipPolygon, SkClipOp::kIntersect, /*doAntiAlias=*/true);
    canvas->drawRect(SkRect::MakeXYWH(0, 0, 20, 20), redPaint);

    canvas->save();
    canvas->clipRect(kInnerClipRect, SkClipOp::kIntersect, /*doAntiAlias=*/true);
    canvas->rotate(1.f);
    canvas->drawPaint(gradientPaint);
    canvas->restore();

    canvas->drawRect(SkRect::MakeXYWH(0, 0, 32, 32), greenPaint);
    canvas->restore();

    if (!surface->readPixels(pixmap, 0, 0)) {
        ERRORF(reporter, "readPixels failed (discard path)");
        return;
    }
    REPORTER_ASSERT(reporter,
                    pixmap.getColor(16, 16) == SK_ColorGREEN,
                    "Expected green at (16, 16), found %08x",
                    pixmap.getColor(16, 16));
    SkColor bg = pixmap.getColor(48, 48);
    REPORTER_ASSERT(reporter,
                    SkColorGetA(bg) == 0xFF && SkColorGetR(bg) == 0 && SkColorGetG(bg) == 0 &&
                            SkColorGetB(bg) >= 230,
                    "Expected opaque blue gradient at (48, 48), found %08x",
                    bg);

    // Case 4: Flush while the invalidated outer clip is still on the stack after clear.
    drawPrefill();
    canvas->save();
    canvas->clipPath(clipPolygon, SkClipOp::kIntersect, /*doAntiAlias=*/true);
    canvas->drawRect(SkRect::MakeXYWH(0, 0, 20, 20), redPaint);

    canvas->save();
    canvas->clipRect(kInnerClipRect, SkClipOp::kIntersect, /*doAntiAlias=*/true);
    canvas->rotate(1.f);
    canvas->drawColor(SK_ColorBLUE, SkBlendMode::kSrc);

    if (!surface->readPixels(pixmap, 0, 0)) {
        ERRORF(reporter, "readPixels failed (flush before restore)");
        return;
    }
    REPORTER_ASSERT(reporter,
                    pixmap.getColor(16, 16) == SK_ColorBLUE,
                    "Expected blue at (16, 16), found %08x",
                    pixmap.getColor(16, 16));
    canvas->restore();
    canvas->restore();
}

DEF_GRAPHITE_TEST_FOR_ALL_CONTEXTS(DeviceTestClipRestoreAfterClear,
                                   reporter,
                                   context,
                                   CtsEnforcement::kNextRelease) {
    test_clip_restore_after_clear(reporter, context);
}

static void enable_draw_list_layer(ContextOptions* options) { options->fUseDrawListLayer = true; }

DEF_CONDITIONAL_GRAPHITE_TEST_FOR_CONTEXTS(DeviceTestDrawListLayerClipRestoreAfterClear,
                                           skgpu::IsRenderingContext,
                                           reporter,
                                           context,
                                           /* testContext */,
                                           /* options */,
                                           enable_draw_list_layer,
                                           /* condition= */ true,
                                           CtsEnforcement::kNever) {
    test_clip_restore_after_clear(reporter, context);
}

// Tests that Device::onWritePixels() publishes flushed work (including Recorder-wide pending atlas
// uploads) to the Recorder's root task list instead of leaving it in an un-snapped DrawTask behind
// earlier-registered Devices' pending draws.
DEF_GRAPHITE_TEST_FOR_ALL_CONTEXTS(DeviceTestWritePixelsFlushesAtlasUploads,
                                   reporter,
                                   context,
                                   CtsEnforcement::kNextRelease) {
    RecorderOptions opts;
    opts.fRequireOrderedRecordings = true;
    std::unique_ptr<Recorder> recorder = context->makeRecorder(opts);

    const SkImageInfo ii = SkImageInfo::Make(64, 64, kRGBA_8888_SkColorType, kPremul_SkAlphaType);
    sk_sp<SkSurface> surface1 = SkSurfaces::RenderTarget(recorder.get(), ii);
    sk_sp<SkSurface> surface2 = SkSurfaces::RenderTarget(recorder.get(), ii);
    if (!surface1 || !surface2) {
        ERRORF(reporter, "Failed to create surfaces");
        return;
    }

    SkBitmap pixel;
    pixel.allocPixels(SkImageInfo::Make(4, 4, kRGBA_8888_SkColorType, kPremul_SkAlphaType));
    pixel.eraseColor(SK_ColorRED);

    SkFont font(ToolUtils::CreatePortableTypeface("serif", /*style=*/{}));
    font.setSize(24);
    SkPaint paint;
    paint.setColor(SK_ColorBLACK);

    // 1. Fresh atlas page: keep surface2 alive across snap() so its DrawTask is not flushed by
    //    ~Surface(). Without flushing to the root task list in onWritePixels(), surface2 would hold
    //    the atlas upload until after surface1's draw pass, so numRootTasks() would stay 0 and
    //    insertRecording() would fail on the uninstantiated atlas proxy.
    surface1->getCanvas()->clear(SK_ColorWHITE);
    surface1->getCanvas()->drawSimpleText("A", 1, SkTextEncoding::kUTF8, 8, 40, font, paint);
    surface2->writePixels(pixel, 0, 0);
    REPORTER_ASSERT(reporter, recorder->priv().numRootTasks() > 0);

    std::unique_ptr<Recording> rec1 = recorder->snap();
    if (!rec1 || context->insertRecording({.fRecording = rec1.get()}) != InsertStatus::kSuccess) {
        ERRORF(reporter, "Failed to snap/insert initial recording");
        return;
    }

    if (context->supportsProtectedContent()) {
        return;
    }

    // 2. Warmed atlas page: draw an uncached glyph ("W") on surface1 with an interleaved
    //    writePixels() on surface2, then compare against rendering "W" again once uploaded.
    auto drawAndReadW = [&](bool interleaveWritePixels) -> std::optional<SkBitmap> {
        surface1->getCanvas()->clear(SK_ColorWHITE);
        surface1->getCanvas()->drawSimpleText("W", 1, SkTextEncoding::kUTF8, 8, 40, font, paint);
        if (interleaveWritePixels) {
            surface2->writePixels(pixel, 0, 0);
        }
        std::unique_ptr<Recording> rec = recorder->snap();
        if (!rec || context->insertRecording({.fRecording = rec.get()}) != InsertStatus::kSuccess) {
            ERRORF(reporter, "Failed to snap/insert recording");
            return std::nullopt;
        }
        context->submit();
        SkBitmap out;
        out.allocPixels(ii);
        SkPixmap pm;
        SkAssertResult(out.peekPixels(&pm));
        if (!surface1->readPixels(pm, 0, 0)) {
            ERRORF(reporter, "readPixels failed");
            return std::nullopt;
        }
        return out;
    };

    std::optional<SkBitmap> actual = drawAndReadW(/*interleaveWritePixels=*/true);
    std::optional<SkBitmap> expected = drawAndReadW(/*interleaveWritePixels=*/false);
    if (!actual || !expected) {
        return;
    }

    SkPixmap pmActual, pmExpected;
    SkAssertResult(actual->peekPixels(&pmActual));
    SkAssertResult(expected->peekPixels(&pmExpected));
    std::function<ComparePixmapsErrorReporter> error = [&](int x, int y, const float diffs[4]) {
        ERRORF(reporter,
               "Mismatch at (%d, %d): (%f, %f, %f, %f)",
               x, y, diffs[0], diffs[1], diffs[2], diffs[3]);
    };
    constexpr float kTols[4] = {0.f, 0.f, 0.f, 0.f};
    ComparePixels(pmActual, pmExpected, kTols, error);
}

}  // namespace skgpu::graphite
