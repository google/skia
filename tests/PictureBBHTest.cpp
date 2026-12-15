/*
 * Copyright 2014 Google Inc.
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkAlphaType.h"
#include "include/core/SkBBHFactory.h"
#include "include/core/SkBitmap.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkColorType.h"
#include "include/core/SkData.h"
#include "include/core/SkDrawable.h"
#include "include/core/SkFlattenable.h"
#include "include/core/SkImageFilter.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPicture.h"
#include "include/core/SkPictureRecorder.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkScalar.h"
#include "include/effects/SkImageFilters.h"
#include "include/utils/SkNoDrawCanvas.h"
#include "src/core/SkCanvasPriv.h"
#include "src/core/SkReadBuffer.h"
#include "src/core/SkRectPriv.h"
#include "src/core/SkWriteBuffer.h"
#include "tests/Test.h"

#include <limits>

class PictureBBHTestBase {
public:
    PictureBBHTestBase(int playbackWidth, int playbackHeight,
        int recordWidth, int recordHeight) {

        fResultBitmap.allocN32Pixels(playbackWidth, playbackHeight);
        fPictureWidth = recordWidth;
        fPictureHeight = recordHeight;
    }

    virtual ~PictureBBHTestBase() { }

    virtual void doTest(SkCanvas& playbackCanvas, SkCanvas& recordingCanvas) = 0;

    void run(skiatest::Reporter* reporter) {
        // No BBH
        this->run(nullptr, reporter);

        // With an R-Tree
        SkRTreeFactory RTreeFactory;
        this->run(&RTreeFactory, reporter);
    }

private:
    void run(SkBBHFactory* factory, skiatest::Reporter* reporter) {
        SkCanvas playbackCanvas(fResultBitmap);
        playbackCanvas.clear(SK_ColorGREEN);
        SkPictureRecorder recorder;
        SkCanvas* recordCanvas = recorder.beginRecording(SkIntToScalar(fPictureWidth),
                                                         SkIntToScalar(fPictureHeight),
                                                         factory);
        this->doTest(playbackCanvas, *recordCanvas);
        sk_sp<SkPicture> picture(recorder.finishRecordingAsPicture());
        playbackCanvas.drawPicture(picture);
        REPORTER_ASSERT(reporter, SK_ColorGREEN == fResultBitmap.getColor(0, 0));
    }

    SkBitmap fResultBitmap;
    int fPictureWidth, fPictureHeight;
};

// Test to verify the playback of an empty picture
//
class DrawEmptyPictureBBHTest : public PictureBBHTestBase {
public:
    DrawEmptyPictureBBHTest()
        : PictureBBHTestBase(2, 2, 1, 1) {}
    ~DrawEmptyPictureBBHTest() override {}

    void doTest(SkCanvas&, SkCanvas&) override {}
};

// Test to verify the playback of a picture into a canvas that has
// an empty clip.
//
class EmptyClipPictureBBHTest : public PictureBBHTestBase {
public:
    EmptyClipPictureBBHTest()
        : PictureBBHTestBase(2, 2, 3, 3) {}

    void doTest(SkCanvas& playbackCanvas, SkCanvas& recordingCanvas) override {
        // intersect with out of bounds rect -> empty clip.
        playbackCanvas.clipRect(SkRect::MakeXYWH(10, 10, 1, 1));
        SkPaint paint;
        recordingCanvas.drawRect(SkRect::MakeWH(3, 3), paint);
    }

    ~EmptyClipPictureBBHTest() override {}
};

DEF_TEST(PictureBBH, reporter) {

    DrawEmptyPictureBBHTest emptyPictureTest;
    emptyPictureTest.run(reporter);

    EmptyClipPictureBBHTest emptyClipPictureTest;
    emptyClipPictureTest.run(reporter);
}

DEF_TEST(PictureNegativeSpace, r) {
    SkRTreeFactory factory;
    SkPictureRecorder recorder;

    SkRect cull = {-200,-200,+200,+200};

    {
        sk_sp<SkBBoxHierarchy> bbh = factory();
        auto canvas = recorder.beginRecording(cull, bbh);
            canvas->save();
            canvas->clipRect(cull);
            canvas->drawRect({-20,-20,-10,-10}, SkPaint{});
            canvas->drawRect({-20,-20,-10,-10}, SkPaint{});
            canvas->restore();
        auto pic = recorder.finishRecordingAsPicture();
        REPORTER_ASSERT(r, pic->approximateOpCount() == 5);
        REPORTER_ASSERT(r, pic->cullRect() == (SkRect{-20,-20,-10,-10}));
    }

    {
        auto canvas = recorder.beginRecording(cull, &factory);
            canvas->clipRect(cull);
            canvas->drawRect({-20,-20,-10,-10}, SkPaint{});
            canvas->drawRect({-20,-20,-10,-10}, SkPaint{});
        auto pic = recorder.finishRecordingAsPicture();
        REPORTER_ASSERT(r, pic->approximateOpCount() == 3);
        REPORTER_ASSERT(r, pic->cullRect() == (SkRect{-20,-20,-10,-10}));
    }
}

DEF_TEST(PictureUnbounded_ClipPrecision, r) {
    SkRTreeFactory bbhFactory;
    SkPictureRecorder recorder;

    SkCanvas* canvas = recorder.beginRecording(&bbhFactory);
    REPORTER_ASSERT(r, !canvas->isClipEmpty());
    REPORTER_ASSERT(r, canvas->isClipRect());
    REPORTER_ASSERT(r, canvas->getDeviceClipBounds() == SkRectPriv::MakeILarge());
    REPORTER_ASSERT(r, canvas->getLocalClipBounds() == SkRectPriv::MakeLargeS32());
    REPORTER_ASSERT(r, !canvas->quickReject(SkRect::MakeLTRB(12, 12, 18, 18)));
    REPORTER_ASSERT(r, !canvas->quickReject(SkRect::MakeLTRB(-1e9f, -1e9f, 1e9f, 1e9f)));

    // Difference clip on an unbounded device remains unbounded and non-rect.
    canvas->save();
    canvas->clipRect(SkRect::MakeLTRB(10, 10, 20, 20), SkClipOp::kDifference);
    REPORTER_ASSERT(r, !canvas->isClipEmpty());
    REPORTER_ASSERT(r, !canvas->isClipRect());
    REPORTER_ASSERT(r, canvas->getDeviceClipBounds() == SkRectPriv::MakeILarge());
    canvas->restore();

    // Intersecting a small rect preserves full float32 precision near the origin.
    canvas->save();
    canvas->clipRect(SkRect::MakeLTRB(10, 10, 20, 20));
    REPORTER_ASSERT(r, canvas->getDeviceClipBounds() == SkIRect::MakeLTRB(10, 10, 20, 20));
    REPORTER_ASSERT(r, !canvas->quickReject(SkRect::MakeLTRB(12, 12, 18, 18)));
    // ResetClip restores the clip back to unbounded.
    SkCanvasPriv::ResetClip(canvas);
    REPORTER_ASSERT(r, !canvas->isClipEmpty());
    REPORTER_ASSERT(r, canvas->isClipRect());
    REPORTER_ASSERT(r, canvas->getDeviceClipBounds() == SkRectPriv::MakeILarge());
    canvas->restore();

    // Unbounded saveLayer on an unbounded canvas remains unbounded with full clip precision.
    canvas->saveLayer(nullptr, nullptr);
    REPORTER_ASSERT(r, !canvas->isClipEmpty());
    REPORTER_ASSERT(r, canvas->getDeviceClipBounds() == SkRectPriv::MakeILarge());
    canvas->clipRect(SkRect::MakeLTRB(10, 10, 20, 20));
    REPORTER_ASSERT(r, canvas->getDeviceClipBounds() == SkIRect::MakeLTRB(10, 10, 20, 20));
    canvas->restore();

    // Bounded saveLayer on an unbounded canvas stays bounded to the requested layer rect.
    const SkRect layerBounds = SkRect::MakeLTRB(5, 6, 50, 60);
    canvas->saveLayer(&layerBounds, nullptr);
    REPORTER_ASSERT(r, canvas->getDeviceClipBounds() == SkIRect::MakeLTRB(5, 6, 50, 60));
    canvas->clipRect(SkRect::MakeLTRB(10, 10, 20, 20));
    REPORTER_ASSERT(r, canvas->getDeviceClipBounds() == SkIRect::MakeLTRB(10, 10, 20, 20));
    canvas->restore();

    // Huge saveLayer bounds whose int32 span overflows stay unbounded instead of aborting.
    const SkRect hugeLayerBounds = SkRectPriv::MakeLargest();
    canvas->saveLayer(&hugeLayerBounds, nullptr);
    REPORTER_ASSERT(r, !canvas->isClipEmpty());
    REPORTER_ASSERT(r, canvas->getDeviceClipBounds() == SkRectPriv::MakeILarge());
    canvas->clipRect(SkRect::MakeLTRB(10, 10, 20, 20));
    REPORTER_ASSERT(r, canvas->getDeviceClipBounds() == SkIRect::MakeLTRB(10, 10, 20, 20));
    canvas->restore();

    // Filtered saveLayer on an unbounded canvas remains unbounded with full clip precision.
    SkPaint blurPaint;
    blurPaint.setImageFilter(SkImageFilters::Blur(4.f, 4.f, nullptr));
    canvas->saveLayer(nullptr, &blurPaint);
    REPORTER_ASSERT(r, !canvas->isClipEmpty());
    canvas->clipRect(SkRect::MakeLTRB(10, 10, 20, 20));
    REPORTER_ASSERT(r, canvas->getDeviceClipBounds() == SkIRect::MakeLTRB(10, 10, 20, 20));
    canvas->restore();

    // Non-invertible CTM still returns empty local clip bounds on an unbounded canvas.
    canvas->save();
    canvas->scale(0.f, 0.f);
    REPORTER_ASSERT(r, canvas->getLocalClipBounds().isEmpty());
    canvas->restore();

    // Empty, NaN, out-of-range, and giant/saturated clips behave safely without int32 overflow.
    canvas->save();
    canvas->clipRect(SkRect::MakeEmpty());
    REPORTER_ASSERT(r, canvas->isClipEmpty());
    canvas->restore();

    // Non-finite clip rects are ignored by SkCanvas::clipRect (clip remains unbounded).
    canvas->save();
    constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
    canvas->clipRect(SkRect::MakeLTRB(kNaN, 0.f, 10.f, 10.f));
    REPORTER_ASSERT(r, !canvas->isClipEmpty());
    REPORTER_ASSERT(r, canvas->getDeviceClipBounds() == SkRectPriv::MakeILarge());
    canvas->restore();

    canvas->save();
    canvas->clipRect(SkRect::MakeLTRB(1.5e9f, 0.f, 3e9f, 100.f));
    REPORTER_ASSERT(r, canvas->isClipEmpty());
    canvas->restore();

    canvas->save();
    canvas->clipRect(SkRect::MakeLTRB(-1e10f, -1e10f, 1e10f, 1e10f));
    REPORTER_ASSERT(r, !canvas->isClipEmpty());
    canvas->clipRect(SkRect::MakeLTRB(10, 10, 20, 20));
    REPORTER_ASSERT(r, canvas->getDeviceClipBounds() == SkIRect::MakeLTRB(10, 10, 20, 20));
    canvas->restore();

    // One-sided saturated/infinite mapped clips clamp to safe bounds so filtered saveLayers
    // do not abort.
    canvas->save();
    canvas->clipRect(SkRect::MakeLTRB(0.f, 0.f, 3e9f, 100.f));
    REPORTER_ASSERT(r, !canvas->isClipEmpty());
    REPORTER_ASSERT(r, !canvas->getLocalClipBounds().isEmpty());
    canvas->saveLayer(nullptr, &blurPaint);
    REPORTER_ASSERT(r, !canvas->isClipEmpty());
    canvas->restore();
    canvas->restore();

    canvas->save();
    canvas->scale(1e30f, 1.f);
    canvas->clipRect(SkRect::MakeLTRB(0.f, 0.f, 1e10f, 100.f));
    REPORTER_ASSERT(r, !canvas->isClipEmpty());
    canvas->saveLayer(nullptr, &blurPaint);
    REPORTER_ASSERT(r, !canvas->isClipEmpty());
    canvas->restore();
    canvas->restore();

    // Scaled clip keeps exact integer bounds instead of 64px quantization.
    canvas->scale(0.5f, 0.5f);
    canvas->clipRect(SkRect::MakeLTRB(0, 0, 1724, 1218));
    REPORTER_ASSERT(r, canvas->getDeviceClipBounds() == SkIRect::MakeLTRB(0, 0, 862, 609));
    (void)recorder.finishRecordingAsPicture();

    // Reusing the recorder across bounded -> unbounded transitions works cleanly.
    canvas = recorder.beginRecording(SkRect::MakeLTRB(0, 0, 200, 200), &bbhFactory);
    REPORTER_ASSERT(r, canvas->getDeviceClipBounds() == SkIRect::MakeLTRB(0, 0, 200, 200));
    (void)recorder.finishRecordingAsPicture();

    canvas = recorder.beginRecording(&bbhFactory);
    REPORTER_ASSERT(r, canvas->getDeviceClipBounds() == SkRectPriv::MakeILarge());
    canvas->drawRect(SkRect::MakeLTRB(-50, -40, 30, 20), SkPaint{});
    const sk_sp<SkPicture> tightPic = recorder.finishRecordingAsPicture();
    REPORTER_ASSERT(r, tightPic->cullRect() == SkRect::MakeLTRB(-50, -40, 30, 20));

    // Unbounded drawPaint uses SkRectPriv::MakeLargeS32() by default and respects
    // finishRecordingAsPictureWithCull.
    canvas = recorder.beginRecording(&bbhFactory);
    canvas->drawColor(SK_ColorRED);
    const sk_sp<SkPicture> unboundedPic = recorder.finishRecordingAsPicture();
    REPORTER_ASSERT(r, unboundedPic->cullRect() == SkRectPriv::MakeLargeS32());

    canvas = recorder.beginRecording(&bbhFactory);
    canvas->drawColor(SK_ColorRED);
    const SkRect explicitCull = SkRect::MakeLTRB(-1e9f, -1e9f, 1e9f, 1e9f);
    const sk_sp<SkPicture> culledPic = recorder.finishRecordingAsPictureWithCull(explicitCull);
    REPORTER_ASSERT(r, culledPic->cullRect() == explicitCull);

    // 0-arg beginRecording() (no BBH) falls back to MakeLargeS32() for Picture and Drawable.
    canvas = recorder.beginRecording();
    canvas->drawRect(SkRect::MakeLTRB(1, 2, 3, 4), SkPaint{});
    const sk_sp<SkPicture> noBbhPic = recorder.finishRecordingAsPicture();
    REPORTER_ASSERT(r, noBbhPic->cullRect() == SkRectPriv::MakeLargeS32());

    canvas = recorder.beginRecording();
    canvas->drawRect(SkRect::MakeLTRB(1, 2, 3, 4), SkPaint{});
    const sk_sp<SkDrawable> noBbhDrawable = recorder.finishRecordingAsDrawable();
    REPORTER_ASSERT(r, noBbhDrawable->getBounds() == SkRectPriv::MakeLargeS32());

    // Bounded recording preserves empty bounds when a scaled draw overflows outside the cull rect,
    // while unbounded recording falls back to MakeLargeS32() for non-finite spanning draws.
    canvas = recorder.beginRecording(SkRect::MakeWH(100, 100), &bbhFactory);
    canvas->scale(1e30f, 1e30f);
    canvas->drawRect(SkRect::MakeLTRB(1e10f, 1e10f, 2e10f, 2e10f), SkPaint{});
    const sk_sp<SkPicture> boundedNonFinitePic = recorder.finishRecordingAsPicture();
    REPORTER_ASSERT(r, boundedNonFinitePic->cullRect().isEmpty());

    canvas = recorder.beginRecording(&bbhFactory);
    canvas->scale(1e30f, 1e30f);
    canvas->drawRect(SkRect::MakeLTRB(-1e10f, -1e10f, 1e10f, 1e10f), SkPaint{});
    const sk_sp<SkPicture> unboundedOverflowPic = recorder.finishRecordingAsPicture();
    REPORTER_ASSERT(r, unboundedOverflowPic->cullRect() == SkRectPriv::MakeLargeS32());

    // Direct SkNoDrawCanvas::resetCanvas() transitions bounded -> unbounded -> bounded cleanly,
    // and replaceClip clamps oversized device clip restrictions.
    SkNoDrawCanvas noDraw(100, 100);
    REPORTER_ASSERT(r, noDraw.getDeviceClipBounds() == SkIRect::MakeWH(100, 100));
    noDraw.resetCanvas();
    REPORTER_ASSERT(r, noDraw.getDeviceClipBounds() == SkRectPriv::MakeILarge());
    noDraw.save();
    noDraw.androidFramework_setDeviceClipRestriction(SkIRect::MakeLTRB(10, 10, 50, 50));
    SkCanvasPriv::ResetClip(&noDraw);
    REPORTER_ASSERT(r, noDraw.getDeviceClipBounds() == SkIRect::MakeLTRB(10, 10, 50, 50));
    noDraw.restore();
    noDraw.save();
    noDraw.androidFramework_setDeviceClipRestriction(SkIRect::MakeLTRB(0, 0, 2000000000, 100));
    SkCanvasPriv::ResetClip(&noDraw);
    REPORTER_ASSERT(r, !noDraw.isClipEmpty());
    REPORTER_ASSERT(r, noDraw.getDeviceClipBounds().right() < 2000000000);
    noDraw.restore();
    noDraw.resetCanvas(50, 60);
    REPORTER_ASSERT(r, noDraw.getDeviceClipBounds() == SkIRect::MakeWH(50, 60));
}

DEF_TEST(PictureUnbounded_NestedPictureUnrolling, r) {
    SkRTreeFactory bbhFactory;

    SkPaint whitePaint;
    whitePaint.setColor(SK_ColorWHITE);
    SkPictureRecorder innerRecorder;
    innerRecorder.beginRecording(&bbhFactory)->drawRect({0, 0, 4, 6}, whitePaint);
    const sk_sp<SkPicture> innerPicture = innerRecorder.finishRecordingAsPicture();
    REPORTER_ASSERT(r, innerPicture->approximateOpCount() == 1);

    SkBitmap bitmap;
    bitmap.allocPixels(SkImageInfo::Make(1800, 50, kRGBA_8888_SkColorType, kPremul_SkAlphaType));

    // Regression test for flutter/flutter#196532: the outer picture records under scale(0.5) with
    // a [0, 1724]x[0, 50] clip (and optionally a pre-translate of (402, 56)) and is played back
    // under a compensating scale(2) (and translate(-804, -112) when pre-translated), so the net
    // bitmap transform is identity. The 1-op inner picture draws [0, 4]x[0, 6] scaled by 4x at
    // (x, 10) -> [x, x+16]x[10, 34] with center (x+8, 22). With a giant sentinel cull rect
    // (-1e9..1e9), float32 ULP=64 quantization truncates the recording clip at x~=1672 (or ~1636
    // with pre-translate), dropping the unrolled inner picture at x=1640/1700 while x=1740 lies
    // strictly outside the 1724px clip.
    auto isDrawnAt = [&](float x, bool preTranslate, bool inSaveLayer) {
        SkPictureRecorder outerRecorder;
        SkCanvas* outer = outerRecorder.beginRecording(&bbhFactory);
        if (inSaveLayer) {
            outer->saveLayer(nullptr, nullptr);
        }
        if (preTranslate) {
            outer->translate(402.f, 56.f);
        }
        outer->scale(0.5f, 0.5f);
        outer->clipRect(SkRect::MakeWH(1724.f, 50.f));
        outer->translate(x, 10.f);
        outer->scale(4.f, 4.f);
        outer->drawPicture(innerPicture);
        if (inSaveLayer) {
            outer->restore();
        }
        const sk_sp<SkPicture> outerPicture = outerRecorder.finishRecordingAsPicture();

        bitmap.eraseColor(SK_ColorTRANSPARENT);
        SkCanvas bitmapCanvas(bitmap);
        if (preTranslate) {
            bitmapCanvas.translate(-804.f, -112.f);
        }
        bitmapCanvas.scale(2.f, 2.f);
        bitmapCanvas.drawPicture(outerPicture);
        return bitmap.getColor(static_cast<int>(x) + 8, 22) == SK_ColorWHITE;
    };

    REPORTER_ASSERT(r, isDrawnAt(1700.f, /*preTranslate=*/false, /*inSaveLayer=*/false));
    REPORTER_ASSERT(r, isDrawnAt(1700.f, /*preTranslate=*/false, /*inSaveLayer=*/true));
    REPORTER_ASSERT(r, isDrawnAt(1640.f, /*preTranslate=*/true, /*inSaveLayer=*/false));
    REPORTER_ASSERT(r, isDrawnAt(1700.f, /*preTranslate=*/true, /*inSaveLayer=*/true));
    REPORTER_ASSERT(r, !isDrawnAt(1740.f, /*preTranslate=*/false, /*inSaveLayer=*/false));
}

DEF_TEST(PictureUnbounded_PlaybackAndSerialization, r) {
    // Verify that the MakeLargeS32() fallback cull rect on unbounded pictures and drawables:
    //   1) is not overflowed and dropped by SkCanvas::quickReject under a scaled playback CTM
    //      (using >10 ops so drawPicture routes through onDrawPicture/internalQuickReject),
    //   2) survives SkPicture::serialize()/backport() without collapsing to an empty clip, and
    //   3) survives SkRecordedDrawable::flatten() without float-to-int32 overflow UB.
    constexpr int kNonUnrolledOpCount = 12;
    SkPaint greenPaint;
    greenPaint.setColor(SK_ColorGREEN);

    SkPictureRecorder recorder;
    SkCanvas* canvas = recorder.beginRecording();
    for (int i = 0; i < kNonUnrolledOpCount; ++i) {
        canvas->drawRect(SkRect::MakeXYWH(0.f, 0.f, 10.f, 10.f), greenPaint);
    }
    const sk_sp<SkPicture> unboundedPic = recorder.finishRecordingAsPicture();
    REPORTER_ASSERT(r, unboundedPic->cullRect() == SkRectPriv::MakeLargeS32());
    REPORTER_ASSERT(r, unboundedPic->approximateOpCount() >= kNonUnrolledOpCount);

    SkBitmap bitmap;
    bitmap.allocPixels(SkImageInfo::Make(24, 24, kRGBA_8888_SkColorType, kPremul_SkAlphaType));

    // Under scale(2, 2), [0, 10]x[0, 10] maps to [0, 20]x[0, 20]; probe center (10, 10).
    bitmap.eraseColor(SK_ColorTRANSPARENT);
    {
        SkCanvas bitmapCanvas(bitmap);
        bitmapCanvas.scale(2.f, 2.f);
        bitmapCanvas.drawPicture(unboundedPic);
    }
    REPORTER_ASSERT(r, bitmap.getColor(10, 10) == SK_ColorGREEN);

    // Picture serialize()/MakeFromData() round-trip via SkPicture::backport().
    const sk_sp<SkData> serializedPic = unboundedPic->serialize();
    REPORTER_ASSERT(r, serializedPic != nullptr);
    const sk_sp<SkPicture> deserializedPic = SkPicture::MakeFromData(serializedPic.get());
    REPORTER_ASSERT(r, deserializedPic != nullptr);
    bitmap.eraseColor(SK_ColorTRANSPARENT);
    {
        SkCanvas bitmapCanvas(bitmap);
        bitmapCanvas.scale(2.f, 2.f);
        bitmapCanvas.drawPicture(deserializedPic);
    }
    REPORTER_ASSERT(r, bitmap.getColor(10, 10) == SK_ColorGREEN);

    // Drawable flatten()/unflatten() round-trip via SkRecordedDrawable::flatten().
    canvas = recorder.beginRecording();
    canvas->drawRect(SkRect::MakeXYWH(2.f, 2.f, 10.f, 10.f), greenPaint);
    const sk_sp<SkDrawable> unboundedDrawable = recorder.finishRecordingAsDrawable();
    REPORTER_ASSERT(r, unboundedDrawable->getBounds() == SkRectPriv::MakeLargeS32());

    SkBinaryWriteBuffer writeBuffer({});
    writeBuffer.writeFlattenable(unboundedDrawable.get());
    const sk_sp<SkData> serializedDrawable = SkData::MakeUninitialized(writeBuffer.bytesWritten());
    writeBuffer.writeToMemory(serializedDrawable->writable_data());

    SkReadBuffer readBuffer(serializedDrawable->data(), serializedDrawable->size());
    const sk_sp<SkDrawable> deserializedDrawable(
            static_cast<SkDrawable*>(readBuffer.readFlattenable(SkFlattenable::kSkDrawable_Type)));
    REPORTER_ASSERT(r, deserializedDrawable != nullptr);
    bitmap.eraseColor(SK_ColorTRANSPARENT);
    {
        SkCanvas bitmapCanvas(bitmap);
        bitmapCanvas.drawDrawable(deserializedDrawable.get());
    }
    // [2, 12]x[2, 12] covers (6, 6).
    REPORTER_ASSERT(r, bitmap.getColor(6, 6) == SK_ColorGREEN);
}
