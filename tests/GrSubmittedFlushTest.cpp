/*
 * Copyright 2020 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkAlphaType.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkColorType.h"
#include "include/core/SkImage.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPath.h"
#include "include/core/SkPoint.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkSurface.h"
#include "include/core/SkTypes.h"
#include "include/gpu/GpuTypes.h"
#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/ganesh/GrTypes.h"
#include "include/gpu/ganesh/SkSurfaceGanesh.h"
#include "src/gpu/ganesh/GrDirectContextPriv.h"
#include "tests/CtsEnforcement.h"
#include "tests/Test.h"

struct GrContextOptions;

using namespace sk_gpu_test;

namespace {
struct SubmittedInfo {
    int* fCount;
    bool* fSuccess;
    GrDirectContext* fContextToAbandon = nullptr;
    bool* fDrawingManagerNullAfterAbandon = nullptr;
};
}  // namespace

static void testing_submitted_proc(void* ctx, bool success) {
    SubmittedInfo* info = (SubmittedInfo*)ctx;
    *info->fCount += 1;
    *info->fSuccess = success;
    if (info->fContextToAbandon) {
        info->fContextToAbandon->abandonContext();
        if (info->fDrawingManagerNullAfterAbandon) {
            *info->fDrawingManagerNullAfterAbandon =
                    info->fContextToAbandon->priv().drawingManager() == nullptr;
        }
    }
}

static void testing_finished_proc(void* ctx) {
    int* count = static_cast<int*>(ctx);
    *count += 1;
}

DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(FlushSubmittedProcTest,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kApiLevel_T) {
    auto ctx = ctxInfo.directContext();

    SkImageInfo info = SkImageInfo::Make(8, 8, kRGBA_8888_SkColorType, kPremul_SkAlphaType);
    sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(ctx, skgpu::Budgeted::kNo, info);
    SkCanvas* canvas = surface->getCanvas();

    canvas->clear(SK_ColorGREEN);

    int submittedCount = 0;
    bool submittedSuccess = false;
    SubmittedInfo submittedInfo = { &submittedCount, &submittedSuccess };

    GrFlushInfo flushInfo;
    flushInfo.fSubmittedProc = testing_submitted_proc;
    flushInfo.fSubmittedContext = &submittedInfo;

    ctx->flush(flushInfo);
    REPORTER_ASSERT(reporter, submittedCount == 0);

    ctx->submit();
    REPORTER_ASSERT(reporter, submittedCount == 1);
    REPORTER_ASSERT(reporter, submittedSuccess);

    // There should be no work so if we flush again the submittedProc should be called immediately
    ctx->flush(surface.get(), SkSurfaces::BackendSurfaceAccess::kNoAccess, flushInfo);
    REPORTER_ASSERT(reporter, submittedCount == 2);
    REPORTER_ASSERT(reporter, submittedSuccess);

    // However, flushing the context we don't do any checks of work so we still require submit to be
    // called in order for the callback to trigger.
    ctx->flush(flushInfo);
    REPORTER_ASSERT(reporter, submittedCount == 2);

    ctx->submit();
    REPORTER_ASSERT(reporter, submittedCount == 3);
    REPORTER_ASSERT(reporter, submittedSuccess);

    // Testing that doing multiple flushes before a submit triggers both submittedProcs to be called
    canvas->clear(SK_ColorBLUE);
    ctx->flush(surface.get(), SkSurfaces::BackendSurfaceAccess::kNoAccess, flushInfo);
    REPORTER_ASSERT(reporter, submittedCount == 3);
    canvas->clear(SK_ColorRED);
    ctx->flush(surface.get(), SkSurfaces::BackendSurfaceAccess::kNoAccess, flushInfo);
    REPORTER_ASSERT(reporter, submittedCount == 3);
    ctx->submit();

    REPORTER_ASSERT(reporter, submittedCount == 5);
    REPORTER_ASSERT(reporter, submittedSuccess);

    // Test an abandoned context to get a failed submit immediately when flush is called
    canvas->clear(SK_ColorCYAN);
    ctx->abandonContext();
    ctx->flush(surface.get(), SkSurfaces::BackendSurfaceAccess::kNoAccess, flushInfo);
    REPORTER_ASSERT(reporter, submittedCount == 6);
    REPORTER_ASSERT(reporter, !submittedSuccess);
    ctx->flush(flushInfo);
    REPORTER_ASSERT(reporter, submittedCount == 7);
    REPORTER_ASSERT(reporter, !submittedSuccess);
}

// Verify that abandoning the context from a callback triggered by a mid-flush submitToGpu() inside
// GrDrawingManager::executeRenderTasks defers GrDrawingManager destruction until scope exit
// without UAFing GrDrawingManager, its fDAG, or its fTokenTracker.
DEF_GANESH_TEST_FOR_ALL_CONTEXTS(FlushAbandonMidExecuteRenderTasks,
                                 reporter,
                                 ctxInfo,
                                 CtsEnforcement::kNextRelease) {
    GrDirectContext* ctx = ctxInfo.directContext();

    const SkImageInfo info = SkImageInfo::Make(8, 8, kRGBA_8888_SkColorType, kPremul_SkAlphaType);
    sk_sp<SkSurface> s1 = SkSurfaces::RenderTarget(ctx, skgpu::Budgeted::kNo, info);
    sk_sp<SkSurface> s2 = SkSurfaces::RenderTarget(ctx, skgpu::Budgeted::kNo, info);
    REPORTER_ASSERT(reporter, s1 && s2);
    if (!s1 || !s2) {
        return;
    }

    s1->getCanvas()->clear(SK_ColorGREEN);

    // Queue a SubmittedProc without submitting; it will fire on the mid-flush submitToGpu() once
    // kMaxRenderTasksBeforeFlush (100) tasks execute.
    int abandonCount = 0;
    bool abandonSuccess = false;
    bool drawingManagerNullAfterAbandon = false;
    SubmittedInfo abandonInfo = {
            .fCount = &abandonCount,
            .fSuccess = &abandonSuccess,
            .fContextToAbandon = ctx,
            .fDrawingManagerNullAfterAbandon = &drawingManagerNullAfterAbandon,
    };

    const GrFlushInfo abandonFlushInfo = {
            .fSubmittedProc = testing_submitted_proc,
            .fSubmittedContext = &abandonInfo,
    };
    ctx->flush(abandonFlushInfo);
    REPORTER_ASSERT(reporter, abandonCount == 0);

    // Chain >100 dependent OpsTasks (cannot be reordered/merged) with AA convex path draws so
    // GrOpFlushState has unexecuted draws/tokens remaining when abandonment occurs.
    const SkPath triangle = SkPath::Polygon({{{1, 1}, {7, 1}, {4, 7}}}, true);
    SkPaint paint;
    paint.setAntiAlias(true);
    paint.setColor(SK_ColorBLUE);
    for (int i = 0; i < 60; ++i) {
        s2->getCanvas()->drawImage(s1->makeImageSnapshot(), 0, 0);
        s2->getCanvas()->drawPath(triangle, paint);
        s1->getCanvas()->drawImage(s2->makeImageSnapshot(), 0, 0);
        s1->getCanvas()->drawPath(triangle, paint);
    }

    int outerSubmittedCount = 0;
    bool outerSubmittedSuccess = true;
    SubmittedInfo outerSubmittedInfo = {
            .fCount = &outerSubmittedCount,
            .fSuccess = &outerSubmittedSuccess,
    };
    int outerFinishedCount = 0;

    const GrFlushInfo outerFlushInfo = {
            .fFinishedProc = testing_finished_proc,
            .fFinishedContext = &outerFinishedCount,
            .fSubmittedProc = testing_submitted_proc,
            .fSubmittedContext = &outerSubmittedInfo,
    };

    const GrSemaphoresSubmitted submitted = ctx->flush(outerFlushInfo);

    REPORTER_ASSERT(reporter, abandonCount == 1);
    REPORTER_ASSERT(reporter, abandonSuccess);
    REPORTER_ASSERT(reporter, drawingManagerNullAfterAbandon);
    REPORTER_ASSERT(reporter, ctx->abandoned());
    REPORTER_ASSERT(reporter, ctx->priv().drawingManager() == nullptr);
    REPORTER_ASSERT(reporter, submitted == GrSemaphoresSubmitted::kNo);
    REPORTER_ASSERT(reporter, outerSubmittedCount == 1);
    REPORTER_ASSERT(reporter, !outerSubmittedSuccess);
    REPORTER_ASSERT(reporter, outerFinishedCount == 1);
}
