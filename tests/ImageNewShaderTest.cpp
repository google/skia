/*
 * Copyright 2014 Google Inc.
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkBitmap.h"
#include "include/core/SkBlendMode.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkImage.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkMatrix.h"
#include "include/core/SkPaint.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkSamplingOptions.h"
#include "include/core/SkScalar.h"
#include "include/core/SkShader.h"
#include "include/core/SkString.h"
#include "include/core/SkSurface.h"
#include "include/core/SkTileMode.h"
#include "include/core/SkTypes.h"
#include "include/effects/SkRuntimeEffect.h"
#include "include/gpu/GpuTypes.h"
#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/ganesh/SkSurfaceGanesh.h"
#include "src/shaders/SkImageShader.h"
#include "tests/CtsEnforcement.h"
#include "tests/Test.h"
#include "tools/DecodeUtils.h"
#include "tools/Resources.h"

#include <cstring>

class GrRecordingContext;
struct GrContextOptions;

static void test_bitmap_equality(skiatest::Reporter* reporter, SkBitmap& bm1, SkBitmap& bm2) {
    REPORTER_ASSERT(reporter, bm1.computeByteSize() == bm2.computeByteSize());
    REPORTER_ASSERT(reporter, 0 == memcmp(bm1.getPixels(), bm2.getPixels(), bm1.computeByteSize()));
}

static void paint_source(SkSurface* sourceSurface) {
    SkCanvas* sourceCanvas = sourceSurface->getCanvas();
    sourceCanvas->clear(0xFFDEDEDE);

    SkPaint paintColor;
    paintColor.setColor(0xFFFF0000);
    paintColor.setStyle(SkPaint::kFill_Style);

    SkRect rect = SkRect::MakeXYWH(
            SkIntToScalar(1),
            SkIntToScalar(0),
            SkIntToScalar(1),
            SkIntToScalar(sourceSurface->height()));

    sourceCanvas->drawRect(rect, paintColor);
}

static void run_shader_test(skiatest::Reporter* reporter, SkSurface* sourceSurface,
                            SkSurface* destinationSurface, SkImageInfo& info) {
    paint_source(sourceSurface);

    sk_sp<SkImage> sourceImage(sourceSurface->makeImageSnapshot());
    sk_sp<SkShader> sourceShader = sourceImage->makeShader(
            SkTileMode::kRepeat, SkTileMode::kRepeat, SkSamplingOptions());

    SkPaint paint;
    paint.setShader(sourceShader);

    SkCanvas* destinationCanvas = destinationSurface->getCanvas();
    destinationCanvas->clear(SK_ColorTRANSPARENT);
    destinationCanvas->drawPaint(paint);

    SkBitmap bmOrig;
    bmOrig.allocN32Pixels(info.width(), info.height());
    sourceSurface->readPixels(bmOrig, 0, 0);


    SkBitmap bm;
    bm.allocN32Pixels(info.width(), info.height());
    destinationSurface->readPixels(bm, 0, 0);

    test_bitmap_equality(reporter, bmOrig, bm);

    // Test with a translated shader
    SkMatrix matrix;
    matrix.setTranslate(SkIntToScalar(-1), SkIntToScalar(0));

    sk_sp<SkShader> sourceShaderTranslated = sourceImage->makeShader(
            SkTileMode::kRepeat,
            SkTileMode::kRepeat,
            SkSamplingOptions(), &matrix);

    destinationCanvas->clear(SK_ColorTRANSPARENT);

    SkPaint paintTranslated;
    paintTranslated.setShader(sourceShaderTranslated);

    destinationCanvas->drawPaint(paintTranslated);

    SkBitmap bmt;
    bmt.allocN32Pixels(info.width(), info.height());
    destinationSurface->readPixels(bmt, 0, 0);

    //  Test correctness
    {
        for (int y = 0; y < info.height(); y++) {
            REPORTER_ASSERT(reporter, 0xFFFF0000 == bmt.getColor(0, y));

            for (int x = 1; x < info.width(); x++) {
                REPORTER_ASSERT(reporter, 0xFFDEDEDE == bmt.getColor(x, y));
            }
        }
    }
}

DEF_TEST(ImageNewShader, reporter) {
    SkImageInfo info = SkImageInfo::MakeN32Premul(5, 5);

    auto sourceSurface(SkSurfaces::Raster(info));
    auto destinationSurface(SkSurfaces::Raster(info));

    run_shader_test(reporter, sourceSurface.get(), destinationSurface.get(), info);
}

#if defined(SK_GANESH)
static void gpu_to_gpu(skiatest::Reporter* reporter, GrRecordingContext* rContext) {
    SkImageInfo info = SkImageInfo::MakeN32Premul(5, 5);

    auto sourceSurface(SkSurfaces::RenderTarget(rContext, skgpu::Budgeted::kNo, info));
    auto destinationSurface(SkSurfaces::RenderTarget(rContext, skgpu::Budgeted::kNo, info));

    run_shader_test(reporter, sourceSurface.get(), destinationSurface.get(), info);
}

static void raster_to_gpu(skiatest::Reporter* reporter, GrRecordingContext* rContext) {
    SkImageInfo info = SkImageInfo::MakeN32Premul(5, 5);

    auto sourceSurface(SkSurfaces::Raster(info));
    auto destinationSurface(SkSurfaces::RenderTarget(rContext, skgpu::Budgeted::kNo, info));

    run_shader_test(reporter, sourceSurface.get(), destinationSurface.get(), info);
}

DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(ImageNewShader_GPU,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kApiLevel_T) {
    auto dContext = ctxInfo.directContext();

    //  GPU -> GPU
    gpu_to_gpu(reporter, dContext);

    //  GPU -> RASTER not currently supported

    //  RASTER -> GPU
    raster_to_gpu(reporter, dContext);
}
#endif

DEF_TEST(ImageRawShader, reporter) {
    auto image = ToolUtils::GetResourceAsImage("images/mandrill_32.png");
    REPORTER_ASSERT(reporter, image);

    // We should be able to turn this into a "raw" image shader:
    REPORTER_ASSERT(reporter, image->makeRawShader(SkFilterMode::kNearest));

    // ... but not if we request cubic filtering
    REPORTER_ASSERT(reporter, !image->makeRawShader(SkCubicResampler::Mitchell()));
}

DEF_TEST(ImageShaderSubset_CPU, reporter) {
    constexpr int kFullW = 16;
    constexpr int kFullH = 14;
    const SkIRect kSubset = SkIRect::MakeLTRB(3, 2, 11, 8);  // 8x6

    // Fill the entire backing bitmap with red so any out-of-subset read is immediately detectable.
    SkBitmap fullBM;
    fullBM.allocN32Pixels(kFullW, kFullH);
    fullBM.eraseColor(SK_ColorRED);
    for (int y = kSubset.fTop; y < kSubset.fBottom; ++y) {
        for (int x = kSubset.fLeft; x < kSubset.fRight; ++x) {
            uint8_t g = static_cast<uint8_t>((x - kSubset.fLeft) * 32 + 16);
            uint8_t b = static_cast<uint8_t>((y - kSubset.fTop) * 40 + 20);
            fullBM.erase(SkColorSetARGB(0xFF, 0, g, b), SkIRect::MakeXYWH(x, y, 1, 1));
        }
    }
    fullBM.setImmutable();
    sk_sp<SkImage> fullImage = fullBM.asImage();

    SkBitmap standaloneBM;
    standaloneBM.allocN32Pixels(kSubset.width(), kSubset.height());
    SkAssertResult(fullBM.readPixels(standaloneBM.pixmap(), kSubset.fLeft, kSubset.fTop));
    standaloneBM.setImmutable();
    sk_sp<SkImage> standaloneImage = standaloneBM.asImage();

    // isAImage() must return null for a proper subset so vector backends don't ignore fSubset.
    sk_sp<SkShader> subsetCheck = SkImageShader::MakeSubset(
            fullImage, SkRect::Make(kSubset), SkTileMode::kClamp, SkTileMode::kClamp, {}, nullptr);
    REPORTER_ASSERT(reporter, subsetCheck && !subsetCheck->isAImage());
    sk_sp<SkShader> fullCheck = SkImageShader::MakeSubset(fullImage,
                                                          SkRect::Make(fullImage->bounds()),
                                                          SkTileMode::kClamp,
                                                          SkTileMode::kClamp,
                                                          {},
                                                          nullptr);
    REPORTER_ASSERT(reporter,
                    fullCheck && fullCheck->isAImage(nullptr, nullptr) == fullImage.get());

    const SkTileMode kTileModes[] = {
            SkTileMode::kClamp, SkTileMode::kRepeat, SkTileMode::kMirror, SkTileMode::kDecal};
    const SkSamplingOptions kSamplings[] = {
            SkSamplingOptions(SkFilterMode::kNearest),
            SkSamplingOptions(SkFilterMode::kLinear),
            SkSamplingOptions(SkCubicResampler::Mitchell()),
            SkSamplingOptions(SkFilterMode::kLinear, SkMipmapMode::kLinear),
    };
    const SkMatrix kMatrices[] = {
            SkMatrix::Translate(5.f, 4.f),
            SkMatrix::Scale(0.25f, 0.25f).postTranslate(6.f, 5.f),
            SkMatrix::RotateDeg(15.f, {8.f, 8.f}),
    };

    const SkImageInfo dstInfo = SkImageInfo::MakeN32Premul(24, 24);
    SkBitmap actualBM, expectedBM;
    actualBM.allocPixels(dstInfo);
    expectedBM.allocPixels(dstInfo);
    SkCanvas actualCanvas(actualBM);
    SkCanvas expectedCanvas(expectedBM);

    for (SkTileMode tm : kTileModes) {
        for (const SkSamplingOptions& sampling : kSamplings) {
            for (const SkMatrix& lm : kMatrices) {
                SkMatrix fullLM = SkMatrix::Translate(-kSubset.fLeft, -kSubset.fTop);
                fullLM.postConcat(lm);

                sk_sp<SkShader> actualShader = SkImageShader::MakeSubset(
                        fullImage, SkRect::Make(kSubset), tm, tm, sampling, &fullLM);
                sk_sp<SkShader> expectedShader = standaloneImage->makeShader(tm, tm, sampling, lm);
                REPORTER_ASSERT(reporter, actualShader && expectedShader);

                SkPaint actualPaint, expectedPaint;
                actualPaint.setBlendMode(SkBlendMode::kSrc);
                actualPaint.setShader(actualShader);
                expectedPaint.setBlendMode(SkBlendMode::kSrc);
                expectedPaint.setShader(expectedShader);

                actualCanvas.drawPaint(actualPaint);
                expectedCanvas.drawPaint(expectedPaint);

                test_bitmap_equality(reporter, expectedBM, actualBM);
                for (int y = 0; y < dstInfo.height(); ++y) {
                    for (int x = 0; x < dstInfo.width(); ++x) {
                        REPORTER_ASSERT(reporter, SkColorGetR(actualBM.getColor(x, y)) == 0);
                    }
                }
            }
        }
    }

    // Exercise seeded coordinates (e.g. runtime-effect child shader like SkShaderBlurAlgorithm).
    auto [effect, err] = SkRuntimeEffect::MakeForShader(SkString(R"(
        uniform shader child;
        half4 main(float2 p) { return child.eval(p - float2(4.0, 4.0)); }
    )"));
    REPORTER_ASSERT(reporter, effect, "%s", err.c_str());
    SkRuntimeShaderBuilder actualBuilder(effect);
    actualBuilder.child("child") =
            SkImageShader::MakeSubset(fullImage,
                                      SkRect::Make(kSubset),
                                      SkTileMode::kRepeat,
                                      SkTileMode::kRepeat,
                                      SkSamplingOptions(SkFilterMode::kLinear),
                                      nullptr);
    SkRuntimeShaderBuilder expectedBuilder(effect);
    SkMatrix shift = SkMatrix::Translate(kSubset.fLeft, kSubset.fTop);
    expectedBuilder.child("child") =
            standaloneImage->makeShader(SkTileMode::kRepeat,
                                        SkTileMode::kRepeat,
                                        SkSamplingOptions(SkFilterMode::kLinear),
                                        shift);
    SkPaint rtActual, rtExpected;
    rtActual.setBlendMode(SkBlendMode::kSrc);
    rtActual.setShader(actualBuilder.makeShader());
    rtExpected.setBlendMode(SkBlendMode::kSrc);
    rtExpected.setShader(expectedBuilder.makeShader());
    actualCanvas.drawPaint(rtActual);
    expectedCanvas.drawPaint(rtExpected);
    test_bitmap_equality(reporter, expectedBM, actualBM);
}
