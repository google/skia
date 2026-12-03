/*
 * Copyright 2022 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "tests/Test.h"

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
#include "include/core/SkShader.h"
#include "include/core/SkSurface.h"
#include "include/core/SkTileMode.h"
#include "include/effects/SkImageFilters.h"
#include "include/gpu/graphite/Context.h"
#include "include/gpu/graphite/Image.h"
#include "include/gpu/graphite/Recorder.h"
#include "include/gpu/graphite/Surface.h"
#include "include/private/SkTo.h"
#include "src/gpu/graphite/Caps.h"
#include "src/gpu/graphite/KeyContext.h"
#include "src/gpu/graphite/RecorderPriv.h"
#include "src/gpu/graphite/Surface_Graphite.h"
#include "src/shaders/SkImageShader.h"
#include "tests/NearestDecalSubsetTestCases.h"
#include "tools/ToolUtils.h"

#include <memory>
#include <utility>

namespace skgpu::graphite {

namespace {

constexpr SkColor4f kRectColor = SkColors::kRed;
constexpr SkColor4f kBgColor = SkColors::kTransparent;

struct Expectation {
    SkPoint pos;
    SkColor4f color;
};

void test_draw(skiatest::Reporter* reporter,
               Context* context,
               SkISize canvasSize,
               SkISize imageSize,
               SkRect srcRect,
               SkRect dstRect,
               SkTileMode tileMode,
               SkSamplingOptions samplingOptions,
               std::vector<Expectation> expectations) {
    std::unique_ptr<Recorder> recorder = context->makeRecorder();
    REPORTER_ASSERT(reporter, recorder);
    sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(
            recorder.get(),
            SkImageInfo::Make(canvasSize, kRGBA_8888_SkColorType, kPremul_SkAlphaType));
    SkCanvas* canvas = surface->getCanvas();

    SkBitmap bitmap;
    bitmap.allocPixels(SkImageInfo::Make(imageSize, kRGBA_8888_SkColorType, kPremul_SkAlphaType),
                       0);
    bitmap.eraseColor(kRectColor);
    bitmap.setImmutable();
    sk_sp<SkImage> image =
            SkImages::TextureFromImage(recorder.get(), bitmap.asImage(), {/*fMipmapped=*/false});

    SkPaint p;
    SkMatrix srcToDst = SkMatrix::RectToRectOrIdentity(srcRect, dstRect);
    p.setShader(SkImageShader::MakeSubset(
            std::move(image), srcRect, tileMode, tileMode, samplingOptions, &srcToDst));
    canvas->drawRect(dstRect, p);

    SkPixmap pm;

    SkBitmap result;
    result.allocPixels(SkImageInfo::Make(canvasSize, kRGBA_8888_SkColorType, kPremul_SkAlphaType));
    bool peekPixelsSuccess = result.peekPixels(&pm);
    REPORTER_ASSERT(reporter, peekPixelsSuccess);

    bool readPixelsSuccess = surface->readPixels(pm, 0, 0);
    REPORTER_ASSERT(reporter, readPixelsSuccess);

    for (const Expectation& e : expectations) {
        SkColor4f a = e.color;
        SkColor4f b = pm.getColor4f(e.pos.fX, e.pos.fY);
        REPORTER_ASSERT(reporter,
                        a == b,
                        "At position {%.1f, %.1f}, "
                        "expected {%.1f, %.1f, %.1f, %.1f}, "
                        "found {%.1f, %.1f, %.1f, %.1f}",
                        e.pos.fX,
                        e.pos.fY,
                        a.fR,
                        a.fG,
                        a.fB,
                        a.fA,
                        b.fR,
                        b.fG,
                        b.fB,
                        b.fA);
    }
}

}  // anonymous namespace

DEF_GRAPHITE_TEST_FOR_RENDERING_CONTEXTS(ImageShaderTest,
                                         reporter,
                                         context,
                                         CtsEnforcement::kApiLevel_202404) {
    // Test that a subset bound covering less than half of a pixel causes that pixel not to be
    // drawn when using decal tiling and nearest-neighbor filtering. In this case we have a subset
    // that covers 3/4 the pixel column at y=1, all of the y=2 column, and 1/4 the y=3 column.
    test_draw(reporter,
              context,
              /*canvasSize=*/SkISize::Make(100, 100),
              /*imageSize=*/SkISize::Make(4, 4),
              /*srcRect=*/SkRect::MakeLTRB(1.25, 0.0f, 3.25f, 2.0f),
              /*dstRect=*/SkRect::MakeLTRB(0, 0, 80, 80),
              SkTileMode::kDecal,
              SkSamplingOptions(),

              // Pixel that should sample the image at y=1, since that's where the subset starts.
              {{{0, 40}, kRectColor},
               // Pixel that would sample the image at y=3, but the subset bound at y=3.25 prevents
               // us from sampling the image.
               {{75, 40}, kBgColor}});
}

DEF_GRAPHITE_TEST_FOR_RENDERING_CONTEXTS(ImageShader_LargeTranslationSubset,
                                         reporter,
                                         context,
                                         CtsEnforcement::kNever) {
    if (context->supportsProtectedContent()) {
        return;
    }
    std::unique_ptr<Recorder> recorder = context->makeRecorder();
    REPORTER_ASSERT(reporter, recorder);
    if (!recorder) {
        return;
    }

    // 1. Direct subset-clamp elision check with large opposing local2Dev and localMatrix
    // translations (2^27 + 16) that cancel to 0 on the CPU, but evaluate in separate float32
    // stages on the GPU (where ULP is 16.0f).
    {
        // 16x8 src texture: left half blue, right half red
        SkBitmap srcBm;
        srcBm.allocPixels(SkImageInfo::Make(16, 8, kRGBA_8888_SkColorType, kPremul_SkAlphaType));
        srcBm.erase(SK_ColorBLUE, SkIRect::MakeXYWH(0, 0, 8, 8));
        srcBm.erase(SK_ColorRED, SkIRect::MakeXYWH(8, 0, 8, 8));
        srcBm.setImmutable();
        sk_sp<SkImage> img =
                SkImages::TextureFromImage(recorder.get(), srcBm.asImage(), {/*fMipmapped=*/false});
        REPORTER_ASSERT(reporter, img);

        // 8x8 dst surface
        const SkImageInfo dstInfo =
                SkImageInfo::Make(8, 8, kRGBA_8888_SkColorType, kPremul_SkAlphaType);
        sk_sp<SkSurface> dstSurface = SkSurfaces::RenderTarget(recorder.get(), dstInfo);
        REPORTER_ASSERT(reporter, dstSurface);
        SkCanvas* canvas = dstSurface->getCanvas();
        canvas->clear(SK_ColorTRANSPARENT);

        // Draw with large canceling translations and kClamp/kLinear [0,0,8,8] subset
        constexpr float kLargeOffset = static_cast<float>((1 << 27) + 16);
        canvas->translate(kLargeOffset, 0.f);
        SkMatrix localMatrix = SkMatrix::Translate(-kLargeOffset, 0.f);
        SkPaint paint;
        paint.setShader(SkImageShader::MakeSubset(std::move(img),
                                                  SkRect::MakeWH(8, 8),
                                                  SkTileMode::kClamp,
                                                  SkTileMode::kClamp,
                                                  SkSamplingOptions(SkFilterMode::kLinear),
                                                  &localMatrix));
        canvas->drawPaint(paint);

        // All pixels should stay blue (clamped to subset)
        SkBitmap readback;
        readback.allocPixels(dstInfo);
        REPORTER_ASSERT(reporter, dstSurface->readPixels(readback.pixmap(), 0, 0));
        for (int y = 0; y < 8; ++y) {
            for (int x = 0; x < 8; ++x) {
                SkColor c = readback.getColor(x, y);
                REPORTER_ASSERT(reporter,
                                c == SK_ColorBLUE,
                                "Subtest 1 pixel (%d, %d) expected BLUE, got 0x%08x",
                                x,
                                y,
                                c);
            }
        }
    }

    // 2. Approx-fit blur scratch texture with opposing SkImageFilters::Offset(+-2^30) (issue
    // crbug.com/584283357 repro): the strict subset clamp on the 384x64 blur tile must not be
    // elided.
    {
        // Prime 4 separate 512x128 (510x126 + 1px pad) kApprox blur scratch textures with red
        const SkImageInfo primeInfo =
                SkImageInfo::Make(600, 160, kRGBA_8888_SkColorType, kPremul_SkAlphaType);
        sk_sp<SkSurface> primeSurface = SkSurfaces::RenderTarget(recorder.get(), primeInfo);
        REPORTER_ASSERT(reporter, primeSurface);
        const SkIRect blurCrop = SkIRect::MakeXYWH(0, 0, 510, 126);
        sk_sp<SkImageFilter> blurs[4];
        for (auto& b : blurs) {
            b = SkImageFilters::Blur(1.0f, 1.0f, SkTileMode::kDecal, nullptr, blurCrop);
        }
        sk_sp<SkImageFilter> mergedPrime = SkImageFilters::Merge(blurs, std::size(blurs));
        primeSurface->getCanvas()->clear(SK_ColorTRANSPARENT);
        SkPaint primePaint;
        primePaint.setColor(SK_ColorRED);
        primePaint.setImageFilter(std::move(mergedPrime));
        primeSurface->getCanvas()->drawRect(SkRect::MakeWH(600, 160), primePaint);

        // Flush via readPixels to return red-filled scratch textures to cache
        SkBitmap primeReadback;
        primeReadback.allocPixels(primeInfo);
        REPORTER_ASSERT(reporter, primeSurface->readPixels(primeReadback.pixmap(), 0, 0));
        REPORTER_ASSERT(reporter, SkColorGetR(primeReadback.getColor(100, 50)) == 255u);

        // 383x64 dst surface
        constexpr int kWidth = 383;
        constexpr int kHeight = 64;
        const SkImageInfo dstInfo =
                SkImageInfo::Make(kWidth, kHeight, kRGBA_8888_SkColorType, kPremul_SkAlphaType);
        sk_sp<SkSurface> dstSurface = SkSurfaces::RenderTarget(recorder.get(), dstInfo);
        REPORTER_ASSERT(reporter, dstSurface);
        dstSurface->getCanvas()->clear(SK_ColorTRANSPARENT);

        // Build image filter chain:
        // - 384x64 kRepeat blur tile (reuses a primed 512x128 scratch texture)
        // - Blend pass sandwiched between opposing ±2^30 offsets so it evaluates at x ≈ 2^30 on
        //   GPU (where local2Dev and localMatrix both quantize and cancel in CPU float32)
        // - Shift the 383x64 crop back onto [0, 0, 383, 64].
        sk_sp<SkImageFilter> offsetSrc = SkImageFilters::Offset(-350.0f, 1.0f, nullptr);
        sk_sp<SkImageFilter> blur = SkImageFilters::Blur(1.0f,
                                                         1.0f,
                                                         SkTileMode::kDecal,
                                                         std::move(offsetSrc),
                                                         SkIRect::MakeXYWH(-351, 1, 384, 64));
        sk_sp<SkImageFilter> tiled =
                SkImageFilters::Tile(SkRect::MakeXYWH(-351, 1, 384, 64),
                                     SkRect::MakeXYWH(-400, 0, 1200000000.0f, 66),
                                     std::move(blur));
        constexpr float kLargeOffset = static_cast<float>(1 << 30);
        sk_sp<SkImageFilter> shiftedForward =
                SkImageFilters::Offset(kLargeOffset, 0.0f, std::move(tiled));
        sk_sp<SkImageFilter> blended =
                SkImageFilters::Blend(SkBlendMode::kSrcOver,
                                      shiftedForward,
                                      shiftedForward,
                                      SkIRect::MakeLTRB(1073741536, 1, 1073741919, 65));
        sk_sp<SkImageFilter> shiftedBack =
                SkImageFilters::Offset(-kLargeOffset, 0.0f, std::move(blended));
        sk_sp<SkImageFilter> finalFilter =
                SkImageFilters::Offset(288.0f, -1.0f, std::move(shiftedBack));

        // Draw a blue rect through the filter chain
        SkPaint paint;
        paint.setColor(SK_ColorBLUE);
        paint.setImageFilter(std::move(finalFilter));
        dstSurface->getCanvas()->drawRect(SkRect::MakeWH(kWidth, kHeight), paint);

        // Right-edge pixel (380, 32) must have no red (leaked scratch texels from past the
        // 384x64 subset) and should remain blurred blue.
        SkBitmap dstReadback;
        dstReadback.allocPixels(dstInfo);
        REPORTER_ASSERT(reporter, dstSurface->readPixels(dstReadback.pixmap(), 0, 0));
        SkColor rightEdgeColor = dstReadback.getColor(380, 32);
        REPORTER_ASSERT(reporter,
                        SkColorGetR(rightEdgeColor) == 0u,
                        "Expected R == 0 at right edge, got %u",
                        SkColorGetR(rightEdgeColor));
        REPORTER_ASSERT(reporter,
                        SkColorGetB(rightEdgeColor) > 200u,
                        "Expected B > 200 at right edge, got %u",
                        SkColorGetB(rightEdgeColor));
    }

    // 3. Nested KeyContextWithLocalMatrix with opposing translations beyond 2^22 that cancel in
    // fStorage must still set KeyGenFlags::kDisableSamplingOptimization.
    {
        KeyContext baseCtx(recorder->priv().caps(),
                           /*paintParamsKeyBuilder=*/nullptr,
                           /*pipelineDataGatherer=*/nullptr,
                           /*dict=*/nullptr,
                           /*rtEffectDict=*/nullptr,
                           /*dstColorInfo=*/{});
        constexpr float kOverLimit = static_cast<float>((1 << 25) - 2);
        KeyContextWithLocalMatrix outerCtx(baseCtx, SkMatrix::Translate(-kOverLimit, 0.0f));
        // innerCtx cancels fStorage back to identity, but outerCtx's large translation must keep
        // kDisableSamplingOptimization set because GPU blocks evaluate each matrix separately.
        KeyContextWithLocalMatrix innerCtx(outerCtx, SkMatrix::Translate(kOverLimit, 0.0f));
        REPORTER_ASSERT(reporter,
                        SkToBool(outerCtx.flags() & KeyGenFlags::kDisableSamplingOptimization));
        REPORTER_ASSERT(reporter,
                        SkToBool(innerCtx.flags() & KeyGenFlags::kDisableSamplingOptimization));
    }
}

// Runs the nearest-filtered decal subset cases shared with Ganesh's
// GrTextureEffect_NearestDecalSubset (see tests/NearestDecalSubsetTestCases.h). Graphite render
// targets are always top-left origin, so unlike Ganesh this does not iterate over source surface
// origins.
DEF_GRAPHITE_TEST_FOR_RENDERING_CONTEXTS(ImageShader_NearestDecalSubset,
                                         reporter,
                                         context,
                                         CtsEnforcement::kNever) {
    if (context->supportsProtectedContent()) {
        return;
    }
    std::unique_ptr<Recorder> recorder = context->makeRecorder();
    REPORTER_ASSERT(reporter, recorder);
    if (!recorder) {
        return;
    }

    auto makeSurface = [r = recorder.get()](const SkImageInfo& info) {
        return SkSurfaces::RenderTarget(r, info);
    };
    skiatest::NearestDecalSubset::Factories factories;
    factories.makeSourceSurface = makeSurface;
    factories.makeTargetSurface = makeSurface;
    // AsImage shares the surface's backing texture; this is safe because the shared cases never
    // draw to a source surface again after making its image.
    factories.makeImage = [](sk_sp<SkSurface> surface) {
        return SkSurfaces::AsImage(std::move(surface));
    };
    skiatest::NearestDecalSubset::Run(reporter, factories);
}

}  // namespace skgpu::graphite
