/*
 * Copyright 2017 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkAlphaType.h"
#include "include/core/SkBitmap.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkColorType.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkMatrix.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPath.h"
#include "include/core/SkPathBuilder.h"
#include "include/core/SkPathTypes.h"
#include "include/core/SkPoint.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkScalar.h"
#include "include/core/SkShader.h"
#include "include/core/SkString.h"
#include "include/core/SkStrokeRec.h"
#include "include/core/SkSurface.h"
#include "include/core/SkSurfaceProps.h"
#include "include/core/SkTileMode.h"
#include "include/core/SkTypes.h"
#include "include/effects/SkGradient.h"
#include "include/gpu/GpuTypes.h"
#include "include/gpu/ganesh/GrContextOptions.h"
#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/ganesh/GrTypes.h"
#include "include/gpu/ganesh/SkSurfaceGanesh.h"
#include "include/private/gpu/ganesh/GrTypesPriv.h"
#include "src/core/SkColorData.h"
#include "src/gpu/SkBackingFit.h"
#include "src/gpu/ganesh/GrCaps.h"
#include "src/gpu/ganesh/GrDirectContextPriv.h"
#include "src/gpu/ganesh/GrFragmentProcessor.h"
#include "src/gpu/ganesh/GrPaint.h"
#include "src/gpu/ganesh/GrStyle.h"
#include "src/gpu/ganesh/SurfaceDrawContext.h"
#include "src/gpu/ganesh/ops/OpsTask.h"
#include "tests/CtsEnforcement.h"
#include "tests/Test.h"
#include "tools/gpu/ContextType.h"

#include <initializer_list>
#include <memory>
#include <optional>
#include <utility>

static void only_allow_default(GrContextOptions* options) {
    options->fGpuPathRenderers = GpuPathRenderers::kNone;
}

static SkBitmap read_back(GrDirectContext* dContext,
                          skgpu::ganesh::SurfaceDrawContext* sdc,
                          int width,
                          int height) {
    SkImageInfo dstII = SkImageInfo::MakeN32Premul(width, height);

    SkBitmap bm;
    bm.allocPixels(dstII);

    sdc->readPixels(dContext, bm.pixmap(), {0, 0});

    return bm;
}

static SkPath make_path(const SkRect& outer, int inset, SkPathFillType fill) {
    return SkPathBuilder(fill)
           .addRect(outer, SkPathDirection::kCW)
           .addRect(outer.makeInset(inset, inset), SkPathDirection::kCCW)
           .detach();
}


static const int kBigSize = 64; // This should be a power of 2
static const int kPad = 3;

// From crbug.com/769898:
//   create an approx fit render target context that will have extra space (i.e., npot)
//   draw an inverse wound concave path into it - forcing use of the stencil-using path renderer
//   throw the RTC away so the backing GrSurface/GrStencilBuffer can be reused
//   create a new render target context that will reuse the prior GrSurface
//   draw a normally wound concave path that touches outside of the approx fit RTC's content rect
//
// When the bug manifests the DefaultPathRenderer/GrMSAAPathRenderer is/was leaving the stencil
// buffer outside of the first content rect in a bad state and the second draw would be incorrect.

static void run_test(GrDirectContext* dContext, skiatest::Reporter* reporter) {
    SkPath invPath = make_path(SkRect::MakeXYWH(0, 0, kBigSize, kBigSize),
                               kBigSize/2-1, SkPathFillType::kInverseWinding);
    SkPath path = make_path(SkRect::MakeXYWH(0, 0, kBigSize, kBigSize),
                            kPad, SkPathFillType::kWinding);

    GrStyle style(SkStrokeRec::kFill_InitStyle);

    {
        auto sdc = skgpu::ganesh::SurfaceDrawContext::Make(dContext,
                                                           GrColorType::kRGBA_8888,
                                                           nullptr,
                                                           SkBackingFit::kApprox,
                                                           {kBigSize / 2 + 1, kBigSize / 2 + 1},
                                                           SkSurfaceProps(),
                                                           /*label=*/{});

        sdc->clear(SK_PMColor4fBLACK);

        GrPaint paint;

        const SkPMColor4f color = { 1.0f, 0.0f, 0.0f, 1.0f };
        auto fp = GrFragmentProcessor::MakeColor(color);
        paint.setColorFragmentProcessor(std::move(fp));

        sdc->drawPath(nullptr, std::move(paint), GrAA::kNo, SkMatrix::I(), invPath, style);

        GrDirectContext::FlushResult result = dContext->priv().flushSurface(sdc->asSurfaceProxy());
        REPORTER_ASSERT(reporter, result.fSuccess);
    }

    {
        auto sdc = skgpu::ganesh::SurfaceDrawContext::Make(dContext,
                                                           GrColorType::kRGBA_8888,
                                                           nullptr,
                                                           SkBackingFit::kExact,
                                                           {kBigSize, kBigSize},
                                                           SkSurfaceProps(),
                                                           /*label=*/{});

        sdc->clear(SK_PMColor4fBLACK);

        GrPaint paint;

        const SkPMColor4f color = { 0.0f, 1.0f, 0.0f, 1.0f };
        auto fp = GrFragmentProcessor::MakeColor(color);
        paint.setColorFragmentProcessor(std::move(fp));

        sdc->drawPath(nullptr, std::move(paint), GrAA::kNo,
                      SkMatrix::I(), path, style);

        SkBitmap bm = read_back(dContext, sdc.get(), kBigSize, kBigSize);

        bool correct = true;
        for (int y = kBigSize/2+1; y < kBigSize-kPad-1 && correct; ++y) {
            for (int x = kPad+1; x < kBigSize-kPad-1 && correct; ++x) {
                correct = bm.getColor(x, y) == SK_ColorBLACK;
                REPORTER_ASSERT(reporter, correct);
            }
        }
    }
}

DEF_GANESH_TEST_FOR_CONTEXTS(DefaultPathRendererTest,
                             skgpu::IsRenderingContext,
                             reporter,
                             ctxInfo,
                             only_allow_default,
                             CtsEnforcement::kApiLevel_T) {
    auto ctx = ctxInfo.directContext();

    run_test(ctx, reporter);
}

static std::unique_ptr<skgpu::ganesh::SurfaceDrawContext> draw_two_pass_pair(
        GrDirectContext* ctx, skiatest::Reporter* reporter, int sampleCnt,
        const SkPath& first, const SkPath& second, bool expectMerged) {
    auto sdc = skgpu::ganesh::SurfaceDrawContext::Make(
            ctx, GrColorType::kRGBA_8888, nullptr, SkBackingFit::kExact, {kBigSize, kBigSize},
            SkSurfaceProps(), /*label=*/{}, sampleCnt, skgpu::Mipmapped::kNo,
            skgpu::Protected::kNo, kTopLeft_GrSurfaceOrigin);
    REPORTER_ASSERT(reporter, sdc);
    if (!sdc) {
        return nullptr;
    }
    sdc->clear(SK_PMColor4fBLACK);

    auto opCount = [&]() {
        auto* opsTask = sdc->testingOnly_PeekLastOpsTask();
        return opsTask ? opsTask->numOpChains() : 0;
    };
    const GrAA aa = sampleCnt > 1 ? GrAA::kYes : GrAA::kNo;
    const GrStyle fillStyle(SkStrokeRec::kFill_InitStyle);
    constexpr SkPMColor4f kGreen = {0.0f, 1.0f, 0.0f, 1.0f};
    auto draw = [&](const SkPath& path) {
        GrPaint paint;
        paint.setColor4f(kGreen);
        sdc->drawPath(nullptr, std::move(paint), aa, SkMatrix::I(), path, fillStyle);
    };

    const int expectedFirstOpCount =
            1 + (ctx->priv().caps()->performStencilClearsAsDraws() ? 1 : 0);
    const int baseOpCount = opCount();
    draw(first);
    const int afterFirstOpCount = opCount();
    REPORTER_ASSERT(reporter, afterFirstOpCount == baseOpCount + expectedFirstOpCount);
    draw(second);
    REPORTER_ASSERT(reporter, opCount() == afterFirstOpCount + (expectMerged ? 0 : 1));
    return sdc;
}

DEF_GANESH_TEST_FOR_CONTEXTS(DefaultPathRenderer_CombineTwoPass,
                             skgpu::IsRenderingContext,
                             reporter,
                             ctxInfo,
                             only_allow_default,
                             CtsEnforcement::kNextRelease) {
    GrDirectContext* ctx = ctxInfo.directContext();
    if (ctx->supportsProtectedContent() || ctx->priv().caps()->avoidStencilBuffers()) {
        return;
    }

    const int maxSampleCnt = ctx->maxSurfaceSampleCountForColorType(kRGBA_8888_SkColorType);
    for (const int sampleCnt : {1, 4}) {
        skiatest::ReporterContext sampleCtx(reporter, SkStringPrintf("sampleCnt=%d", sampleCnt));
        if (sampleCnt > maxSampleCnt) {
            REPORTER_ASSERT(reporter, sampleCnt > 1);
            continue;
        }

        // Disjoint same-color, same-matrix two-pass fills merge into one op and render cleanly.
        for (const SkPathFillType fill : {SkPathFillType::kWinding, SkPathFillType::kEvenOdd}) {
            const char* fillName = fill == SkPathFillType::kWinding ? "winding" : "evenodd";
            skiatest::ReporterContext fillCtx(reporter, SkStringPrintf("fill=%s", fillName));
            const SkPath left = make_path(SkRect::MakeLTRB(4, 4, 24, 24), 6, fill);
            const SkPath right = make_path(SkRect::MakeLTRB(36, 4, 56, 24), 6, fill);
            if (auto sdc = draw_two_pass_pair(ctx, reporter, sampleCnt, left, right,
                                              /*expectMerged=*/true)) {
                const SkBitmap bm = read_back(ctx, sdc.get(), kBigSize, kBigSize);
                REPORTER_ASSERT(reporter, bm.getColor(6, 6) == SK_ColorGREEN);    // left wall
                REPORTER_ASSERT(reporter, bm.getColor(14, 14) == SK_ColorBLACK);  // left hole
                REPORTER_ASSERT(reporter, bm.getColor(30, 14) == SK_ColorBLACK);  // gap
                REPORTER_ASSERT(reporter, bm.getColor(38, 6) == SK_ColorGREEN);   // right wall
                REPORTER_ASSERT(reporter, bm.getColor(46, 14) == SK_ColorBLACK);  // right hole
            }
        }

        // Edge-touching two-pass fills stay separate.
        {
            skiatest::ReporterContext caseCtx(reporter, SkString("edge_touching"));
            const SkPath left = make_path(SkRect::MakeLTRB(4, 4, 24, 24), 6,
                                          SkPathFillType::kWinding);
            const SkPath right = make_path(SkRect::MakeLTRB(24, 4, 44, 24), 6,
                                           SkPathFillType::kWinding);
            draw_two_pass_pair(ctx, reporter, sampleCnt, left, right, /*expectMerged=*/false);
        }

        // Subpixel-separated two-pass fills stay separate because they can share a pixel.
        {
            skiatest::ReporterContext caseCtx(reporter, SkString("subpixel_gap"));
            const SkPath left = make_path(SkRect::MakeLTRB(4.0f, 4.0f, 20.25f, 20.0f), 4,
                                          SkPathFillType::kEvenOdd);
            const SkPath right = make_path(SkRect::MakeLTRB(20.75f, 4.0f, 36.75f, 20.0f), 4,
                                           SkPathFillType::kEvenOdd);
            draw_two_pass_pair(ctx, reporter, sampleCnt, left, right, /*expectMerged=*/false);
        }

        // Overlapping even-odd two-pass fills stay separate so stencil bits do not cancel out.
        {
            skiatest::ReporterContext caseCtx(reporter, SkString("overlapping_evenodd"));
            const SkPath left = make_path(SkRect::MakeLTRB(4, 4, 28, 28), 8,
                                          SkPathFillType::kEvenOdd);
            const SkPath right = make_path(SkRect::MakeLTRB(20, 4, 44, 28), 8,
                                           SkPathFillType::kEvenOdd);
            if (auto sdc = draw_two_pass_pair(ctx, reporter, sampleCnt, left, right,
                                              /*expectMerged=*/false)) {
                const SkBitmap bm = read_back(ctx, sdc.get(), kBigSize, kBigSize);
                REPORTER_ASSERT(reporter, bm.getColor(24, 14) == SK_ColorGREEN);
            }
        }

        // Mismatched stencil pass settings (winding vs. even-odd) stay separate.
        {
            skiatest::ReporterContext caseCtx(reporter, SkString("mismatched_fill"));
            const SkPath left = make_path(SkRect::MakeLTRB(4, 4, 20, 20), 4,
                                          SkPathFillType::kWinding);
            const SkPath right = make_path(SkRect::MakeLTRB(36, 4, 52, 20), 4,
                                           SkPathFillType::kEvenOdd);
            draw_two_pass_pair(ctx, reporter, sampleCnt, left, right, /*expectMerged=*/false);
        }
    }
}

DEF_GANESH_TEST_FOR_CONTEXTS(DefaultPathRenderer_InverseFillLocalCoords,
                             skgpu::IsRenderingContext,
                             reporter,
                             ctxInfo,
                             only_allow_default,
                             CtsEnforcement::kNextRelease) {
    GrDirectContext* ctx = ctxInfo.directContext();
    if (ctx->supportsProtectedContent() || ctx->priv().caps()->avoidStencilBuffers()) {
        return;
    }

    constexpr SkPoint kGradPts[2] = {{0.0f, 0.0f}, {64.0f, 0.0f}};
    constexpr SkColor4f kGradColors[4] = {
            SkColors::kGreen, SkColors::kGreen, SkColors::kBlue, SkColors::kBlue};
    constexpr float kGradPos[4] = {0.0f, 0.49f, 0.51f, 1.0f};
    const sk_sp<SkShader> shader = SkShaders::LinearGradient(
            kGradPts, {{kGradColors, kGradPos, SkTileMode::kClamp}, {}});
    const SkPath invPath = make_path(SkRect::MakeXYWH(20, 20, 24, 24), 6,
                                     SkPathFillType::kInverseWinding);

    constexpr SkPoint kSrcQuad[4] = {{0, 0}, {64, 0}, {64, 64}, {0, 64}};
    constexpr SkPoint kDstQuad[4] = {{16, 0}, {64, 0}, {60, 64}, {4, 64}};
    const std::optional<SkMatrix> persp = SkMatrix::PolyToPoly(kSrcQuad, kDstQuad);
    REPORTER_ASSERT(reporter, persp.has_value() && persp->hasPerspective());
    if (!persp) {
        return;
    }

    struct Case {
        const char* fName;
        SkMatrix fMatrix;
    };
    const Case cases[] = {
            {"translate", SkMatrix::Translate(20.0f, 0.0f)},
            {"perspective", *persp},
    };

    const SkImageInfo ii =
            SkImageInfo::Make(kBigSize, kBigSize, kRGBA_8888_SkColorType, kPremul_SkAlphaType);
    for (const int sampleCnt : {1, 4}) {
        skiatest::ReporterContext sampleCtx(reporter, SkStringPrintf("sampleCnt=%d", sampleCnt));
        const sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(
                ctx, skgpu::Budgeted::kNo, ii, sampleCnt, kTopLeft_GrSurfaceOrigin, nullptr);
        if (!surface) {
            REPORTER_ASSERT(reporter, sampleCnt > 1);
            continue;
        }

        for (const Case& testCase : cases) {
            skiatest::ReporterContext caseCtx(reporter, SkString(testCase.fName));
            SkCanvas* canvas = surface->getCanvas();
            canvas->clear(SK_ColorBLACK);

            SkPaint paint;
            paint.setShader(shader);
            paint.setAntiAlias(sampleCnt > 1);

            canvas->save();
            canvas->concat(testCase.fMatrix);
            canvas->drawPath(invPath, paint);
            canvas->restore();

            SkBitmap bm;
            bm.allocN32Pixels(kBigSize, kBigSize);
            REPORTER_ASSERT(reporter, surface->readPixels(bm, 0, 0));

            auto assertLocalColor = [&](float lx, float ly, SkColor expected) {
                const SkPoint devPt = testCase.fMatrix.mapPoint({lx, ly});
                const int x = SkScalarFloorToInt(devPt.fX);
                const int y = SkScalarFloorToInt(devPt.fY);
                REPORTER_ASSERT(reporter, x >= 0 && x < kBigSize && y >= 0 && y < kBigSize);
                if (x >= 0 && x < kBigSize && y >= 0 && y < kBigSize) {
                    REPORTER_ASSERT(
                            reporter, bm.getColor(x, y) == expected,
                            "local(%.1f, %.1f) -> dev(%d, %d): got 0x%08x, expected 0x%08x",
                            lx, ly, x, y, bm.getColor(x, y), expected);
                }
            };

            // Outside the frame on the left half of local space (dev.x > 32 under both matrices,
            // so an identity coverLocalMatrix would mis-sample BLUE here).
            assertLocalColor(26.0f, 6.0f, SK_ColorGREEN);
            // Outside the frame on the right half of local space.
            assertLocalColor(38.0f, 6.0f, SK_ColorBLUE);
            // Inside the frame wall, excluded by the inverse fill.
            assertLocalColor(23.0f, 32.0f, SK_ColorBLACK);
            // Inside the hollow cutout, included by inverse winding on each side of the seam.
            assertLocalColor(29.0f, 32.0f, SK_ColorGREEN);
            assertLocalColor(35.0f, 32.0f, SK_ColorBLUE);
        }
    }
}
