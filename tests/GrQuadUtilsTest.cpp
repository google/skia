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
#include "include/core/SkMatrix.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPath.h"
#include "include/core/SkPoint.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkScalar.h"
#include "include/core/SkString.h"
#include "include/core/SkSurface.h"
#include "include/core/SkSurfaceProps.h"
#include "include/gpu/GpuTypes.h"
#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/ganesh/SkSurfaceGanesh.h"
#include "src/core/SkFloatBits.h"
#include "src/core/SkVx.h"
#include "src/gpu/ganesh/geometry/GrQuad.h"
#include "src/gpu/ganesh/geometry/GrQuadUtils.h"
#include "tests/CtsEnforcement.h"
#include "tests/Test.h"

#include <algorithm>
#include <cstdint>

namespace {

// Constructs a rotated stroked-line quad matching SurfaceDrawContext::drawStrokedLine().
// Edges 0 (Left) and 3 (Right) run along p0->p1 and are separated by 'width'.
// Edges 1 (Bottom) and 2 (Top) are the caps of length 'width'.
GrQuad make_stroked_line_quad(SkPoint p0, SkPoint p1, SkScalar width) {
    SkVector parallel = p1 - p0;
    SkPoint::Normalize(&parallel);
    parallel *= 0.5f * width;
    SkVector ortho = {parallel.fY, -parallel.fX};
    SkPoint corners[4] = {p0 - ortho, p0 + ortho, p1 + ortho, p1 - ortho};
    return GrQuad::MakeFromSkQuad(corners, SkMatrix::I());
}

}  // namespace

DEF_TEST(GrQuadUtils_ThinDegenerateCoverage, r) {
    using TessellationHelper = GrQuadUtils::TessellationHelper;
    using float4 = skvx::float4;

    // Sub-kDistTolerance (< 0.01px) rotated quads with AA on all edges must return 0 coverage
    // rather than falling back to 1.0 (non-AA) or producing NaNs.
    for (float width : {0.009f, 0.005f, 0.001f, 1e-7f}) {
        skiatest::ReporterContext subtest(r, SkStringPrintf("thin all-AA width=%g", width));
        GrQuad quad = make_stroked_line_quad({10.f, 10.f}, {90.f, 90.f}, width);
        REPORTER_ASSERT(r, quad.quadType() == GrQuad::Type::kGeneral);

        TessellationHelper helper;
        helper.reset(quad, nullptr);

        GrQuad deviceInset, deviceOutset;
        float4 coverage = helper.inset({0.5f, 0.5f, 0.5f, 0.5f}, &deviceInset, nullptr);
        helper.outset({0.5f, 0.5f, 0.5f, 0.5f}, &deviceOutset, nullptr);

        REPORTER_ASSERT(r, all(coverage == 0.f),
                        "Expected 0 coverage, got (%f, %f, %f, %f)",
                        coverage[0], coverage[1], coverage[2], coverage[3]);
        REPORTER_ASSERT(r, deviceInset.isFinite());
        REPORTER_ASSERT(r, deviceOutset.isFinite());
    }

    // Just above kDistTolerance (0.02px): still computes small fractional AA coverage.
    {
        skiatest::ReporterContext subtest(r, "above kDistTolerance width=0.02");
        GrQuad quad = make_stroked_line_quad({10.f, 10.f}, {90.f, 90.f}, 0.02f);
        TessellationHelper helper;
        helper.reset(quad, nullptr);

        GrQuad deviceInset;
        float4 coverage = helper.inset({0.5f, 0.5f, 0.5f, 0.5f}, &deviceInset, nullptr);
        REPORTER_ASSERT(r, all(coverage > 0.f) && all(coverage < 0.05f),
                        "Expected ~0.02 coverage, got (%f, %f, %f, %f)",
                        coverage[0], coverage[1], coverage[2], coverage[3]);
    }

    // Mixed AA: only one edge along the collapsed thin axis (edges 0 & 3) has AA -> 0 coverage.
    for (float4 edgeDists : {float4{0.5f, 0.f, 0.f, 0.f}, float4{0.f, 0.f, 0.f, 0.5f}}) {
        GrQuad quad = make_stroked_line_quad({10.f, 10.f}, {90.f, 90.f}, 0.005f);
        TessellationHelper helper;
        helper.reset(quad, nullptr);

        GrQuad deviceInset;
        float4 coverage = helper.inset(edgeDists, &deviceInset, nullptr);
        REPORTER_ASSERT(r, all(coverage == 0.f));
        REPORTER_ASSERT(r, deviceInset.isFinite());
    }

    // Mixed AA: both edges along the collapsed thin axis (edges 0 & 3) are non-AA, while the
    // perpendicular long-axis edges (edges 1 & 2) are AA -> preserves 1.0 non-AA fallback.
    {
        skiatest::ReporterContext subtest(r, "thin non-AA axis with AA caps");
        GrQuad quad = make_stroked_line_quad({10.f, 10.f}, {90.f, 90.f}, 0.005f);
        TessellationHelper helper;
        helper.reset(quad, nullptr);

        GrQuad deviceInset, deviceOutset;
        float4 coverage = helper.inset({0.f, 0.5f, 0.5f, 0.f}, &deviceInset, nullptr);
        helper.outset({0.f, 0.5f, 0.5f, 0.f}, &deviceOutset, nullptr);
        REPORTER_ASSERT(r, all(coverage == 1.f));
        REPORTER_ASSERT(r, deviceInset.isFinite());
        REPORTER_ASSERT(r, deviceOutset.isFinite());
        REPORTER_ASSERT(r, deviceInset.bounds() == quad.bounds());
        REPORTER_ASSERT(r, deviceOutset.bounds() == quad.bounds());
    }

    // Both axes collapsed (< 0.01 x < 0.01 dot) with non-AA on edges 0 & 3 and AA on edges 1 & 2:
    // must still detect the AA-collapsed axis and return 0 coverage.
    {
        skiatest::ReporterContext subtest(r, "collapsed dot with mixed AA");
        GrQuad quad = make_stroked_line_quad({10.f, 10.f}, {10.003f, 10.003f}, 0.005f);
        TessellationHelper helper;
        helper.reset(quad, nullptr);

        GrQuad deviceInset;
        float4 coverage = helper.inset({0.f, 0.5f, 0.5f, 0.f}, &deviceInset, nullptr);
        REPORTER_ASSERT(r, all(coverage == 0.f));
        REPORTER_ASSERT(r, deviceInset.isFinite());
    }

    // Near-singular quad from crbug.com/1174186: inset/outset must stay bounded and finite across
    // all per-edge AA combinations.
    {
        skiatest::ReporterContext subtest(r, "crbug_1174186 near-singular quad");
        SkMatrix m = SkMatrix::MakeAll(
                SkBits2Float(0x24480629), SkBits2Float(0xbf3555c2), SkBits2Float(0x4377d67b),
                SkBits2Float(0x23a61d51), SkBits2Float(0x3f34b400), SkBits2Float(0x4453f572),
                SkBits2Float(0x00000000), SkBits2Float(0x00000000), SkBits2Float(0x3f800000));
        SkPoint pts[4] = {{SkBits2Float(0x3f7ffff2), SkBits2Float(0x43483d60)},
                          {SkBits2Float(0x00000000), SkBits2Float(0x43483d60)},
                          {SkBits2Float(0x00000000), SkBits2Float(0x4311a628)},
                          {SkBits2Float(0x3f800000), SkBits2Float(0x43130f8c)}};
        GrQuad quad = GrQuad::MakeFromSkQuad(pts, m);
        SkRect allowedBounds = quad.bounds().makeOutset(1.f, 1.f);

        auto checkBoundsAndGetCoverage = [&](float4 edgeDists) {
            TessellationHelper helper;
            helper.reset(quad, nullptr);

            GrQuad deviceInset, deviceOutset;
            float4 coverage = helper.inset(edgeDists, &deviceInset, nullptr);
            helper.outset(edgeDists, &deviceOutset, nullptr);

            REPORTER_ASSERT(r, deviceInset.isFinite());
            REPORTER_ASSERT(r, deviceOutset.isFinite());
            REPORTER_ASSERT(r, allowedBounds.contains(deviceInset.bounds()));
            REPORTER_ASSERT(r, allowedBounds.contains(deviceOutset.bounds()));
            REPORTER_ASSERT(r, all(coverage >= 0.f) && all(coverage <= 1.f));
            return coverage;
        };

        for (int flags = 1; flags < 15; ++flags) {
            float4 edgeDists = {(flags & 1) ? 0.5f : 0.f,
                                (flags & 2) ? 0.5f : 0.f,
                                (flags & 4) ? 0.5f : 0.f,
                                (flags & 8) ? 0.5f : 0.f};
            checkBoundsAndGetCoverage(edgeDists);
        }

        float4 allAACoverage = checkBoundsAndGetCoverage({0.5f, 0.5f, 0.5f, 0.5f});
        REPORTER_ASSERT(r, all(allAACoverage == 0.f));
    }
}

DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(GrQuadUtils_ThinStrokedLineAA,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNextRelease) {
    constexpr int kSize = 100;
    SkImageInfo info = SkImageInfo::MakeN32Premul(kSize, kSize);
    SkSurfaceProps props(0, kUnknown_SkPixelGeometry);
    sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(
            ctxInfo.directContext(), skgpu::Budgeted::kNo, info, /*sampleCount=*/1, &props);
    REPORTER_ASSERT(reporter, surface);
    if (!surface) {
        return;
    }

    SkBitmap readback;
    readback.allocPixels(SkImageInfo::Make(kSize, kSize, kRGBA_8888_SkColorType,
                                           kPremul_SkAlphaType));

    auto minRgbAfterDraw = [&](const SkPath& path,
                               SkScalar width,
                               SkPaint::Cap cap,
                               const SkMatrix& matrix) -> int {
        SkCanvas* canvas = surface->getCanvas();
        canvas->clear(SK_ColorWHITE);

        SkPaint paint;
        paint.setAntiAlias(true);
        paint.setStyle(SkPaint::kStroke_Style);
        paint.setStrokeCap(cap);
        paint.setStrokeWidth(width);
        paint.setColor(SK_ColorBLACK);

        canvas->save();
        canvas->concat(matrix);
        canvas->drawPath(path, paint);
        canvas->restore();

        REPORTER_ASSERT(reporter, surface->readPixels(readback, 0, 0));

        int minChannel = 255;
        for (int y = 0; y < kSize; ++y) {
            for (int x = 0; x < kSize; ++x) {
                uint32_t px = *readback.getAddr32(x, y);
                int r = (px >> 0) & 0xFF;
                int g = (px >> 8) & 0xFF;
                int b = (px >> 16) & 0xFF;
                minChannel = std::min({minChannel, r, g, b});
            }
        }
        return minChannel;
    };

    const SkPath diag45 = SkPath::Line({10.f, 10.f}, {90.f, 90.f});
    const SkPath diag135 = SkPath::Line({10.f, 90.f}, {90.f, 10.f});
    const SkMatrix shearKeepingDiag = SkMatrix::MakeAll(1.2f, -0.2f, 0.f,
                                                        0.0f,  1.0f, 0.f,
                                                        0.0f,  0.0f, 1.f);

    // Control: a 0.5px 45-degree stroke should visibly darken diagonal pixels.
    int controlMin = minRgbAfterDraw(diag45, 0.5f, SkPaint::kButt_Cap, SkMatrix::I());
    REPORTER_ASSERT(reporter, controlMin < 200, "Expected visible 0.5px stroke, min=%d",
                    controlMin);

    // Sub-0.01px AA strokes must not jump to solid un-antialiased coverage (RGB(0, 0, 0)).
    for (SkScalar width : {0.009f, 0.005f, 0.001f}) {
        int min45 = minRgbAfterDraw(diag45, width, SkPaint::kButt_Cap, SkMatrix::I());
        REPORTER_ASSERT(reporter, min45 >= 245,
                        "45 deg butt width=%g unexpectedly dark: minChannel=%d", width, min45);

        int min135 = minRgbAfterDraw(diag135, width, SkPaint::kSquare_Cap, SkMatrix::I());
        REPORTER_ASSERT(reporter, min135 >= 245,
                        "135 deg square width=%g unexpectedly dark: minChannel=%d", width, min135);

        int minSkew = minRgbAfterDraw(diag45, width, SkPaint::kButt_Cap, shearKeepingDiag);
        REPORTER_ASSERT(reporter, minSkew >= 245,
                        "45 deg skewed width=%g unexpectedly dark: minChannel=%d", width, minSkew);
    }
}
