/*
 * Copyright 2026 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkBitmap.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkClipOp.h"
#include "include/core/SkColor.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkExecutor.h"
#include "include/core/SkImage.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkMatrix.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPath.h"
#include "include/core/SkPathBuilder.h"
#include "include/core/SkRRect.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkScalar.h"
#include "include/core/SkSurface.h"
#include "include/core/SkSurfaceProps.h"
#include "include/gpu/GpuTypes.h"
#include "include/gpu/ganesh/GrBackendSurface.h"
#include "include/gpu/ganesh/GrContextOptions.h"
#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/ganesh/GrTypes.h"
#include "include/gpu/ganesh/SkImageGanesh.h"
#include "include/gpu/ganesh/SkSurfaceGanesh.h"
#include "include/gpu/ganesh/mock/GrMockTypes.h"
#include "include/private/chromium/GrDeferredDisplayList.h"
#include "include/private/chromium/GrDeferredDisplayListRecorder.h"
#include "include/private/chromium/GrSurfaceCharacterization.h"
#include "include/private/gpu/ganesh/GrTypesPriv.h"
#include "src/core/SkExecutors.h"
#include "src/gpu/SkBackingFit.h"
#include "src/gpu/ganesh/GrDirectContextPriv.h"
#include "src/gpu/ganesh/GrDrawingManager.h"
#include "src/gpu/ganesh/GrPaint.h"
#include "src/gpu/ganesh/GrStyle.h"
#include "src/gpu/ganesh/GrUserStencilSettings.h"
#include "src/gpu/ganesh/PathRenderer.h"
#include "src/gpu/ganesh/SurfaceDrawContext.h"
#include "src/gpu/ganesh/geometry/GrStyledShape.h"
#if !defined(SK_ENABLE_OPTIMIZE_SIZE)
#include "src/gpu/ganesh/ops/TriangulatingPathRenderer.h"
#endif
#include "tests/CtsEnforcement.h"
#include "tests/Test.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <utility>

// These tests use GrMockOptions::fMaxVertexAttributes to force GrOpsRenderPass::bindPipeline() to
// fail for any draw whose geometry processor needs more vertex attributes than the limit. The
// failed draw must fail its render task and be reported through the public API (FlushResult,
// readPixels, GetBackendTextureFromImage).

namespace {

SkImageInfo premul_info() {
    return SkImageInfo::Make(16, 16, kRGBA_8888_SkColorType, kPremul_SkAlphaType,
                             SkColorSpace::MakeSRGB());
}

SkImageInfo unpremul_info() {
    return SkImageInfo::Make(16, 16, kRGBA_8888_SkColorType, kUnpremul_SkAlphaType,
                             SkColorSpace::MakeSRGB());
}

sk_sp<SkSurface> make_surface(GrDirectContext* dContext) {
    return SkSurfaces::RenderTarget(dContext, skgpu::Budgeted::kYes, premul_info());
}

// Draws a non-AA rect. Its geometry processor uses 2 vertex attributes (position + color).
void draw_two_attribute_rect(SkCanvas* canvas) {
    SkPaint paint;
    paint.setColor(SK_ColorBLUE);
    paint.setAntiAlias(false);
    canvas->drawRect(SkRect::MakeWH(4, 4), paint);
}

// Draws a skewed AA rect. Its geometry processor uses 3 vertex attributes
// (position + coverage + color).
void draw_three_attribute_rect(SkCanvas* canvas) {
    SkPaint paint;
    paint.setColor(SK_ColorGREEN);
    paint.setAntiAlias(true);
    canvas->save();
    canvas->skew(0.5f, 0.0f);
    canvas->drawRect(SkRect::MakeWH(8, 8), paint);
    canvas->restore();
}

}  // anonymous namespace

// Non-regression baseline: with default mock options, every operation exercised by the failure
// tests below succeeds.
DEF_GANESH_TEST(GaneshDrawFailure_DefaultContextSucceeds,
                reporter,
                options,
                CtsEnforcement::kNever) {
    GrMockOptions mockOptions;
    sk_sp<GrDirectContext> dContext = GrDirectContext::MakeMock(&mockOptions, options);
    REPORTER_ASSERT(reporter, dContext);
    sk_sp<SkSurface> surface = make_surface(dContext.get());
    REPORTER_ASSERT(reporter, surface);
    if (!surface) {
        return;
    }
    SkCanvas* canvas = surface->getCanvas();

    SkBitmap premulDst;
    premulDst.allocPixels(premul_info());
    SkBitmap unpremulDst;
    unpremulDst.allocPixels(unpremul_info());

    SkPaint paint;
    paint.setColor(SK_ColorGREEN);

    canvas->drawRect(SkRect::MakeWH(8, 8), paint);
    REPORTER_ASSERT(reporter, skgpu::ganesh::Flush(surface.get()).fSuccess);

    canvas->drawRect(SkRect::MakeWH(8, 8), paint);
    REPORTER_ASSERT(reporter, surface->readPixels(premulDst, 0, 0));

    canvas->drawRect(SkRect::MakeWH(8, 8), paint);
    REPORTER_ASSERT(reporter, surface->readPixels(unpremulDst, 0, 0));

    canvas->drawRRect(SkRRect::MakeRectXY(SkRect::MakeWH(8, 8), 2, 2), paint);
    REPORTER_ASSERT(reporter, skgpu::ganesh::Flush(surface.get()).fSuccess);

    sk_sp<SkImage> snapshot = surface->makeImageSnapshot();
    REPORTER_ASSERT(reporter, snapshot);
    sk_sp<SkImage> converted = snapshot->makeColorSpace(
            dContext->asRecorder(), SkColorSpace::MakeSRGBLinear(), {});
    REPORTER_ASSERT(reporter, converted);
    GrBackendTexture backendTex;
    REPORTER_ASSERT(reporter,
                    SkImages::GetBackendTextureFromImage(converted,
                                                         &backendTex,
                                                         /*flushPendingGrContextIO=*/true));
}

// With fMaxVertexAttributes = 0 every draw fails to bind its pipeline. Each such failure must be
// reported to the caller and, since a failed flush is fatal, must abandon the context. Because
// abandonment is permanent, each scenario below uses its own context; otherwise every scenario
// after the first would fail trivially due to the abandoned context.
DEF_GANESH_TEST(GaneshDrawFailure_PipelineBindFailurePropagates,
                reporter,
                options,
                CtsEnforcement::kNever) {
    auto makeContext = [&]() {
        GrMockOptions mockOptions;
        mockOptions.fMaxVertexAttributes = 0;
        return GrDirectContext::MakeMock(&mockOptions, options);
    };

    SkPaint paint;
    paint.setColor(SK_ColorGREEN);

    // A full-surface clear becomes a load op; it does not bind a draw pipeline and succeeds. This
    // establishes that the failures below are due to the draws and not the context configuration.
    {
        sk_sp<GrDirectContext> dContext = makeContext();
        REPORTER_ASSERT(reporter, dContext);
        sk_sp<SkSurface> surface = make_surface(dContext.get());
        REPORTER_ASSERT(reporter, surface);
        if (!surface) {
            return;
        }

        surface->getCanvas()->clear(SK_ColorBLUE);
        REPORTER_ASSERT(reporter, skgpu::ganesh::Flush(surface.get()).fSuccess,
                        "a clear-only flush should succeed");
        REPORTER_ASSERT(reporter, !dContext->abandoned(),
                        "a successful flush should not abandon the context");
    }

    // An explicit flush of a failing draw reports the failure.
    {
        sk_sp<GrDirectContext> dContext = makeContext();
        REPORTER_ASSERT(reporter, dContext);
        sk_sp<SkSurface> surface = make_surface(dContext.get());
        REPORTER_ASSERT(reporter, surface);
        if (!surface) {
            return;
        }

        surface->getCanvas()->drawRect(SkRect::MakeWH(8, 8), paint);
        REPORTER_ASSERT(reporter, !skgpu::ganesh::Flush(surface.get()).fSuccess,
                        "flushing a failing rect draw should fail");
        REPORTER_ASSERT(reporter, dContext->abandoned());
    }

    // The internal flush performed by a premul readPixels reports the failure.
    {
        sk_sp<GrDirectContext> dContext = makeContext();
        REPORTER_ASSERT(reporter, dContext);
        sk_sp<SkSurface> surface = make_surface(dContext.get());
        REPORTER_ASSERT(reporter, surface);
        if (!surface) {
            return;
        }
        SkBitmap premulDst;
        premulDst.allocPixels(premul_info());

        surface->getCanvas()->drawRect(SkRect::MakeWH(8, 8), paint);
        REPORTER_ASSERT(reporter, !surface->readPixels(premulDst, 0, 0),
                        "premul readPixels of a failing draw should fail");
        REPORTER_ASSERT(reporter, dContext->abandoned());
    }

    // The first unpremul readPixels on a context takes the PM->UPM fast path, which first runs
    // (and flushes) validPMUPMConversionExists()'s conversion test. The pending draw's failure must
    // still be reported to the caller. Note: in this configuration the conversion test's and the
    // readback's own draws also fail, so this verifies that the failure is reported, not which
    // flush observed it.
    {
        sk_sp<GrDirectContext> dContext = makeContext();
        REPORTER_ASSERT(reporter, dContext);
        sk_sp<SkSurface> surface = make_surface(dContext.get());
        REPORTER_ASSERT(reporter, surface);
        if (!surface) {
            return;
        }
        SkBitmap unpremulDst;
        unpremulDst.allocPixels(unpremul_info());

        surface->getCanvas()->drawRect(SkRect::MakeWH(8, 8), paint);
        REPORTER_ASSERT(reporter, !surface->readPixels(unpremulDst, 0, 0),
                        "unpremul readPixels of a failing draw should fail");
        REPORTER_ASSERT(reporter, dContext->abandoned());
    }

    // A failing rrect draw (a different op type) reports the failure.
    {
        sk_sp<GrDirectContext> dContext = makeContext();
        REPORTER_ASSERT(reporter, dContext);
        sk_sp<SkSurface> surface = make_surface(dContext.get());
        REPORTER_ASSERT(reporter, surface);
        if (!surface) {
            return;
        }

        surface->getCanvas()->drawRRect(SkRRect::MakeRectXY(SkRect::MakeWH(8, 8), 2, 2), paint);
        REPORTER_ASSERT(reporter, !skgpu::ganesh::Flush(surface.get()).fSuccess,
                        "flushing a failing rrect draw should fail");
        REPORTER_ASSERT(reporter, dContext->abandoned());
    }

    // Multi-task DAG: the color-space conversion draws into a scratch surface. Flushing it while
    // extracting the backend texture must report the failure.
    {
        sk_sp<GrDirectContext> dContext = makeContext();
        REPORTER_ASSERT(reporter, dContext);
        sk_sp<SkSurface> surface = make_surface(dContext.get());
        REPORTER_ASSERT(reporter, surface);
        if (!surface) {
            return;
        }

        // Give the snapshot defined contents without issuing a (failing) draw.
        surface->getCanvas()->clear(SK_ColorBLUE);
        REPORTER_ASSERT(reporter, skgpu::ganesh::Flush(surface.get()).fSuccess);
        REPORTER_ASSERT(reporter, !dContext->abandoned());

        sk_sp<SkImage> snapshot = surface->makeImageSnapshot();
        REPORTER_ASSERT(reporter, snapshot);
        sk_sp<SkImage> converted = snapshot->makeColorSpace(
                dContext->asRecorder(), SkColorSpace::MakeSRGBLinear(), {});
        REPORTER_ASSERT(reporter, converted);
        if (!converted) {
            return;
        }
        GrBackendTexture backendTex;
        REPORTER_ASSERT(reporter,
                        !SkImages::GetBackendTextureFromImage(converted,
                                                              &backendTex,
                                                              /*flushPendingGrContextIO=*/true),
                        "flushing a failing color-space conversion should fail");
        REPORTER_ASSERT(reporter, dContext->abandoned());
    }
}

// With fMaxVertexAttributes = 2, a 3-attribute draw fails while a 2-attribute draw succeeds.
// A failed flush is fatal: the context is abandoned and all subsequent flushes, even of valid work,
// fail. Since abandonment is permanent, each scenario below uses its own context.
DEF_GANESH_TEST(GaneshDrawFailure_FailedFlushAbandonsContext,
                reporter,
                options,
                CtsEnforcement::kNever) {
    auto makeContext = [&]() {
        GrMockOptions mockOptions;
        mockOptions.fMaxVertexAttributes = 2;
        return GrDirectContext::MakeMock(&mockOptions, options);
    };

    // Precondition: verify the 2-attribute draw is on the passing side of the attribute limit, so
    // that a change in vertex layout can't silently turn this into a different test.
    {
        sk_sp<GrDirectContext> dContext = makeContext();
        REPORTER_ASSERT(reporter, dContext);
        sk_sp<SkSurface> surface = make_surface(dContext.get());
        REPORTER_ASSERT(reporter, surface);
        if (!surface) {
            return;
        }
        SkCanvas* canvas = surface->getCanvas();

        draw_two_attribute_rect(canvas);
        REPORTER_ASSERT(reporter, skgpu::ganesh::Flush(surface.get()).fSuccess,
                        "2-attribute draw should succeed on its own");
        draw_two_attribute_rect(canvas);
        REPORTER_ASSERT(reporter, skgpu::ganesh::Flush(surface.get()).fSuccess,
                        "repeated 2-attribute draws should succeed");
        REPORTER_ASSERT(reporter, !dContext->abandoned(),
                        "successful flushes should not abandon the context");
    }

    // A failing draw on its own fails the flush and abandons the context. Subsequent valid work
    // cannot be flushed.
    {
        sk_sp<GrDirectContext> dContext = makeContext();
        REPORTER_ASSERT(reporter, dContext);
        sk_sp<SkSurface> surface = make_surface(dContext.get());
        REPORTER_ASSERT(reporter, surface);
        if (!surface) {
            return;
        }
        SkCanvas* canvas = surface->getCanvas();

        // Establish that the context is healthy before the failure.
        draw_two_attribute_rect(canvas);
        REPORTER_ASSERT(reporter, skgpu::ganesh::Flush(surface.get()).fSuccess,
                        "2-attribute draw should succeed before the failure");
        REPORTER_ASSERT(reporter, !dContext->abandoned());

        draw_three_attribute_rect(canvas);
        REPORTER_ASSERT(reporter, !skgpu::ganesh::Flush(surface.get()).fSuccess,
                        "3-attribute draw should fail on its own");
        REPORTER_ASSERT(reporter, dContext->abandoned(),
                        "a failed flush should abandon the context");

        draw_two_attribute_rect(canvas);
        REPORTER_ASSERT(reporter, !skgpu::ganesh::Flush(surface.get()).fSuccess,
                        "flush after a failed flush should fail");
        REPORTER_ASSERT(reporter, dContext->abandoned());
    }

    // A failing draw followed by a valid draw in the same flush fails the flush and abandons the
    // context.
    {
        sk_sp<GrDirectContext> dContext = makeContext();
        REPORTER_ASSERT(reporter, dContext);
        sk_sp<SkSurface> surface = make_surface(dContext.get());
        REPORTER_ASSERT(reporter, surface);
        if (!surface) {
            return;
        }
        SkCanvas* canvas = surface->getCanvas();

        draw_three_attribute_rect(canvas);
        draw_two_attribute_rect(canvas);
        REPORTER_ASSERT(reporter, !skgpu::ganesh::Flush(surface.get()).fSuccess,
                        "flush containing a failing draw should fail");
        REPORTER_ASSERT(reporter, dContext->abandoned(),
                        "a failed mixed flush should abandon the context");

        draw_two_attribute_rect(canvas);
        REPORTER_ASSERT(reporter, !skgpu::ganesh::Flush(surface.get()).fSuccess,
                        "flush after a failed mixed flush should fail");
    }
}

#if !defined(SK_ENABLE_OPTIMIZE_SIZE)
namespace {

// Builds a 175-point {175/87} star polygon whose verb count is small enough to select
// TriangulatingPathRenderer / PathInnerTriangulateOp, but whose self-intersections exceed
// GrTriangulator::simplify's 170x edge-growth limit.
SkPath make_175_star_path(int dim) {
    constexpr int kNumVerts = 175;
    constexpr int kStep = 87;
    SkPathBuilder pb;
    for (int i = 0; i < kNumVerts; ++i) {
        float angle = (2.0f * SK_ScalarPI * ((i * kStep) % kNumVerts)) / kNumVerts;
        float x = dim * 0.5f + dim * 0.5f * std::cos(angle);
        float y = dim * 0.5f + dim * 0.5f * std::sin(angle);
        if (i == 0) {
            pb.moveTo(x, y);
        } else {
            pb.lineTo(x, y);
        }
    }
    pb.close();
    return pb.detach();
}

SkMatrix bug_594831903_matrix() {
    return SkMatrix::MakeAll(
            1.21323991f, 0.149032608f, 237.604233f,
            0.127205864f, 0.803797722f, 70.3884125f,
            0.0f, 0.0f, 1.0f);
}

SkPath make_bug_594831903_path() {
    return SkPathBuilder()
            .moveTo(153.791946f, 281.355591f)
            .quadTo(143.166992f, 207.571075f, 246.985886f, 291.895386f)
            .quadTo(285.601685f, 107.600464f, 40.9354477f, 102.087349f)
            .quadTo(82.1040497f, 222.701614f, 145.973862f, 282.693665f)
            .quadTo(132.489502f, 151.009674f, 19.68363f, 222.781631f)
            .quadTo(290.857147f, 236.208191f, 51.0554924f, 89.6794052f)
            .quadTo(41.7605362f, 169.360245f, 37.7074509f, 149.154846f)
            .quadTo(45.4344559f, 116.917877f, 38.7563934f, 78.7364044f)
            .quadTo(22.7834015f, 120.627884f, 292.800507f, 198.140594f)
            .close()
            .detach();
}

}  // anonymous namespace

// When PathInnerTriangulateOp fails CPU triangulation (e.g. a highly self-intersecting path that
// exceeds GrTriangulator's edge-growth limit), the failure must be surfaced through FlushResult and
// abandon the context without prematurely freeing clip-mask proxies (or their deferred uploaders).
DEF_GANESH_TEST(GaneshDrawFailure_PathInnerTriangulateFailure,
                reporter,
                options,
                CtsEnforcement::kNever) {
    if (!(options.fGpuPathRenderers & GpuPathRenderers::kTessellation)) {
        return;
    }

    constexpr int kDim = 1024;
    SkPath star = make_175_star_path(kDim);
    // Mark volatile so TriangulatingPathRenderer declines the non-AA path and
    // TessellationPathRenderer selects PathInnerTriangulateOp.
    star.setIsVolatile(true);

    // Non-convex clip covering the full 1024x1024 surface; when anti-aliased on a non-MSAA
    // surface with an executor, ClipStack::GetSWMaskFP creates a GrDeferredProxyUploader whose
    // proxy is owned by the draw's GrAppliedClip.
    SkPath clipPath = SkPathBuilder()
            .moveTo(0, 0)
            .lineTo(kDim, 0)
            .lineTo(kDim, kDim)
            .lineTo(kDim * 0.5f, kDim - 24.0f)
            .lineTo(0, kDim)
            .close()
            .detach();

    SkPaint paint;
    paint.setColor(SK_ColorRED);
    paint.setAntiAlias(false);

    SkImageInfo info = SkImageInfo::Make(kDim, kDim, kRGBA_8888_SkColorType, kPremul_SkAlphaType,
                                         SkColorSpace::MakeSRGB());

    std::unique_ptr<SkFunctionalExecutor> executor = SkFunctionalExecutors::MakeFIFOThreadPool(1);

    auto makeContext = [&]() {
        GrMockOptions mockOptions;
        mockOptions.fDrawInstancedSupport = true;
        GrContextOptions ctxOptions = options;
        ctxOptions.fExecutor = executor.get();
        return GrDirectContext::MakeMock(&mockOptions, ctxOptions);
    };

    // Direct draw with AA clip (threaded SW clip mask / GrDeferredProxyUploader).
    {
        sk_sp<GrDirectContext> dContext = makeContext();
        REPORTER_ASSERT(reporter, dContext);
        sk_sp<SkSurface> surface =
                SkSurfaces::RenderTarget(dContext.get(), skgpu::Budgeted::kNo, info, 1, nullptr);
        REPORTER_ASSERT(reporter, surface);
        if (!surface) {
            return;
        }

        SkCanvas* canvas = surface->getCanvas();
        canvas->clipPath(clipPath, SkClipOp::kIntersect, /*doAntiAlias=*/true);
        canvas->drawPath(star, paint);

        REPORTER_ASSERT(reporter, !skgpu::ganesh::Flush(surface.get()).fSuccess,
                        "PathInnerTriangulateOp triangulation failure should fail flush");
        REPORTER_ASSERT(reporter, dContext->abandoned(),
                        "failed flush should abandon the context");
    }

    // DDL path: prePrepare encounters the triangulation failure and onPrepare must still surface
    // it without dropping clip proxies prematurely.
    {
        sk_sp<GrDirectContext> dContext = makeContext();
        REPORTER_ASSERT(reporter, dContext);
        sk_sp<SkSurface> surface =
                SkSurfaces::RenderTarget(dContext.get(), skgpu::Budgeted::kNo, info, 1, nullptr);
        REPORTER_ASSERT(reporter, surface);
        if (!surface) {
            return;
        }

        GrSurfaceCharacterization characterization;
        REPORTER_ASSERT(reporter, surface->characterize(&characterization));

        GrDeferredDisplayListRecorder recorder(characterization);
        SkCanvas* ddlCanvas = recorder.getCanvas();
        REPORTER_ASSERT(reporter, ddlCanvas);
        ddlCanvas->clipPath(clipPath, SkClipOp::kIntersect, /*doAntiAlias=*/true);
        ddlCanvas->drawPath(star, paint);
        sk_sp<GrDeferredDisplayList> ddl = recorder.detach();
        REPORTER_ASSERT(reporter, ddl);

        REPORTER_ASSERT(reporter, skgpu::ganesh::DrawDDL(surface, ddl));
        REPORTER_ASSERT(reporter, !skgpu::ganesh::Flush(surface.get()).fSuccess,
                        "DDL PathInnerTriangulateOp triangulation failure should fail flush");
        REPORTER_ASSERT(reporter, dContext->abandoned(),
                        "DDL failed flush should abandon the context");
    }
}

// Regression test for b/594831903.
// Draws a 10-verb (moveTo + 8 quadTo + close) concave path under a skewed transform onto a
// 512x512 non-MSAA surface. Its transformed bounds (~363x206, area ~74,832 px^2) exceed
// AtlasPathRenderer's 256x256 area cap, and its verb count (10) falls within
// TriangulatingPathRenderer's analytic-AA limit (GR_AA_TESSELLATOR_MAX_VERB_COUNT = 10), routing
// it to GrAATriangulator. With GrTriangulator's sweep-order fix, this path triangulates and
// flushes cleanly (directly and via DDL) without abandoning the GrDirectContext.
DEF_GANESH_TEST(GaneshDrawFailure_Bug594831903AAPathFlushes,
                reporter,
                options,
                CtsEnforcement::kNever) {
    if (!(options.fGpuPathRenderers & GpuPathRenderers::kTriangulating)) {
        return;
    }

    GrMockOptions mockOptions;
    mockOptions.fDrawInstancedSupport = true;
    sk_sp<GrDirectContext> dContext = GrDirectContext::MakeMock(&mockOptions, options);
    REPORTER_ASSERT(reporter, dContext);
    if (!dContext) {
        return;
    }

    SkImageInfo info = SkImageInfo::Make(512, 512, kRGBA_8888_SkColorType, kPremul_SkAlphaType,
                                         SkColorSpace::MakeSRGB());
    sk_sp<SkSurface> surface =
            SkSurfaces::RenderTarget(dContext.get(), skgpu::Budgeted::kNo, info, 1, nullptr);
    REPORTER_ASSERT(reporter, surface);
    if (!surface) {
        return;
    }

    const SkMatrix matrix = bug_594831903_matrix();
    const SkPath path = make_bug_594831903_path();

    SkPaint paint;
    paint.setAntiAlias(true);
    paint.setStyle(SkPaint::kFill_Style);
    paint.setColor(SkColorSetRGB(128, 120, 200));

    // Direct draw.
    SkCanvas* canvas = surface->getCanvas();
    canvas->setMatrix(matrix);
    canvas->drawPath(path, paint);

    REPORTER_ASSERT(reporter, skgpu::ganesh::Flush(surface.get()).fSuccess,
                    "flushing a valid 8-quad AA path should succeed");
    REPORTER_ASSERT(reporter, !dContext->abandoned(),
                    "flushing a valid 8-quad AA path should not abandon the context");

    // DDL recording and playback.
    GrSurfaceCharacterization characterization;
    REPORTER_ASSERT(reporter, surface->characterize(&characterization));

    GrDeferredDisplayListRecorder recorder(characterization);
    SkCanvas* ddlCanvas = recorder.getCanvas();
    REPORTER_ASSERT(reporter, ddlCanvas);
    ddlCanvas->setMatrix(matrix);
    ddlCanvas->drawPath(path, paint);
    sk_sp<GrDeferredDisplayList> ddl = recorder.detach();
    REPORTER_ASSERT(reporter, ddl);

    REPORTER_ASSERT(reporter, skgpu::ganesh::DrawDDL(surface, std::move(ddl)));
    REPORTER_ASSERT(reporter, skgpu::ganesh::Flush(surface.get()).fSuccess,
                    "flushing a DDL with a valid 8-quad AA path should succeed");
    REPORTER_ASSERT(reporter, !dContext->abandoned(),
                    "flushing a DDL with a valid 8-quad AA path should not abandon the context");
}

// Non-AA, MSAA, and analytic-AA paths claimed by TriangulatingPathRenderer must fall back cleanly
// to SoftwarePathRenderer when GrTriangulator fails, rather than failing flush and abandoning the
// context.
DEF_GANESH_TEST(GaneshDrawFailure_TriangulatingPathRendererFallback,
                reporter,
                options,
                CtsEnforcement::kNever) {
    if (!(options.fGpuPathRenderers & GpuPathRenderers::kTriangulating) ||
        options.fAllPathsVolatile) {
        return;
    }

    GrMockOptions mockOptions;
    mockOptions.fDrawInstancedSupport = true;
    mockOptions.fConfigOptions[(int)GrColorType::kRGBA_8888].fRenderability =
            GrMockOptions::ConfigOptions::Renderability::kMSAA;
    sk_sp<GrDirectContext> dContext = GrDirectContext::MakeMock(&mockOptions, options);
    REPORTER_ASSERT(reporter, dContext);
    if (!dContext) {
        return;
    }

    constexpr int kDim = 512;
    // Non-volatile star so TriangulatingPathRenderer claims it for non-AA and MSAA fills.
    const SkPath star = make_175_star_path(kDim);
    const SkImageInfo info =
            SkImageInfo::Make(kDim, kDim, kRGBA_8888_SkColorType, kPremul_SkAlphaType);

    // Non-AA on single-sampled surface (GrAAType::kNone) + DDL playback.
    {
        sk_sp<SkSurface> surface =
                SkSurfaces::RenderTarget(dContext.get(), skgpu::Budgeted::kNo, info, 1, nullptr);
        REPORTER_ASSERT(reporter, surface);
        if (!surface) {
            return;
        }

        SkPaint paint;
        paint.setColor(SK_ColorRED);
        paint.setAntiAlias(false);

        surface->getCanvas()->drawPath(star, paint);
        REPORTER_ASSERT(reporter, skgpu::ganesh::Flush(surface.get()).fSuccess,
                        "non-AA TriangulatingPathRenderer fallback should succeed");
        REPORTER_ASSERT(reporter, !dContext->abandoned());

        GrSurfaceCharacterization characterization;
        REPORTER_ASSERT(reporter, surface->characterize(&characterization));

        GrDeferredDisplayListRecorder recorder(characterization);
        recorder.getCanvas()->drawPath(star, paint);
        sk_sp<GrDeferredDisplayList> ddl = recorder.detach();
        REPORTER_ASSERT(reporter, ddl);

        REPORTER_ASSERT(reporter, skgpu::ganesh::DrawDDL(surface, std::move(ddl)));
        REPORTER_ASSERT(reporter, skgpu::ganesh::Flush(surface.get()).fSuccess);
        REPORTER_ASSERT(reporter, !dContext->abandoned());
    }

    // MSAA surface with AA enabled (GrAAType::kMSAA -> falls back to SW kCoverage).
    {
        sk_sp<SkSurface> surface =
                SkSurfaces::RenderTarget(dContext.get(), skgpu::Budgeted::kNo, info, 4, nullptr);
        REPORTER_ASSERT(reporter, surface);
        if (!surface) {
            return;
        }

        SkPaint paint;
        paint.setColor(SK_ColorBLUE);
        paint.setAntiAlias(true);

        surface->getCanvas()->drawPath(star, paint);
        REPORTER_ASSERT(reporter, skgpu::ganesh::Flush(surface.get()).fSuccess,
                        "MSAA TriangulatingPathRenderer fallback should succeed");
        REPORTER_ASSERT(reporter, !dContext->abandoned());
    }

#if defined(GPU_TEST_UTILS) && !defined(SK_ENABLE_OPTIMIZE_SIZE)
    // Analytic AA (GrAAType::kCoverage): invoke TriangulatingPathRenderer directly with its
    // testing-only max verb count raised so the 175-point star hits triangulate_aa() and fails,
    // returning false with fPaint untouched and allowing fallback to SoftwarePathRenderer.
    {
        auto sdc = skgpu::ganesh::SurfaceDrawContext::Make(dContext.get(),
                                                           GrColorType::kRGBA_8888,
                                                           nullptr,
                                                           SkBackingFit::kApprox,
                                                           {kDim, kDim},
                                                           SkSurfaceProps(),
                                                           /*label=*/{},
                                                           /*sampleCnt=*/1,
                                                           skgpu::Mipmapped::kNo,
                                                           GrProtected::kNo,
                                                           kTopLeft_GrSurfaceOrigin);
        REPORTER_ASSERT(reporter, sdc);
        if (sdc) {
            skgpu::ganesh::TriangulatingPathRenderer pr;
            pr.setMaxVerbCount(200);

            GrPaint paint;
            paint.setColor4f({0.f, 1.f, 0.f, 1.f});
            SkIRect clipBounds = SkIRect::MakeWH(kDim, kDim);
            SkMatrix matrix = SkMatrix::I();
            GrStyledShape shape(star, GrStyle::SimpleFill());
            skgpu::ganesh::PathRenderer::DrawPathArgs args{dContext.get(),
                                                           std::move(paint),
                                                           &GrUserStencilSettings::kUnused,
                                                           sdc.get(),
                                                           nullptr,
                                                           &clipBounds,
                                                           &matrix,
                                                           &shape,
                                                           GrAAType::kCoverage,
                                                           false};
            REPORTER_ASSERT(reporter, !pr.drawPath(args),
                            "AA TriangulatingPathRenderer should return false on simplify failure");
            assert_alive(args.fPaint);
            REPORTER_ASSERT(reporter, !sdc->testingOnly_PeekLastOpsTask(),
                            "failed AA TriangulatingPathRenderer should not record any ops");

            skgpu::ganesh::PathRenderer* swPR =
                    dContext->priv().drawingManager()->getSoftwarePathRenderer();
            REPORTER_ASSERT(reporter, swPR->drawPath(args),
                            "SW fallback after AA triangulation failure should succeed");
            REPORTER_ASSERT(reporter, sdc->testingOnly_PeekLastOpsTask() != nullptr,
                            "SW fallback should record an ops task");
            dContext->flushAndSubmit();
            REPORTER_ASSERT(reporter, !dContext->abandoned());
        }
    }
#endif
}

// Verify on real rendering backends that:
// 1. A path that fails GrTriangulator (175-point star) falls back to SoftwarePathRenderer (both
//    direct and via DDL) and renders pixels matching a raster reference without abandoning.
// 2. The b/594831903 AA path succeeds directly in GrAATriangulator (both direct and via DDL),
//    matching raster on interior pixels and matching identically between direct and DDL.
// 3. A simple valid AA concave path routed through TriangulatingPathRenderer's record-time AA
//    triangulation renders identically directly and via DDL.
DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(GaneshDrawFailure_TriangulatingPathRendererFallbackRenders,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNever) {
    if (!(ctxInfo.options().fGpuPathRenderers & GpuPathRenderers::kTriangulating) ||
        ctxInfo.options().fAllPathsVolatile) {
        return;
    }

    GrDirectContext* dContext = ctxInfo.directContext();
    if (dContext->supportsProtectedContent()) {
        // Readback is not supported on protected contexts.
        return;
    }

    const SkImageInfo info =
            SkImageInfo::Make(512, 512, kRGBA_8888_SkColorType, kPremul_SkAlphaType);

    sk_sp<SkSurface> gpuSurface =
            SkSurfaces::RenderTarget(dContext, skgpu::Budgeted::kNo, info, 1, nullptr);
    REPORTER_ASSERT(reporter, gpuSurface);
    if (!gpuSurface) {
        return;
    }

    auto verifyAgainstRef = [&](const SkBitmap& gpuBM, const SkBitmap& refBM, int maxTol,
                                const char* label) {
        int nonBlackPixels = 0;
        int maxDiff = 0;
        for (int y = 0; y < info.height(); ++y) {
            for (int x = 0; x < info.width(); ++x) {
                SkColor gc = gpuBM.getColor(x, y);
                SkColor rc = refBM.getColor(x, y);
                if (gc != SK_ColorBLACK) {
                    ++nonBlackPixels;
                }
                int dr = std::abs(static_cast<int>(SkColorGetR(gc)) -
                                  static_cast<int>(SkColorGetR(rc)));
                int dg = std::abs(static_cast<int>(SkColorGetG(gc)) -
                                  static_cast<int>(SkColorGetG(rc)));
                int db = std::abs(static_cast<int>(SkColorGetB(gc)) -
                                  static_cast<int>(SkColorGetB(rc)));
                int da = std::abs(static_cast<int>(SkColorGetA(gc)) -
                                  static_cast<int>(SkColorGetA(rc)));
                maxDiff = std::max({maxDiff, dr, dg, db, da});
            }
        }
        REPORTER_ASSERT(reporter, nonBlackPixels > 10000,
                        "%s: expected path to render, got %d non-black pixels",
                        label, nonBlackPixels);
        REPORTER_ASSERT(reporter, maxDiff <= maxTol,
                        "%s: expected pixels to match reference within %d, maxDiff=%d",
                        label, maxTol, maxDiff);
    };

    GrSurfaceCharacterization characterization;
    REPORTER_ASSERT(reporter, gpuSurface->characterize(&characterization));

    // 1. Non-AA 175-point star exceeds GrTriangulator's edge-growth limit and falls back to
    // SoftwarePathRenderer. Verify direct and DDL draws match a raster reference.
    {
        const SkPath star = make_175_star_path(info.width());
        SkPaint nonAAPaint;
        nonAAPaint.setAntiAlias(false);
        nonAAPaint.setStyle(SkPaint::kFill_Style);
        nonAAPaint.setColor(SK_ColorRED);

        auto drawStar = [&](SkCanvas* c) {
            c->clear(SK_ColorBLACK);
            c->drawPath(star, nonAAPaint);
        };

        sk_sp<SkSurface> refSurface = SkSurfaces::Raster(info);
        REPORTER_ASSERT(reporter, refSurface);
        drawStar(refSurface->getCanvas());
        SkBitmap refBM;
        refBM.allocPixels(info);
        REPORTER_ASSERT(reporter, refSurface->readPixels(refBM, 0, 0));

        drawStar(gpuSurface->getCanvas());
        REPORTER_ASSERT(reporter, skgpu::ganesh::Flush(gpuSurface.get()).fSuccess);
        REPORTER_ASSERT(reporter, !dContext->abandoned());
        SkBitmap directBM;
        directBM.allocPixels(info);
        REPORTER_ASSERT(reporter, gpuSurface->readPixels(directBM, 0, 0));
        verifyAgainstRef(directBM, refBM, /*maxTol=*/2, "direct non-AA SW fallback");

        GrDeferredDisplayListRecorder recorder(characterization);
        SkCanvas* ddlCanvas = recorder.getCanvas();
        REPORTER_ASSERT(reporter, ddlCanvas);
        drawStar(ddlCanvas);
        sk_sp<GrDeferredDisplayList> ddl = recorder.detach();
        REPORTER_ASSERT(reporter, ddl);

        REPORTER_ASSERT(reporter, skgpu::ganesh::DrawDDL(gpuSurface, std::move(ddl)));
        REPORTER_ASSERT(reporter, skgpu::ganesh::Flush(gpuSurface.get()).fSuccess);
        REPORTER_ASSERT(reporter, !dContext->abandoned());
        SkBitmap ddlBM;
        ddlBM.allocPixels(info);
        REPORTER_ASSERT(reporter, gpuSurface->readPixels(ddlBM, 0, 0));
        verifyAgainstRef(ddlBM, refBM, /*maxTol=*/2, "DDL non-AA SW fallback");
    }

    SkPaint paint;
    paint.setAntiAlias(true);
    paint.setStyle(SkPaint::kFill_Style);
    paint.setColor(SkColorSetRGB(128, 120, 200));

    // 2. b/594831903 AA path succeeds directly in GrAATriangulator (direct and DDL). Verify
    // interior pixels match raster (allowing expected AA edge differences between
    // GrAATriangulator's coverage ramp and raster AA) and direct matches DDL identically.
    {
        const SkMatrix matrix = bug_594831903_matrix();
        const SkPath bugPath = make_bug_594831903_path();

        auto drawBugPath = [&](SkCanvas* c) {
            c->clear(SK_ColorBLACK);
            c->save();
            c->setMatrix(matrix);
            c->drawPath(bugPath, paint);
            c->restore();
        };

        sk_sp<SkSurface> refSurface = SkSurfaces::Raster(info);
        REPORTER_ASSERT(reporter, refSurface);
        drawBugPath(refSurface->getCanvas());
        SkBitmap refBM;
        refBM.allocPixels(info);
        REPORTER_ASSERT(reporter, refSurface->readPixels(refBM, 0, 0));

        drawBugPath(gpuSurface->getCanvas());
        REPORTER_ASSERT(reporter, skgpu::ganesh::Flush(gpuSurface.get()).fSuccess);
        REPORTER_ASSERT(reporter, !dContext->abandoned());
        SkBitmap directBM;
        directBM.allocPixels(info);
        REPORTER_ASSERT(reporter, gpuSurface->readPixels(directBM, 0, 0));

        int nonBlackPixels = 0;
        int interiorDiffs = 0;
        for (int y = 0; y < info.height(); ++y) {
            for (int x = 0; x < info.width(); ++x) {
                SkColor gc = directBM.getColor(x, y);
                SkColor rc = refBM.getColor(x, y);
                if (gc != SK_ColorBLACK) {
                    ++nonBlackPixels;
                }
                bool isInterior = x >= 2 && x + 2 < info.width() && y >= 2 && y + 2 < info.height();
                for (int dy = -2; dy <= 2 && isInterior; ++dy) {
                    for (int dx = -2; dx <= 2; ++dx) {
                        if (refBM.getColor(x + dx, y + dy) != rc) {
                            isInterior = false;
                            break;
                        }
                    }
                }
                if (isInterior) {
                    int dr = std::abs(static_cast<int>(SkColorGetR(gc)) -
                                      static_cast<int>(SkColorGetR(rc)));
                    int dg = std::abs(static_cast<int>(SkColorGetG(gc)) -
                                      static_cast<int>(SkColorGetG(rc)));
                    int db = std::abs(static_cast<int>(SkColorGetB(gc)) -
                                      static_cast<int>(SkColorGetB(rc)));
                    int da = std::abs(static_cast<int>(SkColorGetA(gc)) -
                                      static_cast<int>(SkColorGetA(rc)));
                    if (std::max({dr, dg, db, da}) > 2) {
                        ++interiorDiffs;
                    }
                }
            }
        }
        REPORTER_ASSERT(reporter, nonBlackPixels > 10000,
                        "b/594831903 AA path: expected render, got %d non-black pixels",
                        nonBlackPixels);
        REPORTER_ASSERT(reporter, interiorDiffs == 0,
                        "b/594831903 AA path: expected interior pixels to match raster, %d diffs",
                        interiorDiffs);

        GrDeferredDisplayListRecorder recorder(characterization);
        SkCanvas* ddlCanvas = recorder.getCanvas();
        REPORTER_ASSERT(reporter, ddlCanvas);
        drawBugPath(ddlCanvas);
        sk_sp<GrDeferredDisplayList> ddl = recorder.detach();
        REPORTER_ASSERT(reporter, ddl);

        REPORTER_ASSERT(reporter, skgpu::ganesh::DrawDDL(gpuSurface, std::move(ddl)));
        REPORTER_ASSERT(reporter, skgpu::ganesh::Flush(gpuSurface.get()).fSuccess);
        REPORTER_ASSERT(reporter, !dContext->abandoned());
        SkBitmap ddlBM;
        ddlBM.allocPixels(info);
        REPORTER_ASSERT(reporter, gpuSurface->readPixels(ddlBM, 0, 0));
        verifyAgainstRef(ddlBM, directBM, /*maxTol=*/0, "DDL vs direct b/594831903 AA path");
    }

    // 3. Valid AA concave path larger than AtlasPathRenderer's 256x256 area cap (300x300 = 90,000)
    // and <= 10 verbs, so it takes TriangulatingPathRenderer's record-time AA VertexData path.
    SkPath concaveChevron = SkPathBuilder()
            .moveTo(50.f, 50.f)
            .lineTo(350.f, 50.f)
            .lineTo(200.f, 150.f)
            .lineTo(350.f, 350.f)
            .lineTo(50.f, 350.f)
            .close()
            .detach();

    gpuSurface->getCanvas()->clear(SK_ColorBLACK);
    gpuSurface->getCanvas()->drawPath(concaveChevron, paint);
    REPORTER_ASSERT(reporter, skgpu::ganesh::Flush(gpuSurface.get()).fSuccess);
    REPORTER_ASSERT(reporter, !dContext->abandoned());
    SkBitmap directChevronBM;
    directChevronBM.allocPixels(info);
    REPORTER_ASSERT(reporter, gpuSurface->readPixels(directChevronBM, 0, 0));

    GrDeferredDisplayListRecorder recorder(characterization);
    SkCanvas* ddlCanvas = recorder.getCanvas();
    REPORTER_ASSERT(reporter, ddlCanvas);
    ddlCanvas->clear(SK_ColorBLACK);
    ddlCanvas->drawPath(concaveChevron, paint);
    sk_sp<GrDeferredDisplayList> ddl = recorder.detach();
    REPORTER_ASSERT(reporter, ddl);

    REPORTER_ASSERT(reporter, skgpu::ganesh::DrawDDL(gpuSurface, std::move(ddl)));
    REPORTER_ASSERT(reporter, skgpu::ganesh::Flush(gpuSurface.get()).fSuccess);
    REPORTER_ASSERT(reporter, !dContext->abandoned());
    SkBitmap ddlChevronBM;
    ddlChevronBM.allocPixels(info);
    REPORTER_ASSERT(reporter, gpuSurface->readPixels(ddlChevronBM, 0, 0));
    verifyAgainstRef(ddlChevronBM, directChevronBM, /*maxTol=*/0, "DDL vs direct AA chevron");
}
#endif  // !defined(SK_ENABLE_OPTIMIZE_SIZE)
