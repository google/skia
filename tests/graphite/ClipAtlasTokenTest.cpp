/*
 * Copyright 2026 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkAlphaType.h"
#include "include/core/SkBitmap.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkColorType.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPath.h"
#include "include/core/SkPathBuilder.h"
#include "include/core/SkPicture.h"
#include "include/core/SkPictureRecorder.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkSamplingOptions.h"
#include "include/core/SkShader.h"
#include "include/core/SkSurface.h"
#include "include/core/SkTileMode.h"
#include "include/gpu/graphite/Context.h"
#include "include/gpu/graphite/ContextOptions.h"
#include "include/gpu/graphite/GraphiteTypes.h"
#include "include/gpu/graphite/Recorder.h"
#include "include/gpu/graphite/Recording.h"
#include "include/gpu/graphite/Surface.h"
#include "src/gpu/Token.h"
#include "src/gpu/graphite/ContextOptionsPriv.h"
#include "src/gpu/graphite/RecorderPriv.h"
#include "src/gpu/graphite/RendererProvider.h"
#include "src/gpu/graphite/draw/DrawListBase.h"
#include "tests/CtsEnforcement.h"
#include "tests/Test.h"

#include <memory>

using namespace skgpu::graphite;

namespace {

// PathKeyClipAtlas uses 2048x2048 pages split into four 1024x1024 plots. A 600x600 clip mask
// (+ 2px padding = 602x602) occupies an entire plot because two cannot fit along either axis.
constexpr int kSurfaceSize = 600;
constexpr int kPlotsPerPage = 4;

// (kProbeLeftX, kProbeY) is inside the primary clip mask and outside the competing mask;
// (kProbeRightX, kProbeY) is inside both masks.
constexpr int kProbeLeftX = 100;
constexpr int kProbeRightX = 450;
constexpr int kProbeY = 300;

void set_raster_clip_atlas_options(ContextOptions* options) {
    options->fInternalMultisampleCount = SampleCount::k1;
    options->fOptionsPriv->fPathRendererStrategy = PathRendererStrategy::kRasterAtlas;
    options->fAllowMultipleAtlasTextures = false;
    options->fRequireOrderedRecordings = true;
}

SkPath make_primary_clip(int variant) {
    const float notch = 12.f + variant * 4.f;
    return SkPathBuilder()
            .moveTo(0.f, 0.f)
            .lineTo(kSurfaceSize, 0.f)
            .lineTo(kSurfaceSize, kSurfaceSize - notch)
            .lineTo(kSurfaceSize - notch, kSurfaceSize - notch)
            .lineTo(kSurfaceSize - notch, kSurfaceSize)
            .lineTo(0.f, kSurfaceSize)
            .close()
            .detach();
}

SkPath make_competing_clip(int variant) {
    const float barHeight = 20.f + variant * 4.f;
    return SkPathBuilder()
            .moveTo(0.f, 0.f)
            .lineTo(kSurfaceSize, 0.f)
            .lineTo(kSurfaceSize, kSurfaceSize)
            .lineTo(350.f, kSurfaceSize)
            .lineTo(350.f, barHeight)
            .lineTo(0.f, barHeight)
            .close()
            .detach();
}

// Concave shape strictly inside the clip bounds so ClipStack does not replace it with a flood-fill
// rect and Device::chooseRenderer() selects the raster PathAtlas.
SkPath make_drawn_concave_path() {
    return SkPathBuilder()
            .moveTo(10.f, 10.f)
            .lineTo(590.f, 10.f)
            .lineTo(590.f, 590.f)
            .lineTo(50.f, 590.f)
            .lineTo(50.f, 550.f)
            .lineTo(10.f, 550.f)
            .close()
            .detach();
}

void prime_clip_atlas(skiatest::Reporter* reporter,
                      Context* context,
                      Recorder* recorder,
                      SkSurface* surface) {
    SkCanvas* canvas = surface->getCanvas();
    SkPaint blackPaint;
    blackPaint.setColor(SK_ColorBLACK);
    for (int i = 0; i < kPlotsPerPage; ++i) {
        canvas->save();
        canvas->clipPath(make_primary_clip(i), /*doAntiAlias=*/true);
        canvas->drawRect(SkRect::MakeXYWH(10, 10, 8, 8), blackPaint);
        canvas->restore();
    }

    std::unique_ptr<Recording> recording = recorder->snap();
    REPORTER_ASSERT(reporter, recording != nullptr);
    InsertRecordingInfo insertInfo;
    insertInfo.fRecording = recording.get();
    REPORTER_ASSERT(reporter, context->insertRecording(insertInfo) == InsertStatus::kSuccess);
    REPORTER_ASSERT(reporter, context->submit());
}

void append_draw_list_filler(SkCanvas* canvas, SkColor color) {
    SkPaint fillerPaint;
    fillerPaint.setColor(color);
    const SkRect tinyRect = SkRect::MakeXYWH(0, 0, 2, 2);
    for (int i = 0; i < DrawListBase::kMaxRenderSteps; ++i) {
        canvas->drawRect(tinyRect, fillerPaint);
    }
}

void fill_draw_list_to_limit(skiatest::Reporter* reporter, Recorder* recorder, SkCanvas* canvas) {
    const skgpu::Token tokenBefore = recorder->priv().tokenTracker()->nextFlushToken();
    append_draw_list_filler(canvas, SK_ColorBLACK);
    const skgpu::Token tokenAfter = recorder->priv().tokenTracker()->nextFlushToken();
    REPORTER_ASSERT(reporter, tokenAfter == tokenBefore);
}

sk_sp<SkShader> make_clip_evicting_picture_shader(bool triggerFlush = false) {
    SkPictureRecorder picRecorder;
    SkCanvas* picCanvas = picRecorder.beginRecording(SkRect::MakeWH(kSurfaceSize, kSurfaceSize));
    picCanvas->clear(SK_ColorGREEN);

    SkPaint greenPaint;
    greenPaint.setColor(SK_ColorGREEN);
    if (triggerFlush) {
        append_draw_list_filler(picCanvas, SK_ColorGREEN);
        picCanvas->drawPath(make_drawn_concave_path(), greenPaint);
    }
    for (int i = 0; i < kPlotsPerPage; ++i) {
        picCanvas->save();
        picCanvas->clipPath(make_competing_clip(i), /*doAntiAlias=*/true);
        picCanvas->drawRect(SkRect::MakeLTRB(10, 10, 590, 590), greenPaint);
        picCanvas->restore();
    }

    sk_sp<SkPicture> pic = picRecorder.finishRecordingAsPicture();
    return pic->makeShader(SkTileMode::kClamp, SkTileMode::kClamp, SkFilterMode::kNearest);
}

void assert_primary_clip_pixels(skiatest::Reporter* reporter,
                                SkSurface* surface,
                                const SkImageInfo& info) {
    SkBitmap bitmap;
    bitmap.allocPixels(info);
    REPORTER_ASSERT(reporter, surface->readPixels(bitmap, 0, 0));

    const SkColor leftPx = bitmap.getColor(kProbeLeftX, kProbeY);
    const SkColor rightPx = bitmap.getColor(kProbeRightX, kProbeY);
    REPORTER_ASSERT(reporter, rightPx == SK_ColorGREEN, "rightPx=0x%08X", rightPx);
    REPORTER_ASSERT(reporter, leftPx == SK_ColorGREEN, "leftPx=0x%08X", leftPx);
}

void run_needs_flush_before_draw(skiatest::Reporter* reporter, Context* context, bool primeAtlas) {
    skiatest::ReporterContext subtest(reporter, primeAtlas ? "cache_hit" : "fresh_insert");
    auto recorder = context->makeRecorder();
    REPORTER_ASSERT(reporter, recorder);

    const SkImageInfo info = SkImageInfo::Make(
            kSurfaceSize, kSurfaceSize, kRGBA_8888_SkColorType, kPremul_SkAlphaType);
    sk_sp<SkSurface> surfaceA = SkSurfaces::RenderTarget(recorder.get(), info);
    sk_sp<SkSurface> surfaceB = SkSurfaces::RenderTarget(recorder.get(), info);
    REPORTER_ASSERT(reporter, surfaceA && surfaceB);

    if (primeAtlas) {
        prime_clip_atlas(reporter, context, recorder.get(), surfaceA.get());
    }

    SkCanvas* canvasA = surfaceA->getCanvas();
    canvasA->clear(SK_ColorBLACK);
    fill_draw_list_to_limit(reporter, recorder.get(), canvasA);

    const skgpu::Token tokenBefore = recorder->priv().tokenTracker()->nextFlushToken();
    canvasA->save();
    canvasA->clipPath(make_primary_clip(0), /*doAntiAlias=*/true);
    SkPaint greenPaint;
    greenPaint.setColor(SK_ColorGREEN);
    canvasA->drawPath(make_drawn_concave_path(), greenPaint);
    canvasA->restore();
    const skgpu::Token tokenAfter = recorder->priv().tokenTracker()->nextFlushToken();
    REPORTER_ASSERT(reporter, tokenAfter > tokenBefore);

    // Move the other three plots ahead in LRU order so clip 0's plot sits at the tail.
    SkPaint cornerPaint;
    cornerPaint.setColor(SK_ColorBLACK);
    for (int i = 1; i < kPlotsPerPage; ++i) {
        canvasA->save();
        canvasA->clipPath(make_primary_clip(i), /*doAntiAlias=*/true);
        canvasA->drawRect(SkRect::MakeXYWH(570, 10, 4, 4), cornerPaint);
        canvasA->restore();
    }

    // Rasterize a new clip on a sibling surface sharing the Recorder while surfaceA's draw is
    // still pending.
    SkCanvas* canvasB = surfaceB->getCanvas();
    canvasB->clear(SK_ColorBLACK);
    canvasB->save();
    canvasB->clipPath(make_competing_clip(0), /*doAntiAlias=*/true);
    SkPaint redPaint;
    redPaint.setColor(SK_ColorRED);
    canvasB->drawRect(SkRect::MakeLTRB(10, 10, 590, 590), redPaint);
    canvasB->restore();

    assert_primary_clip_pixels(reporter, surfaceA.get(), info);
}

}  // anonymous namespace

// Verify that a clip-atlas plot remains protected from eviction by another surface sharing the
// Recorder when Device::drawGeometry() flushes tracked devices before recording the draw, on both
// cache-hit and fresh-insert paths.
DEF_CONDITIONAL_GRAPHITE_TEST_FOR_CONTEXTS(ClipAtlasStaleToken_NeedsFlushBeforeDraw,
                                           skgpu::IsRenderingContext,
                                           reporter,
                                           context,
                                           testContext,
                                           /*anonymous options*/,
                                           set_raster_clip_atlas_options,
                                           /*condition=*/true,
                                           CtsEnforcement::kNextRelease) {
    if (context->supportsProtectedContent()) {
        return;
    }

    run_needs_flush_before_draw(reporter, context, /*primeAtlas=*/true);
    run_needs_flush_before_draw(reporter, context, /*primeAtlas=*/false);
}

// Verify that a clip-atlas plot cannot be evicted mid-shading.toKey() when an SkPictureShader
// populates the shared clip atlas after a pre-draw flush advances nextFlushToken().
DEF_CONDITIONAL_GRAPHITE_TEST_FOR_CONTEXTS(ClipAtlasStaleToken_PictureShaderEvictionInToKey,
                                           skgpu::IsRenderingContext,
                                           reporter,
                                           context,
                                           testContext,
                                           /*anonymous options*/,
                                           set_raster_clip_atlas_options,
                                           /*condition=*/true,
                                           CtsEnforcement::kNextRelease) {
    if (context->supportsProtectedContent()) {
        return;
    }

    auto recorder = context->makeRecorder();
    REPORTER_ASSERT(reporter, recorder);

    const SkImageInfo info = SkImageInfo::Make(
            kSurfaceSize, kSurfaceSize, kRGBA_8888_SkColorType, kPremul_SkAlphaType);
    sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(recorder.get(), info);
    REPORTER_ASSERT(reporter, surface);

    prime_clip_atlas(reporter, context, recorder.get(), surface.get());

    SkCanvas* canvas = surface->getCanvas();
    canvas->clear(SK_ColorBLACK);
    fill_draw_list_to_limit(reporter, recorder.get(), canvas);

    const skgpu::Token tokenBefore = recorder->priv().tokenTracker()->nextFlushToken();
    canvas->save();
    canvas->clipPath(make_primary_clip(0), /*doAntiAlias=*/true);
    SkPaint picturePaint;
    picturePaint.setShader(make_clip_evicting_picture_shader());
    canvas->drawPath(make_drawn_concave_path(), picturePaint);
    canvas->restore();
    const skgpu::Token tokenAfter = recorder->priv().tokenTracker()->nextFlushToken();
    REPORTER_ASSERT(reporter, tokenAfter > tokenBefore);

    assert_primary_clip_pixels(reporter, surface.get(), info);
}

// Verify that a clip-atlas plot stays pinned when the outer draw does not pre-flush
// (pathAtlas == nullptr) and the SkPictureShader itself triggers flushTrackedDevices() and fills
// the shared clip atlas during shading.toKey().
DEF_CONDITIONAL_GRAPHITE_TEST_FOR_CONTEXTS(ClipAtlasStaleToken_PictureShaderFlushInToKey,
                                           skgpu::IsRenderingContext,
                                           reporter,
                                           context,
                                           testContext,
                                           /*anonymous options*/,
                                           set_raster_clip_atlas_options,
                                           /*condition=*/true,
                                           CtsEnforcement::kNextRelease) {
    if (context->supportsProtectedContent()) {
        return;
    }

    auto recorder = context->makeRecorder();
    REPORTER_ASSERT(reporter, recorder);

    const SkImageInfo info = SkImageInfo::Make(
            kSurfaceSize, kSurfaceSize, kRGBA_8888_SkColorType, kPremul_SkAlphaType);
    sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(recorder.get(), info);
    REPORTER_ASSERT(reporter, surface);

    prime_clip_atlas(reporter, context, recorder.get(), surface.get());

    SkCanvas* canvas = surface->getCanvas();
    canvas->clear(SK_ColorBLACK);

    const skgpu::Token tokenBefore = recorder->priv().tokenTracker()->nextFlushToken();
    canvas->save();
    canvas->clipPath(make_primary_clip(0), /*doAntiAlias=*/true);
    SkPaint picturePaint;
    picturePaint.setShader(make_clip_evicting_picture_shader(/*triggerFlush=*/true));
    canvas->drawRect(SkRect::MakeLTRB(10, 10, 590, 590), picturePaint);
    canvas->restore();
    const skgpu::Token tokenAfter = recorder->priv().tokenTracker()->nextFlushToken();
    REPORTER_ASSERT(reporter, tokenAfter > tokenBefore);

    assert_primary_clip_pixels(reporter, surface.get(), info);
}
