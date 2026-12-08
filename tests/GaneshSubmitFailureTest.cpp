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
#include "include/core/SkColorSpace.h"
#include "include/core/SkColorType.h"
#include "include/core/SkImage.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkPaint.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkSamplingOptions.h"
#include "include/core/SkSurface.h"
#include "include/core/SkSurfaceProps.h"
#include "include/core/SkTypes.h"
#include "include/gpu/GpuTypes.h"
#include "include/gpu/ganesh/GrBackendSurface.h"
#include "include/gpu/ganesh/GrContextOptions.h"
#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/ganesh/GrTypes.h"
#include "include/gpu/ganesh/SkSurfaceGanesh.h"
#include "include/gpu/ganesh/mock/GrMockTypes.h"
#include "include/private/gpu/ganesh/GrTypesPriv.h"
#include "src/core/SkColorData.h"
#include "src/gpu/SkBackingFit.h"
#include "src/gpu/ganesh/GrCaps.h"
#include "src/gpu/ganesh/GrDirectContextPriv.h"
#include "src/gpu/ganesh/GrFragmentProcessor.h"
#include "src/gpu/ganesh/GrProxyProvider.h"
#include "src/gpu/ganesh/GrRenderTargetProxy.h"
#include "src/gpu/ganesh/GrSurfaceProxy.h"
#include "src/gpu/ganesh/SurfaceDrawContext.h"
#include "src/gpu/ganesh/mock/GrMockGpu.h"
#include "tests/CtsEnforcement.h"
#include "tests/Test.h"

#include <memory>

#if defined(SK_VULKAN)
#include "include/gpu/ganesh/SkImageGanesh.h"
#include "include/gpu/ganesh/vk/GrVkDirectContext.h"
#include "include/gpu/vk/VulkanBackendContext.h"
#include "include/private/gpu/vk/SkiaVulkan.h"
#include "tools/ganesh/vk/VkTestContext.h"

#include <cstring>
#endif

namespace {

struct CallbackTracker {
    GrDirectContext* fContext = nullptr;
    int fSubmittedCount = 0;
    bool fSubmittedSuccess = true;
    bool fSubmittedObservedAbandoned = false;
    int fFinishedCount = 0;
    bool fFinishedObservedAbandoned = false;

    static void SubmittedProc(GrGpuSubmittedContext ctx, bool success) {
        auto* tracker = static_cast<CallbackTracker*>(ctx);
        ++tracker->fSubmittedCount;
        tracker->fSubmittedSuccess = success;
        tracker->fSubmittedObservedAbandoned = tracker->fContext->abandoned();
    }

    static void FinishedProc(GrGpuFinishedContext ctx) {
        auto* tracker = static_cast<CallbackTracker*>(ctx);
        ++tracker->fFinishedCount;
        tracker->fFinishedObservedAbandoned = tracker->fContext->abandoned();
    }

    GrFlushInfo makeFlushInfo() {
        GrFlushInfo info;
        info.fSubmittedProc = SubmittedProc;
        info.fSubmittedContext = this;
        info.fFinishedProc = FinishedProc;
        info.fFinishedContext = this;
        return info;
    }
};

SkImageInfo rgba_info(int w, int h) {
    return SkImageInfo::Make(w, h, kRGBA_8888_SkColorType, kPremul_SkAlphaType,
                             SkColorSpace::MakeSRGB());
}

void fail_next_mock_submit(GrDirectContext* dContext) {
    auto* mockGpu = static_cast<GrMockGpu*>(dContext->priv().getGpu());
    mockGpu->testingOnly_setFailNextSubmit(/*loseDevice=*/false);
}

}  // anonymous namespace

// Regression test for b/569007524: flush() succeeds (committing record-time mipmap-clean flags),
// and a subsequent submit() fails. submit() must immediately abandon the context so stale
// record-time validity marks can never be observed, and pending submitted callbacks must observe
// abandoned() == true.
DEF_GANESH_TEST(GaneshSubmitFailure_MipmapResolveAbandonsContext,
                reporter,
                options,
                CtsEnforcement::kNever) {
    GrMockOptions mockOptions;
    mockOptions.fMipmapSupport = true;
    sk_sp<GrDirectContext> dContext = GrDirectContext::MakeMock(&mockOptions, options);
    REPORTER_ASSERT(reporter, dContext);
    if (!dContext) {
        return;
    }

    sk_sp<SkSurface> srcSurface = SkSurfaces::RenderTarget(dContext.get(),
                                                           skgpu::Budgeted::kYes,
                                                           rgba_info(64, 64),
                                                           /*sampleCount=*/1,
                                                           kTopLeft_GrSurfaceOrigin,
                                                           /*surfaceProps=*/nullptr,
                                                           /*shouldCreateWithMips=*/true);
    sk_sp<SkSurface> dstSurface = SkSurfaces::RenderTarget(dContext.get(),
                                                           skgpu::Budgeted::kYes,
                                                           rgba_info(8, 8));
    REPORTER_ASSERT(reporter, srcSurface && dstSurface);
    if (!srcSurface || !dstSurface) {
        return;
    }

    srcSurface->getCanvas()->clear(SK_ColorRED);
    sk_sp<SkImage> mipImage = srcSurface->makeImageSnapshot();
    REPORTER_ASSERT(reporter, mipImage);
    dstSurface->getCanvas()->drawImageRect(
            mipImage,
            SkRect::MakeWH(8, 8),
            SkSamplingOptions(SkFilterMode::kLinear, SkMipmapMode::kLinear));

    CallbackTracker tracker{dContext.get()};
    GrDirectContext::FlushResult flushResult = dContext->flush(tracker.makeFlushInfo());
    REPORTER_ASSERT(reporter, flushResult.fSuccess);
    REPORTER_ASSERT(reporter, !dContext->abandoned());
    REPORTER_ASSERT(reporter, tracker.fSubmittedCount == 0);

    fail_next_mock_submit(dContext.get());
    REPORTER_ASSERT(reporter, !dContext->submit());
    REPORTER_ASSERT(reporter, dContext->abandoned());
    REPORTER_ASSERT(reporter, tracker.fSubmittedCount == 1);
    REPORTER_ASSERT(reporter, !tracker.fSubmittedSuccess);
    REPORTER_ASSERT(reporter, tracker.fSubmittedObservedAbandoned);
    REPORTER_ASSERT(reporter, tracker.fFinishedCount == 1);

    SkBitmap readback;
    readback.allocPixels(rgba_info(8, 8));
    REPORTER_ASSERT(reporter, !dstSurface->readPixels(readback, 0, 0));
    REPORTER_ASSERT(reporter, !dContext->flush(GrFlushInfo{}).fSuccess);
    REPORTER_ASSERT(reporter, !dContext->submit());
}

// A failed submit inside flushAndSubmit() or SurfaceContext::readPixels() must return failure
// and abandon the context.
DEF_GANESH_TEST(GaneshSubmitFailure_FlushAndSubmitAndReadPixels,
                reporter,
                options,
                CtsEnforcement::kNever) {
    // Subtest 1: flushAndSubmit() fails at submit time.
    {
        GrMockOptions mockOptions;
        sk_sp<GrDirectContext> dContext = GrDirectContext::MakeMock(&mockOptions, options);
        REPORTER_ASSERT(reporter, dContext);
        sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(dContext.get(),
                                                            skgpu::Budgeted::kYes,
                                                            rgba_info(16, 16));
        REPORTER_ASSERT(reporter, surface);
        if (surface) {
            surface->getCanvas()->clear(SK_ColorBLUE);
            fail_next_mock_submit(dContext.get());
            REPORTER_ASSERT(reporter, !dContext->flushAndSubmit(surface.get()).fSuccess);
            REPORTER_ASSERT(reporter, dContext->abandoned());
        }
    }

    // Subtest 2: SurfaceContext::readPixels() fails at submit time.
    {
        GrMockOptions mockOptions;
        sk_sp<GrDirectContext> dContext = GrDirectContext::MakeMock(&mockOptions, options);
        REPORTER_ASSERT(reporter, dContext);
        sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(dContext.get(),
                                                            skgpu::Budgeted::kYes,
                                                            rgba_info(16, 16));
        REPORTER_ASSERT(reporter, surface);
        if (surface) {
            surface->getCanvas()->clear(SK_ColorGREEN);
            fail_next_mock_submit(dContext.get());
            SkBitmap dst;
            dst.allocPixels(rgba_info(16, 16));
            REPORTER_ASSERT(reporter, !surface->readPixels(dst, 0, 0));
            REPORTER_ASSERT(reporter, dContext->abandoned());
        }
    }
}

// When flushSurfaces() runs resolve_and_mipmap() for a surface requiring manual MSAA resolve,
// a failed gpu->submitToGpu() must leave MSAA dirty, abandon the context cleanly (without UAF on
// GrDrawingManager), and invoke pending submitted callbacks exactly once with abandoned() == true.
DEF_GANESH_TEST(GaneshSubmitFailure_ManualMSAAResolveAbandonsContext,
                reporter,
                options,
                CtsEnforcement::kNever) {
    GrMockOptions mockOptions;
    mockOptions.fConfigOptions[static_cast<int>(GrColorType::kRGBA_8888)].fRenderability =
            GrMockOptions::ConfigOptions::Renderability::kMSAA;
    sk_sp<GrDirectContext> dContext = GrDirectContext::MakeMock(&mockOptions, options);
    REPORTER_ASSERT(reporter, dContext);
    if (!dContext) {
        return;
    }

    GrBackendFormat format = dContext->priv().caps()->getDefaultBackendFormat(
            GrColorType::kRGBA_8888, GrRenderable::kYes);
    sk_sp<GrSurfaceProxy> proxy = dContext->priv().proxyProvider()->createProxy(
            format,
            {32, 32},
            GrRenderable::kYes,
            /*renderTargetSampleCnt=*/4,
            skgpu::Mipmapped::kNo,
            SkBackingFit::kExact,
            skgpu::Budgeted::kYes,
            GrProtected::kNo,
            "ManualMSAAResolveSubmitFailureTest");
    REPORTER_ASSERT(reporter, proxy);
    if (!proxy) {
        return;
    }
    REPORTER_ASSERT(reporter, proxy->requiresManualMSAAResolve());

    auto sdc = skgpu::ganesh::SurfaceDrawContext::Make(dContext.get(),
                                                       GrColorType::kRGBA_8888,
                                                       proxy,
                                                       nullptr,
                                                       kTopLeft_GrSurfaceOrigin,
                                                       SkSurfaceProps{});
    REPORTER_ASSERT(reporter, sdc);
    if (!sdc) {
        return;
    }
    sdc->fillWithFP(GrFragmentProcessor::MakeColor(SK_PMColor4fWHITE));

    // The OpsTask marks the proxy MSAA-dirty when closed during flush(), after which
    // resolve_and_mipmap() attempts a manual MSAA resolve + submitToGpu().
    GrRenderTargetProxy* rtProxy = proxy->asRenderTargetProxy();
    REPORTER_ASSERT(reporter, rtProxy);

    CallbackTracker tracker{dContext.get()};
    fail_next_mock_submit(dContext.get());
    GrDirectContext::FlushResult result = dContext->priv().flushSurface(
            proxy.get(), SkSurfaces::BackendSurfaceAccess::kNoAccess, tracker.makeFlushInfo());

    REPORTER_ASSERT(reporter, !result.fSuccess);
    REPORTER_ASSERT(reporter, result.fSubmitted == GrSemaphoresSubmitted::kNo);
    REPORTER_ASSERT(reporter, dContext->abandoned());
    REPORTER_ASSERT(reporter, rtProxy->isMSAADirty());
    REPORTER_ASSERT(reporter, tracker.fSubmittedCount == 1);
    REPORTER_ASSERT(reporter, !tracker.fSubmittedSuccess);
    REPORTER_ASSERT(reporter, tracker.fSubmittedObservedAbandoned);
}

// When executeRenderTasks() hits its mid-flush submit threshold (>100 render tasks) and that
// submit fails, flush() must unwind cleanly without UAF on GrDrawingManager, abandon the context,
// and deliver both prior-flush and current-flush callbacks once with abandoned() == true.
DEF_GANESH_TEST(GaneshSubmitFailure_MidFlushSubmitAbandonsContext,
                reporter,
                options,
                CtsEnforcement::kNever) {
    GrMockOptions mockOptions;
    GrContextOptions ctxOptions = options;
    ctxOptions.fReduceOpsTaskSplitting = GrContextOptions::Enable::kNo;
    sk_sp<GrDirectContext> dContext = GrDirectContext::MakeMock(&mockOptions, ctxOptions);
    REPORTER_ASSERT(reporter, dContext);
    if (!dContext) {
        return;
    }

    sk_sp<SkSurface> surfA = SkSurfaces::RenderTarget(dContext.get(),
                                                      skgpu::Budgeted::kYes,
                                                      rgba_info(8, 8));
    sk_sp<SkSurface> surfB = SkSurfaces::RenderTarget(dContext.get(),
                                                      skgpu::Budgeted::kYes,
                                                      rgba_info(8, 8));
    REPORTER_ASSERT(reporter, surfA && surfB);
    if (!surfA || !surfB) {
        return;
    }

    // Queue an unsubmitted flush whose fSubmittedProc will be pending on GrGpu.
    surfA->getCanvas()->clear(SK_ColorRED);
    CallbackTracker priorTracker{dContext.get()};
    REPORTER_ASSERT(reporter, dContext->flush(priorTracker.makeFlushInfo()).fSuccess);
    REPORTER_ASSERT(reporter, priorTracker.fSubmittedCount == 0);

    // Record >100 distinct OpsTasks so executeRenderTasks() triggers a mid-flush submitToGpu().
    // Use partial rects (rather than full-surface clears) so no prior OpsTask can be discarded.
    SkPaint paint;
    paint.setColor(SK_ColorBLUE);
    for (int i = 0; i < 55; ++i) {
        surfA->getCanvas()->drawRect(SkRect::MakeWH(4, 4), paint);
        surfB->getCanvas()->drawRect(SkRect::MakeWH(4, 4), paint);
    }

    CallbackTracker curTracker{dContext.get()};
    fail_next_mock_submit(dContext.get());
    GrDirectContext::FlushResult result = dContext->flush(curTracker.makeFlushInfo());

    REPORTER_ASSERT(reporter, !result.fSuccess);
    REPORTER_ASSERT(reporter, result.fSubmitted == GrSemaphoresSubmitted::kNo);
    REPORTER_ASSERT(reporter, dContext->abandoned());
    REPORTER_ASSERT(reporter, priorTracker.fSubmittedCount == 1);
    REPORTER_ASSERT(reporter, !priorTracker.fSubmittedSuccess);
    REPORTER_ASSERT(reporter, priorTracker.fSubmittedObservedAbandoned);
    REPORTER_ASSERT(reporter, curTracker.fSubmittedCount == 1);
    REPORTER_ASSERT(reporter, !curTracker.fSubmittedSuccess);
    REPORTER_ASSERT(reporter, curTracker.fSubmittedObservedAbandoned);
    REPORTER_ASSERT(reporter, curTracker.fFinishedCount == 1);
    REPORTER_ASSERT(reporter, curTracker.fFinishedObservedAbandoned);
}

#if defined(SK_VULKAN)
namespace {

struct VkQueueSubmitInterceptor {
    static inline PFN_vkQueueSubmit gRealQueueSubmit = nullptr;
    static inline bool gFailNext = false;
    static inline VkResult gFailResult = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    static inline int gFailedCount = 0;

    static VKAPI_ATTR VkResult VKAPI_CALL FakeQueueSubmit(VkQueue queue,
                                                          uint32_t submitCount,
                                                          const VkSubmitInfo* pSubmits,
                                                          VkFence fence) {
        if (gFailNext) {
            gFailNext = false;
            ++gFailedCount;
            return gFailResult;
        }
        return gRealQueueSubmit(queue, submitCount, pSubmits, fence);
    }

    VkQueueSubmitInterceptor() {
        gRealQueueSubmit = nullptr;
        gFailNext = false;
        gFailResult = VK_ERROR_OUT_OF_DEVICE_MEMORY;
        gFailedCount = 0;
    }
    ~VkQueueSubmitInterceptor() {
        gRealQueueSubmit = nullptr;
        gFailNext = false;
        gFailedCount = 0;
    }
};

sk_sp<GrDirectContext> make_intercepted_vk_context(const sk_gpu_test::ContextInfo& ctxInfo) {
    auto* vkTestContext = static_cast<sk_gpu_test::VkTestContext*>(ctxInfo.testContext());
    skgpu::VulkanBackendContext backendContext = vkTestContext->getVkBackendContext();
    if (backendContext.fProtectedContext == skgpu::Protected::kYes) {
        return nullptr;
    }

    skgpu::VulkanGetProc origGetProc = backendContext.fGetProc;
    backendContext.fGetProc = [origGetProc](const char* procName,
                                            VkInstance instance,
                                            VkDevice device) -> PFN_vkVoidFunction {
        PFN_vkVoidFunction proc = origGetProc(procName, instance, device);
        if (proc && std::strcmp(procName, "vkQueueSubmit") == 0) {
            VkQueueSubmitInterceptor::gRealQueueSubmit = reinterpret_cast<PFN_vkQueueSubmit>(proc);
            return reinterpret_cast<PFN_vkVoidFunction>(&VkQueueSubmitInterceptor::FakeQueueSubmit);
        }
        return proc;
    };

    return GrDirectContexts::MakeVulkan(backendContext, GrContextOptions());
}

}  // anonymous namespace

// End-to-end Vulkan regression test for b/569007524: flush records a mipmap-regeneration blit
// chain and commits record-time mipmap-clean flags, then vkQueueSubmit fails with a recoverable
// VK_ERROR_OUT_OF_DEVICE_MEMORY. submit() must immediately abandon the context while preserving
// oomed() == true and isDeviceLost() == false, deliver both submitted and finished callbacks once
// with abandoned() == true, and reject subsequent readbacks.
DEF_GANESH_TEST_FOR_VULKAN_CONTEXT(GaneshSubmitFailure_VulkanQueueSubmitOOM,
                                   reporter,
                                   ctxInfo,
                                   CtsEnforcement::kNever) {
    VkQueueSubmitInterceptor interceptor;
    sk_sp<GrDirectContext> dContext = make_intercepted_vk_context(ctxInfo);
    if (!dContext) {
        return;
    }

    sk_sp<SkSurface> srcSurface = SkSurfaces::RenderTarget(dContext.get(),
                                                           skgpu::Budgeted::kYes,
                                                           rgba_info(64, 64),
                                                           /*sampleCount=*/1,
                                                           kTopLeft_GrSurfaceOrigin,
                                                           /*surfaceProps=*/nullptr,
                                                           /*shouldCreateWithMips=*/true);
    sk_sp<SkSurface> dstSurface = SkSurfaces::RenderTarget(dContext.get(),
                                                           skgpu::Budgeted::kYes,
                                                           rgba_info(8, 8));
    REPORTER_ASSERT(reporter, srcSurface && dstSurface);
    if (!srcSurface || !dstSurface) {
        return;
    }

    srcSurface->getCanvas()->clear(SK_ColorRED);
    sk_sp<SkImage> mipImage = srcSurface->makeImageSnapshot();
    REPORTER_ASSERT(reporter, mipImage);
    dstSurface->getCanvas()->drawImageRect(
            mipImage,
            SkRect::MakeWH(8, 8),
            SkSamplingOptions(SkFilterMode::kLinear, SkMipmapMode::kLinear));

    CallbackTracker tracker{dContext.get()};
    GrDirectContext::FlushResult flushResult = dContext->flush(tracker.makeFlushInfo());
    REPORTER_ASSERT(reporter, flushResult.fSuccess);
    REPORTER_ASSERT(reporter, !dContext->abandoned());
    REPORTER_ASSERT(reporter, tracker.fSubmittedCount == 0);
    REPORTER_ASSERT(reporter, tracker.fFinishedCount == 0);

    VkQueueSubmitInterceptor::gFailNext = true;
    REPORTER_ASSERT(reporter, !dContext->submit());
    REPORTER_ASSERT(reporter, VkQueueSubmitInterceptor::gFailedCount == 1);
    REPORTER_ASSERT(reporter, dContext->abandoned());
    REPORTER_ASSERT(reporter, dContext->oomed());
    REPORTER_ASSERT(reporter, !dContext->oomed(), "oomed() should reset after returning true");
    REPORTER_ASSERT(reporter, !dContext->isDeviceLost());
    REPORTER_ASSERT(reporter, tracker.fSubmittedCount == 1);
    REPORTER_ASSERT(reporter, !tracker.fSubmittedSuccess);
    REPORTER_ASSERT(reporter, tracker.fSubmittedObservedAbandoned);
    REPORTER_ASSERT(reporter, tracker.fFinishedCount == 1);
    REPORTER_ASSERT(reporter, tracker.fFinishedObservedAbandoned);

    SkBitmap readback;
    readback.allocPixels(rgba_info(8, 8));
    REPORTER_ASSERT(reporter, !dstSurface->readPixels(readback, 0, 0));
    REPORTER_ASSERT(reporter, !dContext->flush(GrFlushInfo{}).fSuccess);
    REPORTER_ASSERT(reporter, !dContext->submit());

    // Release surfaces/images before dContext is destroyed.
    mipImage.reset();
    dstSurface.reset();
    srcSurface.reset();
}

// asyncRescaleAndReadPixels() followed by a failing vkQueueSubmit() must abandon the context and
// deliver a nullptr result to the client callback while abandoned() == true.
DEF_GANESH_TEST_FOR_VULKAN_CONTEXT(GaneshSubmitFailure_VulkanAsyncReadPixelsOOM,
                                   reporter,
                                   ctxInfo,
                                   CtsEnforcement::kNever) {
    VkQueueSubmitInterceptor interceptor;
    sk_sp<GrDirectContext> dContext = make_intercepted_vk_context(ctxInfo);
    if (!dContext) {
        return;
    }

    sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(dContext.get(),
                                                        skgpu::Budgeted::kYes,
                                                        rgba_info(16, 16));
    REPORTER_ASSERT(reporter, surface);
    if (!surface) {
        return;
    }
    surface->getCanvas()->clear(SK_ColorGREEN);

    struct AsyncTracker {
        GrDirectContext* fContext = nullptr;
        int fCount = 0;
        bool fGotNullResult = false;
        bool fObservedAbandoned = false;
    } asyncTracker{dContext.get()};

    auto callback = [](SkSurface::ReadPixelsContext ctx,
                       std::unique_ptr<const SkSurface::AsyncReadResult> result) {
        auto* tracker = static_cast<AsyncTracker*>(ctx);
        ++tracker->fCount;
        tracker->fGotNullResult = (result == nullptr);
        tracker->fObservedAbandoned = tracker->fContext->abandoned();
    };

    surface->asyncRescaleAndReadPixels(rgba_info(16, 16),
                                       SkIRect::MakeWH(16, 16),
                                       SkImage::RescaleGamma::kSrc,
                                       SkImage::RescaleMode::kNearest,
                                       callback,
                                       &asyncTracker);
    REPORTER_ASSERT(reporter, asyncTracker.fCount == 0);

    VkQueueSubmitInterceptor::gFailNext = true;
    REPORTER_ASSERT(reporter, !dContext->submit(GrSyncCpu::kYes));
    REPORTER_ASSERT(reporter, VkQueueSubmitInterceptor::gFailedCount == 1);
    REPORTER_ASSERT(reporter, dContext->abandoned());
    REPORTER_ASSERT(reporter, dContext->oomed());
    REPORTER_ASSERT(reporter, !dContext->oomed());
    REPORTER_ASSERT(reporter, asyncTracker.fCount == 1);
    REPORTER_ASSERT(reporter, asyncTracker.fGotNullResult);
    REPORTER_ASSERT(reporter, asyncTracker.fObservedAbandoned);

    surface.reset();
}

// CrossContextTextureFromPixmap() calls prepareTextureForCrossContextUsage() which submits on
// Vulkan; a failing vkQueueSubmit() must abandon the context and return nullptr.
DEF_GANESH_TEST_FOR_VULKAN_CONTEXT(GaneshSubmitFailure_VulkanCrossContextImageOOM,
                                   reporter,
                                   ctxInfo,
                                   CtsEnforcement::kNever) {
    VkQueueSubmitInterceptor interceptor;
    sk_sp<GrDirectContext> dContext = make_intercepted_vk_context(ctxInfo);
    if (!dContext) {
        return;
    }

    SkBitmap bm;
    bm.allocPixels(rgba_info(16, 16));
    bm.eraseColor(SK_ColorBLUE);

    VkQueueSubmitInterceptor::gFailNext = true;
    sk_sp<SkImage> img =
            SkImages::CrossContextTextureFromPixmap(dContext.get(), bm.pixmap(), false);
    REPORTER_ASSERT(reporter, !img);
    REPORTER_ASSERT(reporter, VkQueueSubmitInterceptor::gFailedCount == 1);
    REPORTER_ASSERT(reporter, dContext->abandoned());
    REPORTER_ASSERT(reporter, dContext->oomed());
    REPORTER_ASSERT(reporter, !dContext->oomed());
}
#endif  // defined(SK_VULKAN)
