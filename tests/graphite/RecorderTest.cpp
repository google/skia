/*
 * Copyright 2022 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "tests/Test.h"

#include "include/core/SkAlphaType.h"
#include "include/core/SkBitmap.h"
#include "include/core/SkBlendMode.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkColorType.h"
#include "include/core/SkImageFilter.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkPaint.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkString.h"
#include "include/core/SkSurface.h"
#include "include/effects/SkImageFilters.h"
#include "include/gpu/graphite/Context.h"
#include "include/gpu/graphite/Recorder.h"
#include "include/gpu/graphite/Recording.h"
#include "include/gpu/graphite/Surface.h"
#include "src/core/SkCanvasPriv.h"
#include "src/gpu/SkBackingFit.h"
#include "src/gpu/graphite/ContextPriv.h"
#include "src/gpu/graphite/Device.h"
#include "src/gpu/graphite/RecorderPriv.h"
#include "src/gpu/graphite/ResourceTypes.h"
#include "src/gpu/graphite/Texture.h"
#include "src/gpu/graphite/TextureProxy.h"
#include "src/gpu/graphite/TextureProxyView.h"
#include "src/gpu/graphite/task/Task.h"

using namespace skgpu::graphite;
using Mipmapped = skgpu::Mipmapped;

// Tests to make sure the managing of back pointers between Recorder and Device all work properly.
DEF_GRAPHITE_TEST_FOR_ALL_CONTEXTS(RecorderDevicePtrTest, reporter, context,
                                   CtsEnforcement::kApiLevel_202404) {
    std::unique_ptr<Recorder> recorder = context->makeRecorder();

    SkImageInfo info = SkImageInfo::Make({16, 16}, kRGBA_8888_SkColorType, kPremul_SkAlphaType);

    // Add multiple devices to later test different patterns of destruction.
    sk_sp<Device> device1 = Device::Make(recorder.get(),
                                         info,
                                         skgpu::Budgeted::kYes,
                                         Mipmapped::kNo,
                                         SkBackingFit::kExact,
                                         SkSurfaceProps(),
                                         LoadOp::kClear,
                                         "RecorderTestTexture");
    sk_sp<Device> device2 = Device::Make(recorder.get(),
                                         info,
                                         skgpu::Budgeted::kYes,
                                         Mipmapped::kNo,
                                         SkBackingFit::kExact,
                                         SkSurfaceProps(),
                                         LoadOp::kClear,
                                         "RecorderTestTexture");
    sk_sp<Device> device3 = Device::Make(recorder.get(),
                                         info,
                                         skgpu::Budgeted::kYes,
                                         Mipmapped::kNo,
                                         SkBackingFit::kExact,
                                         SkSurfaceProps(),
                                         LoadOp::kClear,
                                         "RecorderTestTexture");
    sk_sp<Device> device4 = Device::Make(recorder.get(),
                                         info,
                                         skgpu::Budgeted::kYes,
                                         Mipmapped::kNo,
                                         SkBackingFit::kExact,
                                         SkSurfaceProps(),
                                         LoadOp::kClear,
                                         "RecorderTestTexture");
    REPORTER_ASSERT(reporter, device1->recorder() == recorder.get());
    REPORTER_ASSERT(reporter, device2->recorder() == recorder.get());
    REPORTER_ASSERT(reporter, device3->recorder() == recorder.get());
    REPORTER_ASSERT(reporter, device4->recorder() == recorder.get());
    REPORTER_ASSERT(reporter, recorder->priv().deviceIsRegistered(device1.get()));
    REPORTER_ASSERT(reporter, recorder->priv().deviceIsRegistered(device2.get()));
    REPORTER_ASSERT(reporter, recorder->priv().deviceIsRegistered(device3.get()));
    REPORTER_ASSERT(reporter, recorder->priv().deviceIsRegistered(device4.get()));

    // Test freeing a device in the middle, marking it as immutable as ~Surface() our FilterResult
    // would when done with the device.
    device2->setImmutable();
    REPORTER_ASSERT(reporter, device2->recorder() == nullptr);
    REPORTER_ASSERT(reporter, device2->unique()); // Only the test holds a ref now
    REPORTER_ASSERT(reporter, !recorder->priv().deviceIsRegistered(device2.get()));
    device2.reset();

    REPORTER_ASSERT(reporter, recorder->priv().deviceIsRegistered(device1.get()));
    REPORTER_ASSERT(reporter, recorder->priv().deviceIsRegistered(device3.get()));
    REPORTER_ASSERT(reporter, recorder->priv().deviceIsRegistered(device4.get()));

    // Test freeing a device that wasn't marked as immutable, which should have its ref dropped
    // automatically when the recorder flushes.
    Device* dev4Ptr = device4.get();
    device4.reset();
    REPORTER_ASSERT(reporter, dev4Ptr->unique()); // The recorder holds a ref still
    REPORTER_ASSERT(reporter, recorder->priv().deviceIsRegistered(dev4Ptr));
    recorder->priv().flushTrackedDevices(
            SK_DUMP_TASKS_CODE("RecorderTest")); // should delete device4 now
    REPORTER_ASSERT(reporter, !recorder->priv().deviceIsRegistered(dev4Ptr));

    REPORTER_ASSERT(reporter, recorder->priv().deviceIsRegistered(device1.get()));
    REPORTER_ASSERT(reporter, recorder->priv().deviceIsRegistered(device3.get()));

    // Delete the recorder and make sure remaining devices no longer have a valid recorder.
    recorder.reset();
    REPORTER_ASSERT(reporter, device1->recorder() == nullptr);
    REPORTER_ASSERT(reporter, device3->recorder() == nullptr);

    // Make sure freeing Devices after recorder doesn't cause any crash. This would get checked
    // naturually when these devices go out of scope, but manually reseting will give us a better
    // stack trace if something does go wrong.
    device1.reset();
    device3.reset();
}

// Tests to make sure the Recorders can override the ordering requirement.
DEF_GRAPHITE_TEST_FOR_ALL_CONTEXTS(RecorderOrderingTest, reporter, context,
                                   CtsEnforcement::kNever) {
    std::unique_ptr<Recorder> orderedRecorder, unorderedRecorder;

    if (context->priv().caps()->requireOrderedRecordings()) {
        orderedRecorder = context->makeRecorder();
        RecorderOptions opts;
        opts.fRequireOrderedRecordings = false;
        unorderedRecorder = context->makeRecorder(opts);
    } else {
        RecorderOptions opts;
        opts.fRequireOrderedRecordings = true;
        orderedRecorder = context->makeRecorder(opts);
        unorderedRecorder = context->makeRecorder();
    }

    auto insert = [context](Recording* r) {
        InsertRecordingInfo info;
        info.fRecording = r;
        return context->insertRecording(info);
    };

    std::unique_ptr<Recording> o1 = orderedRecorder->snap();
    std::unique_ptr<Recording> o2 = orderedRecorder->snap();
    std::unique_ptr<Recording> o3 = orderedRecorder->snap();

    std::unique_ptr<Recording> u1 = unorderedRecorder->snap();
    std::unique_ptr<Recording> u2 = unorderedRecorder->snap();

    // Unordered insertion of an unordered Recorder succeeds.
    // NOTE: These Recordings are all out-of-order with respect to orderedRecorder, which had been
    // snapped multiple times before unorderedRecorder. That is always allowed.
    REPORTER_ASSERT(reporter, insert(u2.get()));
    REPORTER_ASSERT(reporter, insert(u1.get()));

    // Unordered insertion of an ordered Recorder fails
    REPORTER_ASSERT(reporter, insert(o1.get())); // succeeds (first insertion)
    REPORTER_ASSERT(reporter, !insert(o3.get())); // fails for out of order
    REPORTER_ASSERT(reporter, insert(o2.get())); // succeeds and recovers
    REPORTER_ASSERT(reporter, insert(o3.get())); // now in order success
}

// Test to make sure inserting a null Recording (e.g. Recorder::snap() failed and the client didn't
// check it) returns the correct invalid status.
DEF_GRAPHITE_TEST_FOR_ALL_CONTEXTS(NullRecordingInsertTest, reporter, context,
                                   CtsEnforcement::kNever) {
    struct FinishProcContext {
        skiatest::Reporter* fReporter;
        bool fFinishProcCalled = false;
    } finishProcContext{reporter};

    InsertRecordingInfo info;
    info.fRecording = nullptr; // Set to null to simulate a Recorder::snap() failure.
    info.fFinishedContext = &finishProcContext;
    info.fFinishedProc = [](void* ctx, skgpu::CallbackResult result) {
        FinishProcContext* finishProcContext = static_cast<FinishProcContext*>(ctx);
        REPORTER_ASSERT(finishProcContext->fReporter, result == skgpu::CallbackResult::kFailed);
        finishProcContext->fFinishProcCalled = true;
    };

    InsertStatus status = context->insertRecording(info); // Should not crash on the null Recording!
    REPORTER_ASSERT(reporter, status == InsertStatus::kInvalidRecording);
    REPORTER_ASSERT(reporter, finishProcContext.fFinishProcCalled);
}

DEF_GRAPHITE_TEST_FOR_ALL_CONTEXTS(InsertRecordingPendingCountsTest, reporter, context,
                                   CtsEnforcement::kNever) {
    std::unique_ptr<Recorder> recorder = context->makeRecorder();

    // 1. Inserting an empty recording first should return zero pending commands and passes.
    std::unique_ptr<Recording> emptyRecording1 = recorder->snap();
    REPORTER_ASSERT(reporter, emptyRecording1);

    InsertStatus status0 = context->insertRecording({emptyRecording1.get()});
    REPORTER_ASSERT(reporter, status0 == InsertStatus::kSuccess);
    REPORTER_ASSERT(reporter, status0.numPendingCommands() == 0);
    REPORTER_ASSERT(reporter, status0.numPendingPasses() == 0);

    // 2. Create a non-empty recording by drawing to a surface.
    SkImageInfo info = SkImageInfo::Make({16, 16}, kRGBA_8888_SkColorType, kPremul_SkAlphaType);
    sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(recorder.get(), info);
    REPORTER_ASSERT(reporter, surface);
    surface->getCanvas()->clear(SkColors::kRed);

    std::unique_ptr<Recording> nonEmptyRecording = recorder->snap();
    REPORTER_ASSERT(reporter, nonEmptyRecording);

    InsertStatus status1 = context->insertRecording({nonEmptyRecording.get()});
    REPORTER_ASSERT(reporter, status1 == InsertStatus::kSuccess);
    REPORTER_ASSERT(reporter, status1.numPendingCommands() > 0);
    REPORTER_ASSERT(reporter, status1.numPendingPasses() > 0);

    int pendingCommands = status1.numPendingCommands();
    int pendingPasses = status1.numPendingPasses();

    // 3. Inserting an empty recording afterwards should not change the pending commands/passes.
    std::unique_ptr<Recording> emptyRecording2 = recorder->snap();
    REPORTER_ASSERT(reporter, emptyRecording2);

    InsertStatus status2 = context->insertRecording({emptyRecording2.get()});
    REPORTER_ASSERT(reporter, status2 == InsertStatus::kSuccess);
    REPORTER_ASSERT(reporter, status2.numPendingCommands() == pendingCommands);
    REPORTER_ASSERT(reporter, status2.numPendingPasses() == pendingPasses);
}

// Verifies that an open saveLayer that was already read once within a Recording (e.g. via a nested
// backdrop-filter layer or kInitWithPrevious_SaveLayerFlag) does not record fLastTask until
// setImmutable() runs, and is NOT instantiated as Shareable::kScratch when Recorder::snap() runs
// before the outer layer is restored.
DEF_GRAPHITE_TEST_FOR_RENDERING_CONTEXTS(RecorderOpenLayerBackdropScratchTest,
                                         reporter,
                                         context,
                                         CtsEnforcement::kNextRelease) {
    if (context->supportsProtectedContent()) {
        return;
    }

    auto snapAndInsert = [&](Recorder* recorder) {
        std::unique_ptr<Recording> rec = recorder->snap();
        REPORTER_ASSERT(reporter, rec != nullptr);
        if (rec) {
            InsertRecordingInfo info;
            info.fRecording = rec.get();
            REPORTER_ASSERT(reporter, context->insertRecording(info) == InsertStatus::kSuccess);
        }
    };

    const SkImageInfo ii =
            SkImageInfo::Make({256, 256}, kRGBA_8888_SkColorType, kPremul_SkAlphaType);

    for (bool useBackdropFilter : {true, false}) {
        skiatest::ReporterContext subtest(
                reporter, SkString(useBackdropFilter ? "backdrop filter" : "init with previous"));

        std::unique_ptr<Recorder> recorder = context->makeRecorder();

        sk_sp<SkSurface> surfaceA = SkSurfaces::RenderTarget(recorder.get(), ii);
        sk_sp<SkSurface> surfaceB = SkSurfaces::RenderTarget(recorder.get(), ii);
        REPORTER_ASSERT(reporter, surfaceA && surfaceB);
        if (!surfaceA || !surfaceB) {
            return;
        }

        SkCanvas* canvasA = surfaceA->getCanvas();
        SkCanvas* canvasB = surfaceB->getCanvas();

        // Recording 1: Open a 256x256 outer layer on surfaceA, fill it blue, trigger an
        // intra-recording read via an inner layer, close ONLY the inner layer, and leave the outer
        // layer open across Recorder::snap().
        canvasA->saveLayer(nullptr, nullptr);
        canvasA->drawColor(SK_ColorBLUE, SkBlendMode::kSrc);

        const Device* outerLayerDevice =
                static_cast<const Device*>(SkCanvasPriv::TopDevice(canvasA));
        REPORTER_ASSERT(reporter, outerLayerDevice && outerLayerDevice->isScratchDevice());

        canvasA->save();
        canvasA->clipRect(SkRect::MakeWH(16, 16));
        sk_sp<SkImageFilter> blur =
                useBackdropFilter ? SkImageFilters::Blur(1.0f, 1.0f, nullptr) : nullptr;
        SkCanvas::SaveLayerFlags flags =
                useBackdropFilter ? 0 : SkCanvas::kInitWithPrevious_SaveLayerFlag;
        canvasA->saveLayer(SkCanvas::SaveLayerRec(nullptr, nullptr, blur.get(), flags));
        canvasA->restore(); // restores inner layer back into outer layer
        canvasA->restore(); // restores clip

        // While outer layer is still open (mutable), it must not record fLastTask.
        REPORTER_ASSERT(reporter, !outerLayerDevice->isImmutable());
        REPORTER_ASSERT(reporter, outerLayerDevice->lastDrawTask() == nullptr);

        snapAndInsert(recorder.get());

        // The open outer layer must have been instantiated as a private (Shareable::kNo) texture.
        const TextureProxy* outerProxy = outerLayerDevice->target().proxy();
        REPORTER_ASSERT(reporter, outerProxy->isInstantiated());
        if (outerProxy->isInstantiated()) {
            REPORTER_ASSERT(reporter, outerProxy->texture()->shareable() == Shareable::kNo);
        }

        // Recording 2: Draw a balanced same-sized saveLayer on surfaceB filled red. If the outer
        // layer's texture were incorrectly Shareable::kScratch, surfaceB would alias and overwrite
        // it with red.
        canvasB->saveLayer(nullptr, nullptr);
        canvasB->drawColor(SK_ColorRED, SkBlendMode::kSrc);
        canvasB->restore();

        snapAndInsert(recorder.get());

        // Recording 3: Restore the outer layer on surfaceA and snap.
        canvasA->restore();
        snapAndInsert(recorder.get());

        SkBitmap bmpA;
        bmpA.allocPixels(ii);
        REPORTER_ASSERT(reporter, surfaceA->readPixels(bmpA, 0, 0));
        SkColor pixelA = bmpA.getColor(128, 128);
        REPORTER_ASSERT(reporter,
                        pixelA == SK_ColorBLUE,
                        "Expected blue (%08x) in outer layer, got %08x",
                        SK_ColorBLUE,
                        pixelA);

        SkBitmap bmpB;
        bmpB.allocPixels(ii);
        REPORTER_ASSERT(reporter, surfaceB->readPixels(bmpB, 0, 0));
        SkColor pixelB = bmpB.getColor(128, 128);
        REPORTER_ASSERT(reporter,
                        pixelB == SK_ColorRED,
                        "Expected red (%08x) in surfaceB, got %08x",
                        SK_ColorRED,
                        pixelB);
    }
}

// Verifies multiple intra-recording backdrop reads, open nested layers, discarded open layers in
// the same Recording, and balanced layer scratch reuse.
DEF_GRAPHITE_TEST_FOR_RENDERING_CONTEXTS(RecorderOpenLayerVariantsScratchTest,
                                         reporter,
                                         context,
                                         CtsEnforcement::kNextRelease) {
    if (context->supportsProtectedContent()) {
        return;
    }

    auto snapAndInsert = [&](Recorder* recorder) {
        std::unique_ptr<Recording> rec = recorder->snap();
        REPORTER_ASSERT(reporter, rec != nullptr);
        if (rec) {
            InsertRecordingInfo info;
            info.fRecording = rec.get();
            REPORTER_ASSERT(reporter, context->insertRecording(info) == InsertStatus::kSuccess);
        }
    };

    const SkImageInfo ii =
            SkImageInfo::Make({256, 256}, kRGBA_8888_SkColorType, kPremul_SkAlphaType);

    // Subtest 1: Two nested backdrop reads + same-Recording balanced sibling layer on surfaceB.
    {
        skiatest::ReporterContext subtest(reporter, SkString("two reads + same-recording sibling"));
        std::unique_ptr<Recorder> recorder = context->makeRecorder();
        sk_sp<SkSurface> surfaceA = SkSurfaces::RenderTarget(recorder.get(), ii);
        sk_sp<SkSurface> surfaceB = SkSurfaces::RenderTarget(recorder.get(), ii);
        SkCanvas* canvasA = surfaceA->getCanvas();
        SkCanvas* canvasB = surfaceB->getCanvas();

        canvasA->saveLayer(nullptr, nullptr);
        canvasA->drawColor(SK_ColorBLUE, SkBlendMode::kSrc);
        const Device* outerDev = static_cast<const Device*>(SkCanvasPriv::TopDevice(canvasA));

        sk_sp<SkImageFilter> blur = SkImageFilters::Blur(1.0f, 1.0f, nullptr);
        for (int i = 0; i < 2; ++i) {
            canvasA->save();
            canvasA->clipRect(SkRect::MakeXYWH(i * 20.0f, 0.0f, 16.0f, 16.0f));
            canvasA->saveLayer(SkCanvas::SaveLayerRec(nullptr, nullptr, blur.get(), 0));
            canvasA->restore();
            canvasA->restore();
        }

        // In the SAME Recording, surfaceB opens and closes a same-sized layer filled red.
        canvasB->saveLayer(nullptr, nullptr);
        canvasB->drawColor(SK_ColorRED, SkBlendMode::kSrc);
        canvasB->restore();

        snapAndInsert(recorder.get());

        REPORTER_ASSERT(reporter, outerDev->target().proxy()->isInstantiated());
        if (outerDev->target().proxy()->isInstantiated()) {
            REPORTER_ASSERT(reporter,
                            outerDev->target().proxy()->texture()->shareable() == Shareable::kNo);
        }

        // Also perform one more backdrop read after outerDev transitioned to non-scratch.
        canvasA->save();
        canvasA->clipRect(SkRect::MakeXYWH(40.0f, 0.0f, 16.0f, 16.0f));
        canvasA->saveLayer(SkCanvas::SaveLayerRec(nullptr, nullptr, blur.get(), 0));
        canvasA->restore();
        canvasA->restore();

        canvasA->restore();
        snapAndInsert(recorder.get());

        SkBitmap bmpA, bmpB;
        bmpA.allocPixels(ii);
        bmpB.allocPixels(ii);
        REPORTER_ASSERT(reporter, surfaceA->readPixels(bmpA, 0, 0));
        REPORTER_ASSERT(reporter, surfaceB->readPixels(bmpB, 0, 0));
        REPORTER_ASSERT(reporter, bmpA.getColor(128, 128) == SK_ColorBLUE);
        REPORTER_ASSERT(reporter, bmpB.getColor(128, 128) == SK_ColorRED);
    }

    // Subtest 2: Both outer and inner backdrop layers remain open across snap().
    {
        skiatest::ReporterContext subtest(reporter, SkString("both outer and inner open"));
        std::unique_ptr<Recorder> recorder = context->makeRecorder();
        sk_sp<SkSurface> surfaceA = SkSurfaces::RenderTarget(recorder.get(), ii);
        sk_sp<SkSurface> surfaceB = SkSurfaces::RenderTarget(recorder.get(), ii);
        SkCanvas* canvasA = surfaceA->getCanvas();
        SkCanvas* canvasB = surfaceB->getCanvas();

        canvasA->saveLayer(nullptr, nullptr);
        canvasA->drawColor(SK_ColorBLUE, SkBlendMode::kSrc);
        const Device* outerDev = static_cast<const Device*>(SkCanvasPriv::TopDevice(canvasA));

        sk_sp<SkImageFilter> blur = SkImageFilters::Blur(1.0f, 1.0f, nullptr);
        canvasA->saveLayer(SkCanvas::SaveLayerRec(nullptr, nullptr, blur.get(), 0));
        const Device* innerDev = static_cast<const Device*>(SkCanvasPriv::TopDevice(canvasA));
        SkPaint greenPaint;
        greenPaint.setColor(SK_ColorGREEN);
        canvasA->drawRect(SkRect::MakeWH(64, 64), greenPaint);

        snapAndInsert(recorder.get());

        REPORTER_ASSERT(reporter, outerDev->target().proxy()->isInstantiated());
        REPORTER_ASSERT(reporter, innerDev->target().proxy()->isInstantiated());
        if (outerDev->target().proxy()->isInstantiated()) {
            REPORTER_ASSERT(reporter,
                            outerDev->target().proxy()->texture()->shareable() == Shareable::kNo);
        }
        if (innerDev->target().proxy()->isInstantiated()) {
            REPORTER_ASSERT(reporter,
                            innerDev->target().proxy()->texture()->shareable() == Shareable::kNo);
        }

        // Same-sized victim layer in Recording 2.
        canvasB->saveLayer(nullptr, nullptr);
        canvasB->drawColor(SK_ColorRED, SkBlendMode::kSrc);
        canvasB->restore();
        snapAndInsert(recorder.get());

        canvasA->restore(); // close inner
        canvasA->restore(); // close outer
        snapAndInsert(recorder.get());

        SkBitmap bmpA;
        bmpA.allocPixels(ii);
        REPORTER_ASSERT(reporter, surfaceA->readPixels(bmpA, 0, 0));
        REPORTER_ASSERT(reporter, bmpA.getColor(16, 16) == SK_ColorGREEN);
        REPORTER_ASSERT(reporter, bmpA.getColor(128, 128) == SK_ColorBLUE);
    }

    // Subtest 3: Discarded outer layer with a kInitWithPrevious read whose second DrawTask
    // (drawing the restored inner layer back into outer) is flushed after a sibling surface's
    // balanced layer in the SAME Recording. The outer texture must not be returned early and
    // aliased by the sibling layer.
    {
        skiatest::ReporterContext subtest(reporter, SkString("discarded layer write protection"));
        std::unique_ptr<Recorder> recorder = context->makeRecorder();
        sk_sp<SkSurface> surfaceA = SkSurfaces::RenderTarget(recorder.get(), ii);
        SkCanvas* canvasA = surfaceA->getCanvas();

        canvasA->saveLayer(nullptr, nullptr);
        canvasA->drawColor(SK_ColorBLUE, SkBlendMode::kSrc);

        // Full-size inner layer reading outer via kInitWithPrevious, partially painting green so
        // the backdrop draw isn't elided by a fullscreen kSrc clear, and restoring back into outer.
        canvasA->saveLayer(SkCanvas::SaveLayerRec(
                nullptr, nullptr, nullptr, SkCanvas::kInitWithPrevious_SaveLayerFlag));
        SkPaint greenPaint;
        greenPaint.setColor(SK_ColorGREEN);
        canvasA->drawRect(SkRect::MakeXYWH(10, 10, 236, 236), greenPaint);
        canvasA->restore();

        // Create surfaceB AFTER outer layer so flushTrackedDevices() flushes outer
        // (DrawTask_outer_2) BEFORE flushing surfaceB (which reads surfaceB's victim layer).
        sk_sp<SkSurface> surfaceB = SkSurfaces::RenderTarget(recorder.get(), ii);
        SkCanvas* canvasB = surfaceB->getCanvas();
        canvasB->saveLayer(nullptr, nullptr);
        canvasB->drawColor(SK_ColorRED, SkBlendMode::kSrc);
        canvasB->restore();

        // Drop surfaceA without restoring the outer layer (~SkCanvas discards it). Its pending
        // green write still gets flushed during Recorder::snap(), before surfaceB's final read.
        surfaceA.reset();

        snapAndInsert(recorder.get());

        SkBitmap bmpB;
        bmpB.allocPixels(ii);
        REPORTER_ASSERT(reporter, surfaceB->readPixels(bmpB, 0, 0));
        SkColor pixelB = bmpB.getColor(128, 128);
        REPORTER_ASSERT(reporter,
                        pixelB == SK_ColorRED,
                        "Sibling surfaceB was clobbered: expected red (%08x), got %08x",
                        SK_ColorRED,
                        pixelB);
    }

    // Subtest 4: Balanced saveLayer with a nested backdrop read still reuses Shareable::kScratch.
    {
        skiatest::ReporterContext subtest(reporter, SkString("balanced layer with backdrop"));
        std::unique_ptr<Recorder> recorder = context->makeRecorder();
        sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(recorder.get(), ii);
        SkCanvas* canvas = surface->getCanvas();

        canvas->saveLayer(nullptr, nullptr);
        canvas->drawColor(SK_ColorBLUE, SkBlendMode::kSrc);
        const Device* outerDev = static_cast<const Device*>(SkCanvasPriv::TopDevice(canvas));
        sk_sp<TextureProxy> outerProxy = outerDev->target().refProxy();

        canvas->save();
        canvas->clipRect(SkRect::MakeWH(16, 16));
        sk_sp<SkImageFilter> blur = SkImageFilters::Blur(1.0f, 1.0f, nullptr);
        canvas->saveLayer(SkCanvas::SaveLayerRec(nullptr, nullptr, blur.get(), 0));
        SkPaint greenPaint;
        greenPaint.setColor(SK_ColorGREEN);
        canvas->drawRect(SkRect::MakeXYWH(4, 4, 8, 8), greenPaint);
        canvas->restore();
        canvas->restore();

        canvas->restore();
        snapAndInsert(recorder.get());

        REPORTER_ASSERT(reporter, outerProxy->isInstantiated());
        if (outerProxy->isInstantiated()) {
            REPORTER_ASSERT(reporter, outerProxy->texture()->shareable() == Shareable::kScratch);
        }

        SkBitmap bmp;
        bmp.allocPixels(ii);
        REPORTER_ASSERT(reporter, surface->readPixels(bmp, 0, 0));
        REPORTER_ASSERT(reporter, bmp.getColor(8, 8) == SK_ColorGREEN);
        REPORTER_ASSERT(reporter, bmp.getColor(128, 128) == SK_ColorBLUE);
    }
}

