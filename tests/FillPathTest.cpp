/*
 * Copyright 2010 Google Inc.
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkBitmap.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPathBuilder.h"
#include "include/core/SkPathTypes.h"
#include "include/core/SkRect.h"
#include "include/core/SkRegion.h"
#include "include/core/SkScalar.h"
#include "include/core/SkTypes.h"
#include "src/core/SkBlitter.h"
#include "src/core/SkPathPriv.h"
#include "src/core/SkPathRaw.h"
#include "src/core/SkScan.h"
#include "tests/Test.h"

#include <algorithm>
#include <cstdint>

struct FakeBlitter : public SkBlitter {
    FakeBlitter()
        : m_blitCount(0) { }

    void blitH(int x, int y, int width) override {
        m_blitCount++;
    }

    void blitAntiH(int x, int y, const SkAlpha antialias[], const int16_t runs[]) override {
      SkDEBUGFAIL("blitAntiH not implemented");
    }

    int m_blitCount;
};

// skbug.com/40031085
// Lines which is not clipped by boundary based clipping,
// but skipped after tessellation, should be cleared by the blitter.
DEF_TEST(FillPathInverse, reporter) {
    FakeBlitter blitter;
    SkIRect clip;
    SkPathBuilder builder(SkPathFillType::kInverseWinding);
    int height = 100;
    int width  = 200;
    int expected_lines = 5;
    clip.setLTRB(0, height - expected_lines, width, height);
    builder.moveTo(0.0f, 0.0f)
           .quadTo(SkIntToScalar(width/2), SkIntToScalar(height),
                   SkIntToScalar(width), 0.0f)
           .close();
    SkRegion rgn(clip);
    SkScan::FillPath(SkPathPriv::Raw(builder, SkResolveConvexity::kYes).value(), rgn, &blitter);

    REPORTER_ASSERT(reporter, blitter.m_blitCount == expected_lines);
}

namespace {
struct SpanBoundsBlitter final : SkBlitter {
    void blitH(int x, int, int width) override {
        fMinX = std::min(fMinX, x);
        fMaxRight = std::max(fMaxRight, x + width);
        fSpanCount++;
    }

    void blitAntiH(int, int, const SkAlpha[], const int16_t[]) override {
        SkDEBUGFAIL("blitAntiH not expected from non-AA fill");
    }

    int fMinX = SK_MaxS32;
    int fMaxRight = SK_MinS32;
    int fSpanCount = 0;
};

struct DriftCase {
    bool fCubic;
    float fHeight, fX0, fX1, fC1, fY1, fC2, fY2;
};

// Left-edge curves whose control-point bounds round inside clip.fLeft == 1 (left > 0.5234375)
// while the stepped edge drifts below 0.5 px; found by randomized search
constexpr DriftCase kDriftCases[] = {
    {true, 633.980591f, 0.542157471f, 0.527891457f, 0.531310022f, 509.301331f,
     0.543327868f, 545.083252f},
    {true, 9947.69141f, 0.556787014f, 0.527327061f, 0.534368515f, 6737.60449f,
     0.544801712f, 8364.33398f},
    {false, 10325.1328f, 0.539938748f, 0.5247913f, 0.527384162f, 3148.85352f, 0.f, 0.f},
};

// Same drift on convex paths, which FillPath walks with walk_simple_edges instead of walk_edges
constexpr DriftCase kConvexDriftCases[] = {
    {true, 4982.33203f, 0.537371039f, 0.530713439f, 0.523528099f, 4687.01758f,
     0.526242554f, 4927.15381f},
    {false, 6728.47363f, 0.533756196f, 0.523558378f, 0.526577234f, 2685.9502f, 0.f, 0.f},
};

SkPathBuilder make_drift_path(const DriftCase& c, float right) {
    SkPathBuilder builder;
    builder.moveTo(c.fX0, 0);
    if (c.fCubic) {
        builder.cubicTo(c.fC1, c.fY1, c.fC2, c.fY2, c.fX1, c.fHeight);
    } else {
        builder.quadTo(c.fC1, c.fY1, c.fX1, c.fHeight);
    }
    builder.lineTo(right, c.fHeight).lineTo(right, 0).close();
    return builder;
}

void check_spans_inside_clip(skiatest::Reporter* reporter, const DriftCase& c,
                             SkResolveConvexity convexity) {
    const SkIRect clip = SkIRect::MakeLTRB(1, 0, 64, static_cast<int>(c.fHeight) + 2);
    const SkPathBuilder builder = make_drift_path(c, 60);
    const SkPathRaw raw = SkPathPriv::Raw(builder, convexity).value();
    REPORTER_ASSERT(reporter, raw.isKnownToBeConvex() == (convexity == SkResolveConvexity::kYes),
                    "height %g: unexpected convexity", c.fHeight);
    SpanBoundsBlitter blitter;
    SkScan::FillPath(raw, SkRegion(clip), &blitter);
    // Exact bounds and one span per row, so dropped or over-clamped spans fail too
    REPORTER_ASSERT(reporter, blitter.fMinX == clip.fLeft, "height %g: minX %d != %d",
                    c.fHeight, blitter.fMinX, clip.fLeft);
    REPORTER_ASSERT(reporter, blitter.fMaxRight == 60, "height %g: right %d != 60",
                    c.fHeight, blitter.fMaxRight);
    REPORTER_ASSERT(reporter, blitter.fSpanCount == SkScalarRoundToInt(c.fHeight),
                    "height %g: spans %d != %d", c.fHeight, blitter.fSpanCount,
                    SkScalarRoundToInt(c.fHeight));
}
}  // namespace

// crbug.com/595981543: when the path bounds fit inside a rect clip, the scan converter drops
// clipping, so every span must still stay inside the clip despite curve stepping drift
DEF_TEST(FillPath_CurveDrift_SpansStayInsideRectClip, reporter) {
    for (const DriftCase& c : kDriftCases) {
        check_spans_inside_clip(reporter, c, SkResolveConvexity::kNo);
    }
    for (const DriftCase& c : kConvexDriftCases) {
        check_spans_inside_clip(reporter, c, SkResolveConvexity::kYes);
    }
}

// Exercises shallow-slope trapezoids spanning kQuickLen (127) boundaries on both real and additive
// blitter paths, as well as the small <= 32x32 MaskAdditiveBlitter path.
DEF_TEST(AAAFillPath_EdgeCases, reporter) {
    SkBitmap bm;
    bm.allocN32Pixels(260, 40);
    SkCanvas canvas(bm);
    SkPaint paint;
    paint.setAntiAlias(true);
    paint.setColor(SK_ColorBLACK);

    // Shallow slopes crossing kQuickLen = 31 and 127 boundaries (both convex and concave).
    for (float w : {30.0f, 31.0f, 32.0f, 126.0f, 127.0f, 128.0f, 240.0f}) {
        const int midX = 4 + static_cast<int>(w * 0.5f);

        bm.eraseColor(0);
        SkPath shallowTri = SkPathBuilder()
                                    .moveTo(4.25f, 10.3f)
                                    .lineTo(4.25f + w, 11.1f)
                                    .lineTo(4.25f + w * 0.5f, 20.7f)
                                    .close()
                                    .detach();
        canvas.drawPath(shallowTri, paint);
        REPORTER_ASSERT(reporter, SkColorGetA(bm.getColor(midX, 14)) == 0xFF);
        REPORTER_ASSERT(reporter, SkColorGetA(bm.getColor(0, 0)) == 0);

        // Concave notch with the same shallow top edge (exercises noRealBlitter=true path).
        bm.eraseColor(0);
        SkPath shallowConcave = SkPathBuilder()
                                        .moveTo(4.25f, 10.3f)
                                        .lineTo(4.25f + w, 11.1f)
                                        .lineTo(4.25f + w * 0.7f, 20.7f)
                                        .lineTo(4.25f + w * 0.5f, 14.2f)
                                        .lineTo(4.25f + w * 0.3f, 20.7f)
                                        .close()
                                        .detach();
        canvas.drawPath(shallowConcave, paint);
        REPORTER_ASSERT(reporter, SkColorGetA(bm.getColor(midX, 12)) == 0xFF);
        REPORTER_ASSERT(reporter, SkColorGetA(bm.getColor(midX, 18)) == 0);
    }

    // Small <= 32x32 mask path transitioning from fractional top row through full rows.
    bm.eraseColor(0);
    SkPath smallMask = SkPathBuilder()
                               .moveTo(10.25f, 10.3f)
                               .lineTo(25.75f, 10.3f)
                               .lineTo(29.4f, 26.8f)
                               .lineTo(12.1f, 26.8f)
                               .close()
                               .detach();
    canvas.drawPath(smallMask, paint);
    REPORTER_ASSERT(reporter, SkColorGetA(bm.getColor(19, 18)) == 0xFF);
    REPORTER_ASSERT(reporter, SkColorGetA(bm.getColor(0, 0)) == 0);
}
