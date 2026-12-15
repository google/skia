/*
 * Copyright 2011 Google Inc.
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkAlphaType.h"
#include "include/core/SkBitmap.h"
#include "include/core/SkBlurTypes.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkColorType.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkMaskFilter.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPath.h"
#include "include/core/SkPathBuilder.h"
#include "include/core/SkPathUtils.h"
#include "include/core/SkPixmap.h"
#include "include/core/SkPoint.h"
#include "include/core/SkRRect.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkScalar.h"
#include "include/core/SkSize.h"
#include "include/core/SkSpan.h"
#include "include/core/SkString.h"
#include "include/core/SkSurface.h"
#include "include/core/SkSurfaceProps.h"
#include "include/core/SkTileMode.h"
#include "include/core/SkTypes.h"
#include "include/effects/SkImageFilters.h"
#include "include/effects/SkPerlinNoiseShader.h"
#include "include/gpu/GpuTypes.h"
#include "include/private/SkTArray.h"
#include "include/private/SkTPin.h"
#include "src/core/SkBlurEngine.h"
#include "src/core/SkBlurMask.h"
#include "src/core/SkColorPriv.h"
#include "src/core/SkFloatBits.h"
#include "src/core/SkMask.h"
#include "src/core/SkMaskFilterBase.h"
#include "src/core/SkMathPriv.h"
#include "src/core/SkSpecialImage.h"
#include "src/effects/SkEmbossMaskFilter.h"
#include "tests/CtsEnforcement.h"
#include "tests/Test.h"
#include "tools/ToolUtils.h"

#if defined(SK_GANESH)
#include "include/gpu/ganesh/GrBackendSurface.h"
#include "include/gpu/ganesh/GrContextOptions.h"
#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/ganesh/GrTypes.h"
#include "include/gpu/ganesh/SkSurfaceGanesh.h"
#include "src/core/SkNoDestructor.h"
#include "src/gpu/ganesh/GrBackendUtils.h"
#include "src/gpu/ganesh/GrBlurUtils.h"
#include "tools/gpu/ContextType.h"
#endif

#if defined(SK_GRAPHITE)
#include "include/gpu/graphite/Context.h"
#include "include/gpu/graphite/Surface.h"
#endif

#include <math.h>
#include <string.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <utility>
#include <vector>

struct GrContextOptions;

#define WRITE_CSV 0

///////////////////////////////////////////////////////////////////////////////

static const int outset = 100;
static const SkColor bgColor = SK_ColorWHITE;
static const int strokeWidth = 4;

static void create(SkBitmap* bm, const SkIRect& bound) {
    bm->allocN32Pixels(bound.width(), bound.height());
}

static void drawBG(SkCanvas* canvas) {
    canvas->drawColor(bgColor);
}


struct BlurTest {
    SkPath (*addPath)();
    int viewLen;
    SkIRect views[9];
};

//Path Draw Procs
//Beware that paths themselves my draw differently depending on the clip.
static SkPath draw50x50Rect() {
    return SkPath::Rect({0, 0, 50, 50});
}

//Tests
static constexpr auto tests = std::to_array<BlurTest>({
        BlurTest{ draw50x50Rect, 3, {
                // inner half of blur
                { 0, 0, 50, 50 },
                // blur, but no path.
                { 50 + strokeWidth/2, 50 + strokeWidth/2, 100, 100 },
                // just an edge
                { 40, strokeWidth, 60, 50 - strokeWidth },
        }},
});

/** Assumes that the ref draw was completely inside ref canvas --
    implies that everything outside is "bgColor".
    Checks that all overlap is the same and that all non-overlap on the
    ref is "bgColor".
 */
static bool compare(const SkBitmap& ref, const SkIRect& iref,
                    const SkBitmap& test, const SkIRect& itest)
{
    const int xOff = itest.fLeft - iref.fLeft;
    const int yOff = itest.fTop - iref.fTop;

    for (int y = 0; y < test.height(); ++y) {
        for (int x = 0; x < test.width(); ++x) {
            SkColor testColor = test.getColor(x, y);
            int refX = x + xOff;
            int refY = y + yOff;
            SkColor refColor;
            if (refX >= 0 && refX < ref.width() &&
                refY >= 0 && refY < ref.height())
            {
                refColor = ref.getColor(refX, refY);
            } else {
                refColor = bgColor;
            }
            if (refColor != testColor) {
                return false;
            }
        }
    }
    return true;
}

DEF_TEST(BlurDrawing, reporter) {
    SkPaint paint;
    paint.setColor(SK_ColorGRAY);
    paint.setStyle(SkPaint::kStroke_Style);
    paint.setStrokeWidth(SkIntToScalar(strokeWidth));

    SkScalar sigma = SkBlurMask::ConvertRadiusToSigma(SkIntToScalar(5));
    for (int style = 0; style <= kLastEnum_SkBlurStyle; ++style) {
        SkBlurStyle blurStyle = static_cast<SkBlurStyle>(style);

        for (bool respectCTM : { false, true }) {
            paint.setMaskFilter(SkMaskFilter::MakeBlur(blurStyle, sigma, respectCTM));

            for (size_t test = 0; test < std::size(tests); ++test) {
                SkPath path = tests[test].addPath();
                SkPath strokedPath = skpathutils::FillPathWithPaint(path, paint);
                SkRect refBound = strokedPath.getBounds();
                SkIRect iref;
                refBound.roundOut(&iref);
                iref.inset(-outset, -outset);
                SkBitmap refBitmap;
                create(&refBitmap, iref);

                SkCanvas refCanvas(refBitmap);
                refCanvas.translate(SkIntToScalar(-iref.fLeft),
                                    SkIntToScalar(-iref.fTop));
                drawBG(&refCanvas);
                refCanvas.drawPath(path, paint);

                for (int view = 0; view < tests[test].viewLen; ++view) {
                    SkIRect itest = tests[test].views[view];
                    SkBitmap testBitmap;
                    create(&testBitmap, itest);

                    SkCanvas testCanvas(testBitmap);
                    testCanvas.translate(SkIntToScalar(-itest.fLeft),
                                         SkIntToScalar(-itest.fTop));
                    drawBG(&testCanvas);
                    testCanvas.drawPath(path, paint);

                    REPORTER_ASSERT(reporter,
                        compare(refBitmap, iref, testBitmap, itest));
                }
            }
        }
    }
}

///////////////////////////////////////////////////////////////////////////////

// Use SkBlurMask::BlurGroundTruth to blur a 'width' x 'height' solid
// white rect. Return the right half of the middle row in 'result'.
static void ground_truth_2d(int width, int height,
                            SkScalar sigma,
                            int* result, int resultCount) {
    SkMaskBuilder src, dst;

    src.bounds().setWH(width, height);
    src.format() = SkMask::kA8_Format;
    src.rowBytes() = src.fBounds.width();
    src.image() = SkMaskBuilder::AllocImage(src.computeTotalImageSize());

    memset(src.image(), 0xff, src.computeTotalImageSize());

    if (!SkBlurMask::BlurGroundTruth(sigma, &dst, src, kNormal_SkBlurStyle)) {
        return;
    }

    int midX = dst.fBounds.x() + dst.fBounds.width()/2;
    int midY = dst.fBounds.y() + dst.fBounds.height()/2;
    uint8_t* bytes = dst.getAddr8(midX, midY);
    int i;
    for (i = 0; i < dst.fBounds.width()-(midX-dst.fBounds.fLeft); ++i) {
        if (i < resultCount) {
            result[i] = bytes[i];
        }
    }
    for ( ; i < resultCount; ++i) {
        result[i] = 0;
    }

    SkMaskBuilder::FreeImage(src.image());
    SkMaskBuilder::FreeImage(dst.image());
}

// Implement a step function that is 255 between min and max; 0 elsewhere.
static int step(int x, SkScalar min, SkScalar max) {
    if (min < x && x < max) {
        return 255;
    }
    return 0;
}

// Implement a Gaussian function with 0 mean and std.dev. of 'sigma'.
static float gaussian(int x, SkScalar sigma) {
    float k = SK_Scalar1/(sigma * sqrtf(2.0f*SK_ScalarPI));
    float exponent = -(x * x) / (2 * sigma * sigma);
    return k * expf(exponent);
}

// Perform a brute force convolution of a step function with a Gaussian.
// Return the right half in 'result'
static void brute_force_1d(SkScalar stepMin,
                           SkScalar stepMax,
                           SkScalar gaussianSigma,
                           SkSpan<int> result) {

    int gaussianRange = SkScalarCeilToInt(10 * gaussianSigma);

    for (int i = 0; i < SkToInt(result.size()); ++i) {
        SkScalar sum = 0.0f;
        for (int j = -gaussianRange; j < gaussianRange; ++j) {
            sum += gaussian(j, gaussianSigma) * step(i-j, stepMin, stepMax);
        }

        result[i] = SkTPin(SkClampPos(int(sum + 0.5f)), 0, 255);
    }
}

static void blur_path(SkCanvas* canvas, const SkPath& path,
                      SkScalar gaussianSigma) {

    SkScalar midX = path.getBounds().centerX();
    SkScalar midY = path.getBounds().centerY();

    canvas->translate(-midX, -midY);

    SkPaint blurPaint;
    blurPaint.setColor(SK_ColorWHITE);
    blurPaint.setMaskFilter(SkMaskFilter::MakeBlur(kNormal_SkBlurStyle, gaussianSigma));

    canvas->drawColor(SK_ColorBLACK);
    canvas->drawPath(path, blurPaint);
}

// Readback the blurred draw results from the canvas
static void readback(const SkBitmap& src, int* result, int resultCount) {
    SkBitmap readback;
    readback.allocN32Pixels(resultCount, 30);
    SkPixmap pm;
    readback.peekPixels(&pm);
    src.readPixels(pm, 0, 0);

    const SkPMColor* pixels = pm.addr32(0, 15);

    for (int i = 0; i < resultCount; ++i) {
        result[i] = SkColorGetR(pixels[i]);
    }
}

// Draw a blurred version of the provided path.
// Return the right half of the middle row in 'result'.
static void cpu_blur_path(const SkPath& path, SkScalar gaussianSigma,
                          int* result, int resultCount) {

    SkBitmap bitmap;
    bitmap.allocN32Pixels(resultCount, 30);
    SkCanvas canvas(bitmap);

    blur_path(&canvas, path, gaussianSigma);
    readback(bitmap, result, resultCount);
}

#if WRITE_CSV
static void write_as_csv(const char* label, SkScalar scale, int* data, int count) {
    SkDebugf("%s_%.2f,", label, scale);
    for (int i = 0; i < count-1; ++i) {
        SkDebugf("%d,", data[i]);
    }
    SkDebugf("%d\n", data[count-1]);
}
#endif

static bool match(SkSpan<const int> first, SkSpan<const int> second, int tol) {
    SkASSERT(first.size() == second.size());
    for (size_t i = 0; i < first.size(); ++i) {
        int delta = first[i] - second[i];
        if (delta > tol || delta < -tol) {
            return false;
        }
    }

    return true;
}

// Test out the normal blur style with a wide range of sigmas
DEF_TEST(BlurSigmaRange, reporter) {
    static const int kSize = 100;

    // The geometry is offset a smidge to trigger:
    // https://code.google.com/p/chromium/issues/detail?id=282418
    SkPath rectPath = SkPath::Rect({0.3f, 0.3f, 100.3f, 100.3f});

    SkPoint polyPts[] = {
        { 0.3f, 0.3f },
        { 100.3f, 0.3f },
        { 100.3f, 100.3f },
        { 0.3f, 100.3f },
        { 2.3f, 50.3f }     // a little divet to throw off the rect special case
    };
    auto polyPath = SkPath::Polygon(polyPts, true);

    int rectSpecialCaseResult[kSize];
    int generalCaseResult[kSize];
    int groundTruthResult[kSize];
    int bruteForce1DResult[kSize];

    SkScalar sigma = 10.0f;

    for (int i = 0; i < 4; ++i, sigma /= 10) {

        cpu_blur_path(rectPath, sigma, rectSpecialCaseResult, kSize);
        cpu_blur_path(polyPath, sigma, generalCaseResult, kSize);

        ground_truth_2d(100, 100, sigma, groundTruthResult, kSize);
        brute_force_1d(-50.0f, 50.0f, sigma, bruteForce1DResult);

        REPORTER_ASSERT(reporter, match(rectSpecialCaseResult, bruteForce1DResult, 5));
        REPORTER_ASSERT(reporter, match(generalCaseResult, bruteForce1DResult, 15));
        REPORTER_ASSERT(reporter, match(groundTruthResult, bruteForce1DResult, 1));

#if WRITE_CSV
        write_as_csv("RectSpecialCase", sigma, rectSpecialCaseResult, kSize);
        write_as_csv("GeneralCase", sigma, generalCaseResult, kSize);
        write_as_csv("GPU", sigma, gpuResult, kSize);
        write_as_csv("GroundTruth2D", sigma, groundTruthResult, kSize);
        write_as_csv("BruteForce1D", sigma, bruteForce1DResult, kSize);
#endif
    }
}

///////////////////////////////////////////////////////////////////////////////////////////

DEF_TEST(BlurAsABlur, reporter) {
    static constexpr auto styles = std::to_array<SkBlurStyle>({
            kNormal_SkBlurStyle,
            kSolid_SkBlurStyle,
            kOuter_SkBlurStyle,
            kInner_SkBlurStyle,
    });
    static constexpr auto sigmas = std::to_array<SkScalar>({
            // values <= 0 should not success for a blur
            -1, 0, 0.5f, 2,
    });

    // Test asABlur for SkBlurMaskFilter
    //
    for (size_t i = 0; i < std::size(styles); ++i) {
        const SkBlurStyle style = styles[i];
        for (size_t j = 0; j < std::size(sigmas); ++j) {
            const SkScalar sigma = sigmas[j];
            for (bool respectCTM : { false, true }) {
                sk_sp<SkMaskFilter> mf(SkMaskFilter::MakeBlur(style, sigma, respectCTM));
                if (nullptr == mf.get()) {
                    REPORTER_ASSERT(reporter, sigma <= 0);
                } else {
                    REPORTER_ASSERT(reporter, sigma > 0);
                    SkMaskFilterBase::BlurRec rec;
                    bool success = as_MFB(mf)->asABlur(&rec);
                    if (respectCTM) {
                        REPORTER_ASSERT(reporter, success);
                        REPORTER_ASSERT(reporter, rec.fSigma == sigma);
                        REPORTER_ASSERT(reporter, rec.fStyle == style);
                    } else {
                        REPORTER_ASSERT(reporter, !success);
                    }

                    const SkRect src = {0, 0, 100, 100};
                    SkRect dst;
                    as_MFB(mf)->computeFastBounds(src, &dst);

                    // This is a very conservative test. With more knowledge, we could
                    // consider more stringent tests.
                    REPORTER_ASSERT(reporter, dst.contains(src));
                }
            }
        }
    }

    // Test asABlur for SkEmbossMaskFilter -- should never succeed
    //
    {
        SkEmbossMaskFilter::Light light = {
            { 1, 1, 1 }, 0, 127, 127
        };
        for (size_t j = 0; j < std::size(sigmas); ++j) {
            const SkScalar sigma = sigmas[j];
            auto mf(SkEmbossMaskFilter::Make(sigma, light));
            if (mf) {
                SkMaskFilterBase::BlurRec rec;
                bool success = as_MFB(mf)->asABlur(&rec);
                REPORTER_ASSERT(reporter, !success);
            }
        }
    }
}

#if defined(SK_GANESH)
// This exercises the problem discovered in crbug.com/570232. The return value from
// SkBlurMask::BoxBlur wasn't being checked in SkBlurMaskFilter.cpp::GrRRectBlurEffect::Create
DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(SmallBoxBlurBug, reporter, ctxInfo, CtsEnforcement::kNever) {
    SkImageInfo info = SkImageInfo::MakeN32Premul(128, 128);
    auto surface(SkSurfaces::RenderTarget(ctxInfo.directContext(), skgpu::Budgeted::kNo, info));
    SkCanvas* canvas = surface->getCanvas();

    SkRect r = SkRect::MakeXYWH(10, 10, 100, 100);
    SkRRect rr = SkRRect::MakeRectXY(r, 10, 10);

    SkPaint p;
    p.setMaskFilter(SkMaskFilter::MakeBlur(kNormal_SkBlurStyle, 0.01f));

    canvas->drawRRect(rr, p);
}
#endif

#if defined(SK_GANESH)
DEF_TEST(BlurredRRectNinePatchComputation, reporter) {
    const SkRect r = SkRect::MakeXYWH(10, 10, 100, 100);
    static const SkScalar kBlurRad = 3.0f;

    bool ninePatchable;
    SkRRect rrectToDraw;
    SkISize size;
    SkScalar rectXs[GrBlurUtils::kBlurRRectMaxDivisions],
             rectYs[GrBlurUtils::kBlurRRectMaxDivisions];
    SkScalar texXs[GrBlurUtils::kBlurRRectMaxDivisions],
             texYs[GrBlurUtils::kBlurRRectMaxDivisions];

    // not nine-patchable
    {
        SkVector radii[4] = { { 100, 100 }, { 0, 0 }, { 100, 100 }, { 0, 0 } };

        SkRRect rr;
        rr.setRectRadii(r, radii);

        ninePatchable = GrBlurUtils::ComputeBlurredRRectParams(rr, rr, kBlurRad, kBlurRad,
                                                                  &rrectToDraw, &size,
                                                                  rectXs, rectYs, texXs, texYs);
        REPORTER_ASSERT(reporter, !ninePatchable);
    }

    // simple circular
    {
        static const SkScalar kCornerRad = 10.0f;
        SkRRect rr;
        rr.setRectXY(r, kCornerRad, kCornerRad);

        ninePatchable = GrBlurUtils::ComputeBlurredRRectParams(rr, rr, kBlurRad, kBlurRad,
                                                                  &rrectToDraw, &size,
                                                                  rectXs, rectYs, texXs, texYs);

        static const SkScalar kAns = 12.0f * kBlurRad + 2.0f * kCornerRad + 1.0f;
        REPORTER_ASSERT(reporter, ninePatchable);
        REPORTER_ASSERT(reporter, SkScalarNearlyEqual(SkIntToScalar(size.fWidth), kAns));
        REPORTER_ASSERT(reporter, SkScalarNearlyEqual(SkIntToScalar(size.fHeight), kAns));
    }

    // simple elliptical
    {
        static const SkScalar kXCornerRad = 2.0f;
        static const SkScalar kYCornerRad = 10.0f;
        SkRRect rr;
        rr.setRectXY(r, kXCornerRad, kYCornerRad);

        ninePatchable = GrBlurUtils::ComputeBlurredRRectParams(rr, rr, kBlurRad, kBlurRad,
                                                                  &rrectToDraw, &size,
                                                                  rectXs, rectYs, texXs, texYs);

        static const SkScalar kXAns = 12.0f * kBlurRad + 2.0f * kXCornerRad + 1.0f;
        static const SkScalar kYAns = 12.0f * kBlurRad + 2.0f * kYCornerRad + 1.0f;

        REPORTER_ASSERT(reporter, ninePatchable);
        REPORTER_ASSERT(reporter, SkScalarNearlyEqual(SkIntToScalar(size.fWidth), kXAns));
        REPORTER_ASSERT(reporter, SkScalarNearlyEqual(SkIntToScalar(size.fHeight), kYAns));
    }
}
#endif

// https://crbugs.com/787712
DEF_TEST(EmbossPerlinCrash, reporter) {
    SkPaint p;

    static constexpr SkEmbossMaskFilter::Light light = {
        { 1, 1, 1 }, 0, 127, 127
    };
    p.setMaskFilter(SkEmbossMaskFilter::Make(1, light));
    p.setShader(SkShaders::MakeFractalNoise(1.0f, 1.0f, 2, 0.0f));

    sk_sp<SkSurface> surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(100, 100));
    surface->getCanvas()->drawPaint(p);
}

///////////////////////////////////////////////////////////////////////////////////////////

DEF_TEST(BlurZeroSigma, reporter) {
    auto surf = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(20, 20));
    SkPaint paint;
    paint.setAntiAlias(true);

    const SkIRect ir = { 5, 5, 15, 15 };
    const SkRect r = SkRect::Make(ir);

    const SkScalar sigmas[] = { 0, SkBits2Float(1) };
    // if sigma is zero (or nearly so), we need to draw correctly (unblurred) and not crash
    // or assert.
    for (auto sigma : sigmas) {
        paint.setMaskFilter(SkMaskFilter::MakeBlur(kNormal_SkBlurStyle, sigma));
        surf->getCanvas()->drawRect(r, paint);

        ToolUtils::PixelIter iter(surf.get());
        SkIPoint  loc;
        while (const SkPMColor* p = (const SkPMColor*)iter.next(&loc)) {
            if (ir.contains(loc.fX, loc.fY)) {
                // inside the rect we draw (opaque black)
                REPORTER_ASSERT(reporter, *p == SkPackARGB32(0xFF, 0, 0, 0));
            } else {
                // outside the rect we didn't draw at all, no blurred edges
                REPORTER_ASSERT(reporter, *p == 0);
            }
        }
    }
}


///////////////////////////////////////////////////////////////////////////////////////////
#if defined(SK_GANESH)
DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(BlurMaskBiggerThanDest,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kApiLevel_T) {
    auto context = ctxInfo.directContext();

    SkImageInfo ii = SkImageInfo::Make(32, 32, kRGBA_8888_SkColorType, kPremul_SkAlphaType);

    sk_sp<SkSurface> dst(SkSurfaces::RenderTarget(context, skgpu::Budgeted::kNo, ii));
    if (!dst) {
        ERRORF(reporter, "Could not create surface for test.");
        return;
    }

    SkPaint p;
    p.setColor(SK_ColorRED);
    p.setMaskFilter(SkMaskFilter::MakeBlur(kNormal_SkBlurStyle, 3));

    SkCanvas* canvas = dst->getCanvas();

    canvas->clear(SK_ColorBLACK);
    canvas->drawCircle(SkPoint::Make(16, 16), 8, p);

    SkBitmap readback;
    SkAssertResult(readback.tryAllocPixels(ii));

    canvas->readPixels(readback, 0, 0);
    REPORTER_ASSERT(reporter, SkColorGetR(readback.getColor(15, 15)) > 128);
    REPORTER_ASSERT(reporter, SkColorGetG(readback.getColor(15, 15)) == 0);
    REPORTER_ASSERT(reporter, SkColorGetB(readback.getColor(15, 15)) == 0);
    REPORTER_ASSERT(reporter, readback.getColor(31, 31) == SK_ColorBLACK);
}

DEF_TEST(zero_blur, reporter) {
    SkBitmap alpha, bitmap;

    SkPaint paint;
    paint.setMaskFilter(SkMaskFilter::MakeBlur(kOuter_SkBlurStyle, 3));
    SkIPoint offset;
    bitmap.extractAlpha(&alpha, &paint, nullptr, &offset);
}

///////////////////////////////////////////////////////////////////////////////////////////

// b/444805331 : Fuzzer created a view matrix that did not preserveRightAngles but could still
// result in a rect, resulting in a rect in a rrect only path.
DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(BlurDegenerateAffineFuzzer,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNever) {
    auto context = ctxInfo.directContext();
    SkImageInfo ii = SkImageInfo::Make(128, 128, kRGBA_8888_SkColorType, kPremul_SkAlphaType);
    sk_sp<SkSurface> surface(SkSurfaces::RenderTarget(context, skgpu::Budgeted::kNo, ii));
    if (!surface) {
        ERRORF(reporter, "Could not create surface.");
        return;
    }
    SkCanvas* canvas = surface->getCanvas();
    canvas->clear(SK_ColorBLACK);

    SkPaint paint;
    paint.setColor(SK_ColorRED);
    // Set respectCTM to false to get past the skgpu::BlurIsEffectivelyIdentity check
    paint.setMaskFilter(SkMaskFilter::MakeBlur(kNormal_SkBlurStyle, 128.0f, /*respectCTM=*/false));

    // Create a degenerate affine matrix [0 tiny 0][tiny 0 0][0 0 1]. This fails
    // preservesRightAngles() because it's degenerate, but its 90-degree rotational structure still
    // passes rectStaysRect().
    const float tiny = .000001f;
    SkMatrix matrix = SkMatrix::MakeAll(0.f,  tiny, 0.f,
                                        tiny, 0.f,  0.f,
                                        0.f,  0.f,  1.f);

    // Verify our matrix has the magic properties
    REPORTER_ASSERT(reporter, !matrix.preservesRightAngles());
    REPORTER_ASSERT(reporter, matrix.rectStaysRect());

    canvas->concat(matrix);
    canvas->drawRect(SkRect::MakeWH(100.f, 100.f), paint);
    context->flushAndSubmit();  // The test passes if no assertions are hit
}

// Concave L-shape with a quarter-side notch so direct_filter_mask declines analytic RRect/rect
// fast paths even when large translations quantize float32 coordinates to 8px steps
static SkPath notched_rect(float left, float size, bool isVolatile) {
    float notch = size * 0.25f;
    float right = left + size;
    return SkPathBuilder()
            .moveTo(left, left + notch)
            .lineTo(left + notch, left + notch)
            .lineTo(left + notch, left)
            .lineTo(right, left)
            .lineTo(right, right)
            .lineTo(left, right)
            .close()
            .setIsVolatile(isVolatile)
            .detach();
}

// Two tiny corner triangles: same mask bounds as notched_rect(2, end - 2) but zero interior
static SkPath corner_triangles(float end) {
    return SkPathBuilder()
            .moveTo(2.f, 2.f)
            .lineTo(2.5f, 2.f)
            .lineTo(2.f, 2.5f)
            .close()
            .moveTo(end, end)
            .lineTo(end - 0.5f, end)
            .lineTo(end, end - 0.5f)
            .close()
            .setIsVolatile(true)
            .detach();
}

// Populates the approx-fit A8 blur mask scratch textures (64x64 for SW, 128x128 for HW) with full
// or zero coverage along the right and bottom edges before a smaller draw reuses them
static void populate_scratch_blur_mask(GrDirectContext* dContext,
                                       SkSurface* surface,
                                       int seedShapeSize,
                                       float sigma,
                                       bool fullCoverage) {
    SkPath path = fullCoverage ? notched_rect(2.f, seedShapeSize, true)
                               : corner_triangles(2.f + seedShapeSize);
    SkPaint paint;
    paint.setAntiAlias(true);
    paint.setColor(SK_ColorWHITE);
    paint.setMaskFilter(SkMaskFilter::MakeBlur(kNormal_SkBlurStyle, sigma));
    surface->getCanvas()->drawPath(path, paint);
    dContext->flushAndSubmit(GrSyncCpu::kYes);
}

static std::vector<uint32_t> draw_clipped_blurred_path(skiatest::Reporter* reporter,
                                                       SkSurface* surface,
                                                       int left,
                                                       int clipSize,
                                                       float sigma,
                                                       float scale,
                                                       float translate) {
    SkCanvas* canvas = surface->getCanvas();
    canvas->clear(SK_ColorTRANSPARENT);
    canvas->save();
    // Clip inside the path so integer maskBounds edges do not snap to the path's quantized float
    // grid under large translations
    canvas->clipIRect(SkIRect::MakeXYWH(left, left, clipSize, clipSize));
    canvas->concat(SkMatrix::Scale(scale, scale).preTranslate(translate, translate));

    SkPaint paint;
    paint.setAntiAlias(true);
    paint.setColor(SK_ColorWHITE);
    paint.setMaskFilter(SkMaskFilter::MakeBlur(kNormal_SkBlurStyle, sigma / scale));
    canvas->drawPath(notched_rect((left - 4) / scale - translate, (clipSize + 8) / scale, true),
                     paint);
    canvas->restore();

    SkImageInfo info = surface->imageInfo().makeColorType(kRGBA_8888_SkColorType);
    std::vector<uint32_t> pixels(info.width() * info.height());
    bool ok = surface->readPixels(info, pixels.data(), info.minRowBytes(), 0, 0);
    REPORTER_ASSERT(reporter, ok);
    return pixels;
}

struct BlurMaskBucketCase {
    const char* fLabel;
    int fSeedShapeSize;
    int fClipSize;
};

// Draws the same clipped blurred path after populating the reused approx-fit mask texture with
// full and with zero coverage; the two renders must match and keep a fully covered interior
static void check_mask_subset_clamp(skiatest::Reporter* reporter,
                                    GrDirectContext* dContext,
                                    SkSurface* surface,
                                    const BlurMaskBucketCase& mc,
                                    float scale,
                                    float translate,
                                    int left) {
    // Sigma 0.65 (radius 2, 5x5 <= 28 samples) uses single-pass 2D Gaussian on HW while maskSDC is
    // still live, so the blurred output lands in a second uncleared 128x128 scratch texture
    static constexpr float kSigma = 0.65f;
    std::array<std::vector<uint32_t>, 2> results;
    for (int prior = 0; prior < 2; ++prior) {
        dContext->freeGpuResources();
        populate_scratch_blur_mask(dContext, surface, mc.fSeedShapeSize, kSigma, prior == 1);
        results[prior] = draw_clipped_blurred_path(
                reporter, surface, left, mc.fClipSize, kSigma, scale, translate);
    }
    SkString label =
            SkStringPrintf("%s scale=%g translate=%g left=%d", mc.fLabel, scale, translate, left);
    int center = left + mc.fClipSize / 2;
    uint32_t interior = results[0][center * surface->width() + center];
    REPORTER_ASSERT(reporter,
                    interior == 0xFFFFFFFF,
                    "%s: interior pixel 0x%08x != 0xFFFFFFFF",
                    label.c_str(),
                    interior);
    int diffs = 0;
    for (size_t i = 0; i < results[0].size(); ++i) {
        diffs += results[0][i] != results[1][i];
    }
    REPORTER_ASSERT(reporter,
                    diffs == 0,
                    "%s: %d pixels depend on texels past mask subset",
                    label.c_str(),
                    diffs);
}

// Contract: uncached CPU and GPU blur masks sit in approx-fit scratch textures with prior texels
// past maskBounds; under large cancelled translations, rendered pixels must clamp to the subset
DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(GrBlurUtils_HugeTranslateStaysInMaskSubset,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNever) {
    GrDirectContext* dContext = ctxInfo.directContext();
    if (dContext->supportsProtectedContent()) {
        return;
    }
    static constexpr int kSurfaceSize = 128;
    SkImageInfo ii = SkImageInfo::Make(
            kSurfaceSize, kSurfaceSize, kRGBA_8888_SkColorType, kPremul_SkAlphaType);
    sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(dContext, skgpu::Budgeted::kNo, ii);
    if (!surface) {
        ERRORF(reporter, "Could not create surface.");
        return;
    }

    // Unclipped shape size is fClipSize + 8: 48px stays <= 64px (CPU mask in 64x64 bucket); 98px
    // exceeds 64px (GPU mask in 128x128 bucket). Zero translate and unit scale are exact controls
    static constexpr std::array<BlurMaskBucketCase, 2> kCases = {{
            {"sw", 58, 40},
            {"hw", 118, 90},
    }};
    static constexpr std::array<float, 2> kScales = {1.f, 1.25f};
    static constexpr std::array<float, 3> kTranslates = {0.f, 3e7f, 1e8f};

    for (const BlurMaskBucketCase& mc : kCases) {
        for (float scale : kScales) {
            for (float translate : kTranslates) {
                for (int left : {5, 11}) {
                    check_mask_subset_clamp(
                            reporter, dContext, surface.get(), mc, scale, translate, left);
                }
            }
        }
    }
}

class CountingPersistentCache : public GrContextOptions::PersistentCache {
public:
    sk_sp<SkData> load(const SkData&) override { return nullptr; }
    void store(const SkData&, const SkData&, const SkString&) override { ++fStores; }
    int resetStores() { return std::exchange(fStores, 0); }

private:
    int fStores = 0;
};

static CountingPersistentCache& shader_store_counter() {
    static SkNoDestructor<CountingPersistentCache> cache;
    return *cache;
}

static void count_sksl_stores(GrContextOptions* options) {
    options->fPersistentCache = &shader_store_counter();
    options->fShaderCacheStrategy = GrContextOptions::ShaderCacheStrategy::kSkSL;
    // Keeps SoftwarePathRenderer from caching its own path mask next to the blur mask
    options->fAllowPathMaskCaching = false;
}

struct CachedBlurMaskCase {
    const char* fLabel;
    int fShapeSize;
    int fMaskSide;
    int fApproxSide;
    GrRenderable fRenderable;
};

static size_t alpha_mask_bytes_per_pixel(GrDirectContext* dContext, GrRenderable renderable) {
    GrBackendFormat format = dContext->defaultBackendFormat(kAlpha_8_SkColorType, renderable);
    if (!format.isValid()) {
        format = dContext->defaultBackendFormat(kRGBA_8888_SkColorType, renderable);
    }
    return GrBackendFormatBytesPerPixel(format);
}

// Contract: cached GPU (> 64px) and CPU (<= 64px) blur masks use exact-fit lazy and backing
// textures, allocating exact mask bytes and reusing the first-draw shader on cache hits
DEF_GANESH_TEST_FOR_CONTEXTS(GrBlurUtils_CachedMasksAreExactFit,
                             skgpu::IsRenderingContext,
                             reporter,
                             ctxInfo,
                             count_sksl_stores,
                             CtsEnforcement::kNever) {
    GrDirectContext* dContext = ctxInfo.directContext();
    if (dContext->supportsProtectedContent()) {
        return;
    }
    static constexpr int kSurfaceSize = 128;
    SkImageInfo ii = SkImageInfo::Make(
            kSurfaceSize, kSurfaceSize, kRGBA_8888_SkColorType, kPremul_SkAlphaType);
    sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(dContext, skgpu::Budgeted::kNo, ii);
    if (!surface) {
        ERRORF(reporter, "Could not create surface.");
        return;
    }

    static constexpr float kSigma = 1.f;
    int blurRadius = SkScalarCeilToInt(3 * kSigma);
    // Run "hw" first on the fresh context so an uninstantiated kApprox lazyView cannot hide behind
    // an exact-fit coverage shader already cached in the runtime program cache by "sw". The "hw"
    // shape stays above SmallPathRenderer's 73px limit so no path atlas joins the cache delta
    const std::array<CachedBlurMaskCase, 2> cases = {{
            {"hw", 76, 76 + 2 * blurRadius, 128, GrRenderable::kYes},
            {"sw", 33, 33 + 2 * blurRadius, 64, GrRenderable::kNo},
    }};

    SkCanvas* canvas = surface->getCanvas();
    SkPaint plainPaint;
    plainPaint.setAntiAlias(true);
    plainPaint.setColor(SK_ColorWHITE);

    SkPaint blurPaint = plainPaint;
    blurPaint.setMaskFilter(SkMaskFilter::MakeBlur(kNormal_SkBlurStyle, kSigma));

    for (const CachedBlurMaskCase& mc : cases) {
        dContext->freeGpuResources();
        canvas->clear(SK_ColorTRANSPARENT);
        if (mc.fRenderable == GrRenderable::kYes) {
            // Warm up GPU path-renderer buffers so the cache delta isolates the HW blur mask
            canvas->drawPath(notched_rect(4.f, mc.fShapeSize, /*isVolatile=*/true), plainPaint);
        }
        dContext->flushAndSubmit(GrSyncCpu::kYes);
        dContext->purgeUnlockedResources(GrPurgeResourceOptions::kScratchResourcesOnly);
        size_t baseBytes = 0;
        dContext->getResourceCacheUsage(nullptr, &baseBytes);

        SkPath path = notched_rect(4.f, mc.fShapeSize, /*isVolatile=*/false);
        shader_store_counter().resetStores();
        canvas->clear(SK_ColorTRANSPARENT);
        canvas->drawPath(path, blurPaint);
        dContext->flushAndSubmit(GrSyncCpu::kYes);
        int missShaderStores = shader_store_counter().resetStores();
        // The first blur on a fresh context must compile, or the hit check below proves nothing
        if (mc.fRenderable == GrRenderable::kYes) {
            REPORTER_ASSERT(reporter,
                            missShaderStores > 0,
                            "%s: %d shaders compiled on cache miss",
                            mc.fLabel,
                            missShaderStores);
        }

        canvas->clear(SK_ColorTRANSPARENT);
        canvas->drawPath(path, blurPaint);
        dContext->flushAndSubmit(GrSyncCpu::kYes);
        int hitShaderStores = shader_store_counter().resetStores();
        REPORTER_ASSERT(reporter,
                        hitShaderStores == 0,
                        "%s: %d shaders compiled on cache hit",
                        mc.fLabel,
                        hitShaderStores);

        dContext->purgeUnlockedResources(GrPurgeResourceOptions::kScratchResourcesOnly);
        size_t afterBytes = 0;
        dContext->getResourceCacheUsage(nullptr, &afterBytes);
        size_t maskBytes = afterBytes > baseBytes ? afterBytes - baseBytes : 0;
        size_t bpp = alpha_mask_bytes_per_pixel(dContext, mc.fRenderable);
        size_t exactBytes = static_cast<size_t>(mc.fMaskSide) * mc.fMaskSide * bpp;
        size_t approxBytes = static_cast<size_t>(mc.fApproxSide) * mc.fApproxSide * bpp;
        // Vulkan retains a small active uniform buffer (< 1 KB) in budgeted bytes across flushes
        size_t maxExactBytes = exactBytes + (approxBytes - exactBytes) / 2;
        REPORTER_ASSERT(reporter,
                        maskBytes >= exactBytes && maskBytes < maxExactBytes,
                        "%s: cached mask bytes %zu not in [%zu, %zu) (approx %zu)",
                        mc.fLabel,
                        maskBytes,
                        exactBytes,
                        maxExactBytes,
                        approxBytes);
    }
}
#endif

///////////////////////////////////////////////////////////////////////////////////////////

#if defined(SK_GRAPHITE)

// Reproducing integer overflow in https://g-issues.skia.org/issues/413427423
DEF_GRAPHITE_TEST_FOR_RENDERING_CONTEXTS(BlurPointCircle,
                                         reporter,
                                         context,
                                         CtsEnforcement::kNever) {
    using namespace skgpu::graphite;
    SkImageInfo ii = SkImageInfo::Make(SkISize::Make(1, 1),
                                       SkColorType::kRGBA_8888_SkColorType,
                                       SkAlphaType::kPremul_SkAlphaType);
    std::unique_ptr<Recorder> recorder = context->makeRecorder();
    sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(recorder.get(), ii);
    SkCanvas* canvas = surface->getCanvas();

    SkPaint paint;
    paint.setMaskFilter(SkMaskFilter::MakeBlur(kNormal_SkBlurStyle, 5.f, /*respectCTM=*/false));

    canvas->concat(SkMatrix::MakeAll(0.000256608007f, 0.f, 0.f,
                                     0.f, 0.000256608007f, 0.f,
                                     0.f, 0.f, 1.f));
    canvas->drawArc(SkRect::MakeLTRB(-1, -1, 1, 1), 0.f, 360.f, false, paint);

    (void) recorder->snap();
}

#endif // SK_GRAPHITE

DEF_TEST(blur_b508075339, reporter) {
    // This test verifies that eval_blur_passes correctly handles a specific edge case where
    // the source and destination bounds do not intersect on the axis being processed.
    //
    // The parameters are chosen to create the following scenario:
    // 1. A very small sigmaX (0.390625f) evaluates to a 1D blur window of 1 on the X-axis
    //    (when SK_AVOID_SLOW_RASTER_PIPELINE_BLURS is active). A window of 1 causes the
    //    blur engine to skip the X-pass entirely.
    // 2. A large negative offsetX (-65.618912f) shifts the source image completely off the
    //    left side of the 64x64 canvas.
    // 3. Despite being off-canvas, the blur radius expands the transparent pixels just enough
    //    that they touch the canvas boundary. This triggers padding logic (makePixelOutset)
    //    that slightly expands the destination bounds relative to the source.
    //
    // Historically, skipping the X-pass combined with this artificial bounds padding meant
    // that the starting X-coordinate for the Y-pass (loopStart) could be greater than the
    // source image width.
    constexpr int kCanvasSize = 64;
    constexpr float sigmaX = 0.390625f;
    constexpr float sigmaY = 99.609375f;
    constexpr float offsetX = -65.618912f;
    constexpr float offsetY = -99.999985f;

    auto inner = SkImageFilters::Offset(offsetX, offsetY, nullptr);
    auto filter = SkImageFilters::Blur(sigmaX, sigmaY, std::move(inner));

    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(kCanvasSize, kCanvasSize));
    REPORTER_ASSERT(reporter, surface);
    SkCanvas* canvas = surface->getCanvas();

    SkPaint paint;
    paint.setImageFilter(std::move(filter));

    // This drawRect triggers the image filter graph evaluation. The test passes if it
    // completes without triggering an SkASSERT in SkBitmap::getAddr.
    canvas->drawRect(SkRect::MakeWH(kCanvasSize, kCanvasSize), paint);
}

struct PrepareDestinationCase {
    SkIRect src;
    int radius;
    SkIRect expected;
};

static void check_prepare_destination(skiatest::Reporter* reporter,
                                      SkSpan<const PrepareDestinationCase> cases) {
    for (size_t i = 0; i < cases.size(); ++i) {
        const PrepareDestinationCase& c = cases[i];
        uint32_t srcRowBytes = c.src.isEmpty() ? 0 : SkToU32(c.src.width());
        SkMask src(nullptr, c.src, srcRowBytes, SkMask::kA8_Format);
        SkMaskBuilder dst = SkMaskBuilder::PrepareDestination(c.radius, c.radius, src);
        const SkIRect& b = dst.fBounds;
        const SkIRect& e = c.expected;
        REPORTER_ASSERT(reporter,
                        b == e,
                        "case %zu: got [%d %d %d %d], expected [%d %d %d %d]",
                        i,
                        b.fLeft,
                        b.fTop,
                        b.fRight,
                        b.fBottom,
                        e.fLeft,
                        e.fTop,
                        e.fRight,
                        e.fBottom);
        const int64_t width = b.width64();
        REPORTER_ASSERT(reporter,
                        int64_t{dst.fRowBytes} == width,
                        "case %zu: rowBytes %u, width %lld",
                        i,
                        dst.fRowBytes,
                        static_cast<long long>(width));
    }
}

// PrepareDestination grows src bounds by the radius on each side with rowBytes == width, or
// returns empty bounds when an edge does not fit in int32 (no saturation near INT32_MAX/MIN)
DEF_TEST(BlurMaskPrepareDestinationBounds, reporter) {
    constexpr int kMax = SK_MaxS32;
    constexpr int kMin = SK_MinS32;
    const auto cases = std::to_array<PrepareDestinationCase>({
            {{10, 20, 30, 40}, 2, {8, 18, 32, 42}},
            // Grown bounds fit in int32, but the old code overflowed fRight when it offset [0, w]
            // by src.fLeft before subtracting the radius
            {{kMax - 100, 0, kMax - 30, 10}, 20, {kMax - 120, -20, kMax - 10, 30}},
            {{kMax - 10, 0, kMax, 10}, 20, SkIRect::MakeEmpty()},
            {{kMin, 0, kMin + 10, 10}, 20, SkIRect::MakeEmpty()},
            // Empty or inverted src builds nothing although no edge overflows
            {{0, 0, 0, 10}, 2, SkIRect::MakeEmpty()},
            {{0, 0, -5, 10}, 10, SkIRect::MakeEmpty()},
    });
    check_prepare_destination(reporter, cases);
#ifndef SK_DEBUG
    // A debug assert rejects a negative radius; release must still return an empty mask
    const auto releaseOnlyCases = std::to_array<PrepareDestinationCase>({
            {{0, 0, 10, 10}, -2, SkIRect::MakeEmpty()},
    });
    check_prepare_destination(reporter, releaseOnlyCases);
#endif
}

// Public API path that hands PrepareDestination an empty src (inner-style emboss on a zero-width
// rect), so PrepareDestination must reject an empty src instead of asserting on it
DEF_TEST(EmbossFastBoundsZeroWidthRect, reporter) {
    static constexpr SkEmbossMaskFilter::Light kLight = {{1, 1, 1}, 0, 127, 127};
    SkPaint paint;
    paint.setMaskFilter(SkEmbossMaskFilter::Make(2, kLight));
    const SkRect src = SkRect::MakeLTRB(10, 10, 10, 50);
    SkRect storage;
    const SkRect& bounds = paint.computeFastBounds(src, &storage);
    REPORTER_ASSERT(reporter,
                    bounds == src,
                    "got [%g %g %g %g]",
                    bounds.fLeft,
                    bounds.fTop,
                    bounds.fRight,
                    bounds.fBottom);
}

static SkBitmap reference_blur_1d(const SkBitmap& src,
                                  const SkIRect& srcBounds,
                                  const SkIRect& dstBounds,
                                  float sigma,
                                  bool horizontal) {
    const int bpp = src.info().bytesPerPixel();
    const int radius = SkBlurEngine::SigmaToRadius(sigma);
    const int window = 2 * radius + 1;
    SkBitmap out;
    out.allocPixels(src.info().makeWH(dstBounds.width(), dstBounds.height()));
    out.eraseColor(SK_ColorTRANSPARENT);
    skia_private::STArray<16, float> kernel;
    kernel.push_back_n(window, 0.f);
    SkShaderBlurAlgorithm::Compute1DBlurKernel(sigma, radius, kernel);
    for (int dstY = 0; dstY < dstBounds.height(); ++dstY) {
        const int worldY = dstBounds.top() + dstY;
        if (horizontal && (worldY < srcBounds.top() || worldY >= srcBounds.bottom())) {
            continue;
        }
        for (int dstX = 0; dstX < dstBounds.width(); ++dstX) {
            const int worldX = dstBounds.left() + dstX;
            if (!horizontal && (worldX < srcBounds.left() || worldX >= srcBounds.right())) {
                continue;
            }
            auto* dstPx = static_cast<uint8_t*>(out.getAddr(dstX, dstY));
            for (int channel = 0; channel < bpp; ++channel) {
                float sum = 0.f;
                for (int i = 0; i < window; ++i) {
                    const int srcX = horizontal ? (worldX - radius + i) : worldX;
                    const int srcY = horizontal ? worldY : (worldY - radius + i);
                    if (srcBounds.contains(srcX, srcY)) {
                        const auto* srcPx = static_cast<const uint8_t*>(
                                src.getAddr(srcX - srcBounds.left(), srcY - srcBounds.top()));
                        const float sample = static_cast<float>(srcPx[channel]) * (1 / 255.0f);
                        sum += sample * kernel[i];
                    }
                }
                dstPx[channel] = static_cast<uint8_t>(SkTPin(sum * 255.f + 0.5f, 0.f, 255.f));
            }
        }
    }
    return out;
}

// Verify RasterBlurEngine's GaussianPass matches a direct separable float convolution within 1 LSB
// (allowing FMA contraction differences across compilers) across Alpha_8 and RGBA_8888, windows
// 3..13 (up to kMaxSigma), and all src/dst overlap cases.
DEF_TEST(BlurEngine_RasterGaussianPass, reporter) {
    const SkBlurEngine* engine = SkBlurEngine::GetRasterBlurEngine();

    auto checkColorType = [&](SkColorType colorType) {
        skiatest::ReporterContext colorTypeCtx(
                reporter, SkStringPrintf("colorType=%d", static_cast<int>(colorType)));
        constexpr int kWidth = 23;
        constexpr int kHeight = 19;
        SkBitmap src;
        src.allocPixels(SkImageInfo::Make(kWidth, kHeight, colorType, kPremul_SkAlphaType));
        const int bpp = src.info().bytesPerPixel();
        for (int y = 0; y < kHeight; ++y) {
            for (int x = 0; x < kWidth; ++x) {
                auto* px = static_cast<uint8_t*>(src.getAddr(x, y));
                for (int channel = 0; channel < bpp; ++channel) {
                    px[channel] = static_cast<uint8_t>(
                            (x * 37 + y * 53 + channel * 97 + x * y * 7) & 0xFF);
                }
            }
        }
        src.setImmutable();
        const SkIRect srcBounds = SkIRect::MakeWH(kWidth, kHeight);
        auto input = SkSpecialImages::MakeFromRaster(srcBounds, src, SkSurfaceProps{});
        static constexpr auto kSigmas = std::to_array<SkSize>({{0.04f, 0.04f},
                                                               {0.5f, 0.5f},
                                                               {1.0f, 1.0f},
                                                               {1.3f, 1.3f},
                                                               {1.5f, 1.5f},
                                                               {1.9999f, 1.9999f},
                                                               {1.5f, 0.f},
                                                               {0.f, 1.9999f}});
        // Offset +2 exercises both full drain (sigma=0.04, r=1) and non-zero partial survival
        // through the no-src/no-dst segment (sigma=1.0..1.9999, r=3..6).
        const auto dstRects = std::to_array<SkIRect>({
                srcBounds,
                srcBounds.makeInset(4, 3),
                srcBounds.makeOutset(5, 4),
                SkIRect::MakeXYWH(srcBounds.right() + 2, 0, 8, 8),
        });
        for (SkSize sigma : kSigmas) {
            skiatest::ReporterContext sigmaCtx(
                    reporter, SkStringPrintf("sigma=(%g,%g)", sigma.width(), sigma.height()));
            const auto* algorithm = engine->findAlgorithm(sigma, colorType);
            REPORTER_ASSERT(reporter, algorithm != nullptr);
            if (!algorithm) {
                continue;
            }
            for (const SkIRect& dstBounds : dstRects) {
                skiatest::ReporterContext dstCtx(reporter,
                                                 SkStringPrintf("dst=[%d,%d,%d,%d]",
                                                                dstBounds.left(),
                                                                dstBounds.top(),
                                                                dstBounds.right(),
                                                                dstBounds.bottom()));
                auto result =
                        algorithm->blur(sigma, input, srcBounds, SkTileMode::kDecal, dstBounds);
                SkBitmap actual;
                const bool ok = result && SkSpecialImages::AsBitmap(result.get(), &actual);
                REPORTER_ASSERT(reporter, ok);
                if (!ok) {
                    continue;
                }
                const int radiusX = SkBlurEngine::SigmaToRadius(sigma.width());
                const int radiusY = SkBlurEngine::SigmaToRadius(sigma.height());
                SkBitmap expected;
                if (radiusX > 0 && radiusY > 0) {
                    const SkIRect midBounds = dstBounds.makeOutset(0, radiusY);
                    expected = reference_blur_1d(
                            reference_blur_1d(src, srcBounds, midBounds, sigma.width(), true),
                            midBounds,
                            dstBounds,
                            sigma.height(),
                            false);
                } else {
                    expected = reference_blur_1d(src,
                                                 srcBounds,
                                                 dstBounds,
                                                 radiusX > 0 ? sigma.width() : sigma.height(),
                                                 radiusX > 0);
                }
                static constexpr int kTolerance = 1;
                int maxDiff = 0;
                const bool dimsMatch = actual.dimensions() == expected.dimensions();
                if (dimsMatch) {
                    for (int y = 0; y < expected.height(); ++y) {
                        const auto* actualRow = static_cast<const uint8_t*>(actual.getAddr(0, y));
                        const auto* expectedRow =
                                static_cast<const uint8_t*>(expected.getAddr(0, y));
                        for (int i = 0; i < expected.width() * bpp; ++i) {
                            const int diff = std::abs(static_cast<int>(actualRow[i]) -
                                                      static_cast<int>(expectedRow[i]));
                            maxDiff = std::max(maxDiff, diff);
                        }
                    }
                }
                REPORTER_ASSERT(
                        reporter, dimsMatch && maxDiff <= kTolerance, "maxDiff=%d", maxDiff);
            }
        }
    };

    checkColorType(kAlpha_8_SkColorType);
#if !defined(SK_AVOID_SLOW_RASTER_PIPELINE_BLURS)
    checkColorType(kRGBA_8888_SkColorType);
#endif
}
