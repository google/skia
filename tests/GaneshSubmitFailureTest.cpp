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

#include <cstdint>
#include <memory>

#if defined(SK_GL)
#include "include/gpu/ganesh/gl/GrGLConfig.h"
#include "include/gpu/ganesh/gl/GrGLDirectContext.h"
#include "include/gpu/ganesh/gl/GrGLInterface.h"
#include "include/gpu/ganesh/gl/GrGLTypes.h"
#include "src/gpu/ganesh/gl/GrGLDefines.h"
#include "tools/ganesh/gl/GLTestContext.h"
#endif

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

#if defined(SK_GL)
namespace {

struct GLFaultInjector {
    bool shouldDropDraw() {
        if (fFailNextDraw) {
            fFailNextDraw = false;
            fLatchedError = fDrawFailError;
            ++fDroppedDrawCount;
            return true;
        }
        return false;
    }

    bool shouldFailSubmitCall() {
        if (fFailNextSubmitCall) {
            fFailNextSubmitCall = false;
            fLatchedError = fSubmitCallFailError;
            ++fFailedSubmitCallCount;
            return true;
        }
        return false;
    }

    sk_sp<GrDirectContext> makeContext(
            const sk_gpu_test::ContextInfo& ctxInfo,
            GrDirectContextWillAbandonProc abandonProc = nullptr,
            GrDirectContextWillAbandonContext abandonCtx = nullptr) {
        sk_gpu_test::GLTestContext* glCtx = ctxInfo.glContext();
        // We share the GL context with the factory's GrDirectContext. Get it out of the way first.
        ctxInfo.directContext()->flushAndSubmit(GrSyncCpu::kYes);

        fBase = sk_ref_sp(glCtx->gl());
        sk_sp<GrGLInterface> gl(new GrGLInterface(*fBase));
#if GR_GL_CHECK_ERROR
        gl->suppressErrorLogging();
#endif
        GLFaultInjector* state = this;
        gl->fFunctions.fDrawArrays = [state](GrGLenum mode, GrGLint first, GrGLsizei count) {
            if (state->shouldDropDraw()) {
                return;
            }
            state->fBase->fFunctions.fDrawArrays(mode, first, count);
        };
        gl->fFunctions.fDrawElements =
                [state](GrGLenum mode, GrGLsizei count, GrGLenum type, const GrGLvoid* indices) {
                    if (state->shouldDropDraw()) {
                        return;
                    }
                    state->fBase->fFunctions.fDrawElements(mode, count, type, indices);
                };
        if (fBase->fFunctions.fDrawRangeElements) {
            gl->fFunctions.fDrawRangeElements = [state](GrGLenum mode,
                                                        GrGLuint start,
                                                        GrGLuint end,
                                                        GrGLsizei count,
                                                        GrGLenum type,
                                                        const GrGLvoid* indices) {
                if (state->shouldDropDraw()) {
                    return;
                }
                state->fBase->fFunctions.fDrawRangeElements(
                        mode, start, end, count, type, indices);
            };
        }
        if (fBase->fFunctions.fDrawElementsInstancedBaseVertexBaseInstance) {
            gl->fFunctions.fDrawElementsInstancedBaseVertexBaseInstance =
                    [state](GrGLenum mode,
                            GrGLsizei count,
                            GrGLenum type,
                            const GrGLvoid* indices,
                            GrGLsizei instancecount,
                            GrGLint basevertex,
                            GrGLuint baseinstance) {
                        if (state->shouldDropDraw()) {
                            return;
                        }
                        state->fBase->fFunctions.fDrawElementsInstancedBaseVertexBaseInstance(
                                mode, count, type, indices, instancecount, basevertex,
                                baseinstance);
                    };
        }
        gl->fFunctions.fReadPixels = [state](GrGLint x,
                                             GrGLint y,
                                             GrGLsizei width,
                                             GrGLsizei height,
                                             GrGLenum format,
                                             GrGLenum type,
                                             GrGLvoid* pixels) {
            ++state->fReadPixelsCallCount;
            if (state->fFailNextReadPixels) {
                state->fFailNextReadPixels = false;
                state->fLatchedError = state->fReadPixelsFailError;
                ++state->fDroppedReadPixelsCount;
                return;
            }
            if (state->fLoseContextOnNextReadPixels) {
                state->fLoseContextOnNextReadPixels = false;
                state->fStickyContextLost = true;
                ++state->fDroppedReadPixelsCount;
                return;
            }
            state->fBase->fFunctions.fReadPixels(x, y, width, height, format, type, pixels);
        };
        gl->fFunctions.fFlush = [state]() {
            if (state->shouldFailSubmitCall()) {
                return;
            }
            state->fBase->fFunctions.fFlush();
        };
        gl->fFunctions.fFinish = [state]() {
            if (state->shouldFailSubmitCall()) {
                return;
            }
            state->fBase->fFunctions.fFinish();
        };
        if (fBase->fFunctions.fClientWaitSync) {
#if defined(__EMSCRIPTEN__) && __EMSCRIPTEN_MAJOR__ < 5
            gl->fFunctions.fClientWaitSync = [state](GrGLsync sync,
                                                     GrGLbitfield flags,
                                                     GrGLint timeoutLo,
                                                     GrGLint timeoutHi) -> GrGLenum {
                if (state->fHoldSync) {
                    return GR_GL_TIMEOUT_EXPIRED;
                }
                return state->fBase->fFunctions.fClientWaitSync(sync, flags, timeoutLo, timeoutHi);
            };
#else
            gl->fFunctions.fClientWaitSync =
                    [state](GrGLsync sync, GrGLbitfield flags, GrGLuint64 timeout) -> GrGLenum {
                if (state->fHoldSync) {
                    return GR_GL_TIMEOUT_EXPIRED;
                }
                return state->fBase->fFunctions.fClientWaitSync(sync, flags, timeout);
            };
#endif
        }
        gl->fFunctions.fGetError = [state]() -> GrGLenum {
            if (state->fStickyContextLost) {
                return GR_GL_CONTEXT_LOST;
            }
            if (state->fLatchedError != GR_GL_NO_ERROR) {
                GrGLenum err = state->fLatchedError;
                state->fLatchedError = GR_GL_NO_ERROR;
                return err;
            }
            return state->fBase->fFunctions.fGetError();
        };

        GrContextOptions options = ctxInfo.options();
        options.fSkipGLErrorChecks = GrContextOptions::Enable::kNo;
        options.fContextWillAbandonProc = abandonProc;
        options.fContextWillAbandonContext = abandonCtx;
        return GrDirectContexts::MakeGL(std::move(gl), options);
    }

    sk_sp<const GrGLInterface> fBase;
    bool fFailNextDraw = false;
    GrGLenum fDrawFailError = GR_GL_OUT_OF_MEMORY;
    bool fFailNextReadPixels = false;
    GrGLenum fReadPixelsFailError = GR_GL_OUT_OF_MEMORY;
    bool fLoseContextOnNextReadPixels = false;
    bool fFailNextSubmitCall = false;
    GrGLenum fSubmitCallFailError = GR_GL_OUT_OF_MEMORY;
    bool fHoldSync = false;
    bool fStickyContextLost = false;
    GrGLenum fLatchedError = GR_GL_NO_ERROR;
    int fDroppedDrawCount = 0;
    int fReadPixelsCallCount = 0;
    int fDroppedReadPixelsCount = 0;
    int fFailedSubmitCallCount = 0;
};

struct GLAsyncTracker {
    GrDirectContext* fContext = nullptr;
    int fCount = 0;
    bool fGotNullResult = false;
    bool fObservedAbandoned = false;

    static void Callback(SkSurface::ReadPixelsContext ctx,
                         std::unique_ptr<const SkSurface::AsyncReadResult> result) {
        auto* tracker = static_cast<GLAsyncTracker*>(ctx);
        ++tracker->fCount;
        tracker->fGotNullResult = (result == nullptr);
        tracker->fObservedAbandoned = tracker->fContext->abandoned();
    }
};

bool bitmap_is_all_zero(const SkBitmap& bm) {
    for (int y = 0; y < bm.height(); ++y) {
        const auto* row = static_cast<const uint32_t*>(bm.getAddr(0, y));
        for (int x = 0; x < bm.width(); ++x) {
            if (row[x] != 0) {
                return false;
            }
        }
    }
    return true;
}

}  // anonymous namespace

// Regression test for b/584287159: SurfaceContext::readPixels() takes canvas2DFastPath (PM->UPM
// draw into a cache-recycled approx-fit scratch target). When the GL driver drops that conversion
// draw with GL_OUT_OF_MEMORY, submit() must fail and abandon the context before glReadPixels runs
// so the recycled scratch texture's previous contents are never copied out.
DEF_GANESH_TEST_FOR_GL_CONTEXT(GaneshSubmitFailure_GLReadPixelsDroppedDrawOOM,
                               reporter,
                               ctxInfo,
                               CtsEnforcement::kNever) {
    GLFaultInjector injector;
    sk_sp<GrDirectContext> dContext = injector.makeContext(ctxInfo);
    REPORTER_ASSERT(reporter, dContext);
    if (!dContext || !dContext->priv().validPMUPMConversionExists()) {
        return;
    }

    SkImageInfo premulInfo = rgba_info(64, 64);
    SkImageInfo unpremulInfo = premulInfo.makeAlphaType(kUnpremul_SkAlphaType);

    sk_sp<SkSurface> victimSurface =
            SkSurfaces::RenderTarget(dContext.get(), skgpu::Budgeted::kYes, premulInfo);
    sk_sp<SkSurface> attackerSurface =
            SkSurfaces::RenderTarget(dContext.get(), skgpu::Budgeted::kYes, premulInfo);
    REPORTER_ASSERT(reporter, victimSurface && attackerSurface);
    if (!victimSurface || !attackerSurface) {
        return;
    }

    // Warm the recycled approx-fit scratch target with victim content.
    victimSurface->getCanvas()->clear(SK_ColorRED);
    SkBitmap victimBM;
    victimBM.allocPixels(unpremulInfo);
    REPORTER_ASSERT(reporter, victimSurface->readPixels(victimBM, 0, 0));

    // Flush the attacker's draw cleanly so the only draw during readPixels is the conversion draw.
    attackerSurface->getCanvas()->clear(SK_ColorWHITE);
    dContext->flushAndSubmit(attackerSurface.get(), GrSyncCpu::kYes);

    SkBitmap attackerBM;
    attackerBM.allocPixels(unpremulInfo);
    attackerBM.eraseColor(0);

    injector.fReadPixelsCallCount = 0;
    injector.fFailNextDraw = true;
    REPORTER_ASSERT(reporter, !attackerSurface->readPixels(attackerBM, 0, 0));
    REPORTER_ASSERT(reporter, injector.fDroppedDrawCount == 1);
    REPORTER_ASSERT(reporter, injector.fReadPixelsCallCount == 0);
    REPORTER_ASSERT(reporter, bitmap_is_all_zero(attackerBM));
    REPORTER_ASSERT(reporter, dContext->abandoned());
    REPORTER_ASSERT(reporter, dContext->oomed());
    REPORTER_ASSERT(reporter, !dContext->oomed(), "oomed() should reset after returning true");
    REPORTER_ASSERT(reporter, !dContext->isDeviceLost());
    REPORTER_ASSERT(reporter, !attackerSurface->readPixels(attackerBM, 0, 0));

    attackerSurface.reset();
    victimSurface.reset();
}

// Regression test for b/584287159 (post-submit glReadPixels OOM, also modeling ANGLE-GL
// forwarding a pre-existing OOM at glReadPixels): GrGLGpu::readOrTransferPixelsFrom() must observe
// the GL_OUT_OF_MEMORY from glReadPixels, return false, and SurfaceContext::readPixels() must
// abandon the context.
DEF_GANESH_TEST_FOR_GL_CONTEXT(GaneshSubmitFailure_GLReadPixelsCallOOM,
                               reporter,
                               ctxInfo,
                               CtsEnforcement::kNever) {
    GLFaultInjector injector;
    sk_sp<GrDirectContext> dContext = injector.makeContext(ctxInfo);
    REPORTER_ASSERT(reporter, dContext);
    if (!dContext) {
        return;
    }

    SkImageInfo info = rgba_info(32, 32);
    sk_sp<SkSurface> surface =
            SkSurfaces::RenderTarget(dContext.get(), skgpu::Budgeted::kYes, info);
    REPORTER_ASSERT(reporter, surface);
    if (!surface) {
        return;
    }

    surface->getCanvas()->clear(SK_ColorGREEN);
    dContext->flushAndSubmit(surface.get(), GrSyncCpu::kYes);

    SkBitmap bm;
    bm.allocPixels(info);
    bm.eraseColor(0);

    injector.fFailNextReadPixels = true;
    REPORTER_ASSERT(reporter, !surface->readPixels(bm, 0, 0));
    REPORTER_ASSERT(reporter, injector.fDroppedReadPixelsCount == 1);
    REPORTER_ASSERT(reporter, bitmap_is_all_zero(bm));
    REPORTER_ASSERT(reporter, dContext->abandoned());
    REPORTER_ASSERT(reporter, dContext->oomed());
    REPORTER_ASSERT(reporter, !dContext->oomed());
    REPORTER_ASSERT(reporter, !dContext->isDeviceLost());

    surface.reset();
}

// Regression test for b/584287695 (Channel B): asyncRescaleAndReadPixelsYUV420() renders into
// recycled approx-fit A8 scratch planes and transfers them via glReadPixels. When the GL driver
// drops a plane fill draw with GL_OUT_OF_MEMORY, glReadPixels must be skipped, the context must be
// abandoned, and the client callback must receive nullptr while observing abandoned() == true.
DEF_GANESH_TEST_FOR_GL_CONTEXT(GaneshSubmitFailure_GLAsyncYUVDroppedDrawOOM,
                               reporter,
                               ctxInfo,
                               CtsEnforcement::kNever) {
    GLFaultInjector injector;
    sk_sp<GrDirectContext> dContext = injector.makeContext(ctxInfo);
    REPORTER_ASSERT(reporter, dContext);
    if (!dContext) {
        return;
    }

    SkImageInfo info = rgba_info(64, 64);
    sk_sp<SkSurface> victimSurface =
            SkSurfaces::RenderTarget(dContext.get(), skgpu::Budgeted::kYes, info);
    sk_sp<SkSurface> attackerSurface =
            SkSurfaces::RenderTarget(dContext.get(), skgpu::Budgeted::kYes, info);
    REPORTER_ASSERT(reporter, victimSurface && attackerSurface);
    if (!victimSurface || !attackerSurface) {
        return;
    }

    // Warm the recycled approx-fit A8 scratch planes with victim content.
    victimSurface->getCanvas()->clear(SK_ColorRED);
    GLAsyncTracker warmupTracker{dContext.get()};
    victimSurface->asyncRescaleAndReadPixelsYUV420(kRec601_SkYUVColorSpace,
                                                   SkColorSpace::MakeSRGB(),
                                                   SkIRect::MakeWH(64, 64),
                                                   {64, 64},
                                                   SkImage::RescaleGamma::kSrc,
                                                   SkImage::RescaleMode::kNearest,
                                                   GLAsyncTracker::Callback,
                                                   &warmupTracker);
    dContext->submit(GrSyncCpu::kYes);
    REPORTER_ASSERT(reporter, warmupTracker.fCount == 1);
    REPORTER_ASSERT(reporter, !warmupTracker.fGotNullResult);

    // Flush the attacker's draw cleanly so the only draws during readback are the YUV plane fills.
    attackerSurface->getCanvas()->clear(SK_ColorBLACK);
    dContext->flushAndSubmit(attackerSurface.get(), GrSyncCpu::kYes);

    GLAsyncTracker asyncTracker{dContext.get()};
    injector.fReadPixelsCallCount = 0;
    injector.fFailNextDraw = true;
    attackerSurface->asyncRescaleAndReadPixelsYUV420(kRec601_SkYUVColorSpace,
                                                     SkColorSpace::MakeSRGB(),
                                                     SkIRect::MakeWH(64, 64),
                                                     {64, 64},
                                                     SkImage::RescaleGamma::kSrc,
                                                     SkImage::RescaleMode::kNearest,
                                                     GLAsyncTracker::Callback,
                                                     &asyncTracker);
    REPORTER_ASSERT(reporter, !dContext->submit(GrSyncCpu::kYes));
    REPORTER_ASSERT(reporter, injector.fDroppedDrawCount == 1);
    REPORTER_ASSERT(reporter, injector.fReadPixelsCallCount == 0);
    REPORTER_ASSERT(reporter, asyncTracker.fCount == 1);
    REPORTER_ASSERT(reporter, asyncTracker.fGotNullResult);
    REPORTER_ASSERT(reporter, asyncTracker.fObservedAbandoned);
    REPORTER_ASSERT(reporter, dContext->abandoned());
    REPORTER_ASSERT(reporter, dContext->oomed());
    REPORTER_ASSERT(reporter, !dContext->oomed());
    REPORTER_ASSERT(reporter, !dContext->isDeviceLost());

    // Subsequent async readbacks on an abandoned context must fail immediately without touching GL.
    GLAsyncTracker postAbandonYUV{dContext.get()};
    attackerSurface->asyncRescaleAndReadPixelsYUV420(kRec601_SkYUVColorSpace,
                                                     SkColorSpace::MakeSRGB(),
                                                     SkIRect::MakeWH(64, 64),
                                                     {64, 64},
                                                     SkImage::RescaleGamma::kSrc,
                                                     SkImage::RescaleMode::kNearest,
                                                     GLAsyncTracker::Callback,
                                                     &postAbandonYUV);
    REPORTER_ASSERT(reporter, postAbandonYUV.fCount == 1);
    REPORTER_ASSERT(reporter, postAbandonYUV.fGotNullResult);

    GLAsyncTracker postAbandonRGBA{dContext.get()};
    attackerSurface->asyncRescaleAndReadPixels(info,
                                               SkIRect::MakeWH(64, 64),
                                               SkImage::RescaleGamma::kSrc,
                                               SkImage::RescaleMode::kNearest,
                                               GLAsyncTracker::Callback,
                                               &postAbandonRGBA);
    REPORTER_ASSERT(reporter, postAbandonRGBA.fCount == 1);
    REPORTER_ASSERT(reporter, postAbandonRGBA.fGotNullResult);
    REPORTER_ASSERT(reporter, injector.fReadPixelsCallCount == 0);

    attackerSurface.reset();
    victimSurface.reset();
}

// Regression test for b/584287695 (Channel A): when glReadPixels into the ZeroInit::kNo transfer
// PBO fails with GL_OUT_OF_MEMORY, the readback must fail, abandon the context, and invoke the
// client callback with nullptr while observing abandoned() == true.
DEF_GANESH_TEST_FOR_GL_CONTEXT(GaneshSubmitFailure_GLAsyncYUVReadPixelsOOM,
                               reporter,
                               ctxInfo,
                               CtsEnforcement::kNever) {
    GLFaultInjector injector;
    sk_sp<GrDirectContext> dContext = injector.makeContext(ctxInfo);
    REPORTER_ASSERT(reporter, dContext);
    if (!dContext) {
        return;
    }

    SkImageInfo info = rgba_info(64, 64);
    sk_sp<SkSurface> surface =
            SkSurfaces::RenderTarget(dContext.get(), skgpu::Budgeted::kYes, info);
    REPORTER_ASSERT(reporter, surface);
    if (!surface) {
        return;
    }

    surface->getCanvas()->clear(SK_ColorBLUE);
    dContext->flushAndSubmit(surface.get(), GrSyncCpu::kYes);

    GLAsyncTracker asyncTracker{dContext.get()};
    injector.fFailNextReadPixels = true;
    surface->asyncRescaleAndReadPixelsYUV420(kRec601_SkYUVColorSpace,
                                             SkColorSpace::MakeSRGB(),
                                             SkIRect::MakeWH(64, 64),
                                             {64, 64},
                                             SkImage::RescaleGamma::kSrc,
                                             SkImage::RescaleMode::kNearest,
                                             GLAsyncTracker::Callback,
                                             &asyncTracker);
    REPORTER_ASSERT(reporter, !dContext->submit(GrSyncCpu::kYes));
    REPORTER_ASSERT(reporter, injector.fDroppedReadPixelsCount == 1);
    REPORTER_ASSERT(reporter, asyncTracker.fCount == 1);
    REPORTER_ASSERT(reporter, asyncTracker.fGotNullResult);
    REPORTER_ASSERT(reporter, asyncTracker.fObservedAbandoned);
    REPORTER_ASSERT(reporter, dContext->abandoned());
    REPORTER_ASSERT(reporter, dContext->oomed());
    REPORTER_ASSERT(reporter, !dContext->oomed());
    REPORTER_ASSERT(reporter, !dContext->isDeviceLost());

    surface.reset();
}

// Directly tests GrGLGpu::onSubmitToGpu() OOM detection and callback ordering for both
// GrSyncCpu::kYes (AsyncReadPixelContext) and GrSyncCpu::kNo (CallbackTracker): when glFinish /
// glFlush latches GL_OUT_OF_MEMORY, submit() must return false, abandon the context, and deliver
// submitted and finished callbacks only after abandoned() == true.
DEF_GANESH_TEST_FOR_GL_CONTEXT(GaneshSubmitFailure_GLSubmitOOMDefersCallbacks,
                               reporter,
                               ctxInfo,
                               CtsEnforcement::kNever) {
    // 1. GrSyncCpu::kYes with asyncRescaleAndReadPixels (exercises AsyncReadPixelContext).
    {
        GLFaultInjector injector;
        sk_sp<GrDirectContext> dContext = injector.makeContext(ctxInfo);
        REPORTER_ASSERT(reporter, dContext);
        if (dContext && dContext->priv().caps()->transferFromSurfaceToBufferSupport()) {
            sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(
                    dContext.get(), skgpu::Budgeted::kYes, rgba_info(16, 16));
            REPORTER_ASSERT(reporter, surface);
            if (surface) {
                surface->getCanvas()->clear(SK_ColorGREEN);

                GLAsyncTracker asyncTracker{dContext.get()};
                surface->asyncRescaleAndReadPixels(rgba_info(16, 16),
                                                   SkIRect::MakeWH(16, 16),
                                                   SkImage::RescaleGamma::kSrc,
                                                   SkImage::RescaleMode::kNearest,
                                                   GLAsyncTracker::Callback,
                                                   &asyncTracker);
                REPORTER_ASSERT(reporter, asyncTracker.fCount == 0);

                injector.fFailNextSubmitCall = true;
                REPORTER_ASSERT(reporter, !dContext->submit(GrSyncCpu::kYes));
                REPORTER_ASSERT(reporter, injector.fFailedSubmitCallCount == 1);
                REPORTER_ASSERT(reporter, dContext->abandoned());
                REPORTER_ASSERT(reporter, dContext->oomed());
                REPORTER_ASSERT(reporter, !dContext->oomed());
                REPORTER_ASSERT(reporter, asyncTracker.fCount == 1);
                REPORTER_ASSERT(reporter, asyncTracker.fGotNullResult);
                REPORTER_ASSERT(reporter, asyncTracker.fObservedAbandoned);

                surface.reset();
            }
        }
    }

    // 2. GrSyncCpu::kNo with explicit GrFlushInfo callbacks.
    {
        GLFaultInjector injector;
        sk_sp<GrDirectContext> dContext = injector.makeContext(ctxInfo);
        REPORTER_ASSERT(reporter, dContext);
        if (dContext) {
            sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(
                    dContext.get(), skgpu::Budgeted::kYes, rgba_info(16, 16));
            REPORTER_ASSERT(reporter, surface);
            if (surface) {
                surface->getCanvas()->clear(SK_ColorCYAN);

                CallbackTracker tracker{dContext.get()};
                GrDirectContext::FlushResult flushResult =
                        dContext->flush(surface.get(), tracker.makeFlushInfo());
                REPORTER_ASSERT(reporter, flushResult.fSuccess);
                REPORTER_ASSERT(reporter, !dContext->abandoned());
                REPORTER_ASSERT(reporter, tracker.fSubmittedCount == 0);
                REPORTER_ASSERT(reporter, tracker.fFinishedCount == 0);

                injector.fFailNextSubmitCall = true;
                REPORTER_ASSERT(reporter, !dContext->submit(GrSyncCpu::kNo));
                REPORTER_ASSERT(reporter, injector.fFailedSubmitCallCount == 1);
                REPORTER_ASSERT(reporter, dContext->abandoned());
                REPORTER_ASSERT(reporter, dContext->oomed());
                REPORTER_ASSERT(reporter, !dContext->oomed());
                REPORTER_ASSERT(reporter, tracker.fSubmittedCount == 1);
                REPORTER_ASSERT(reporter, !tracker.fSubmittedSuccess);
                REPORTER_ASSERT(reporter, tracker.fSubmittedObservedAbandoned);
                REPORTER_ASSERT(reporter, tracker.fFinishedCount == 1);
                REPORTER_ASSERT(reporter, tracker.fFinishedObservedAbandoned);

                surface.reset();
            }
        }
    }
}

// Verifies that when glGetError() returns GL_CONTEXT_LOST (0x0507, per KHR_robustness / GL 4.5 /
// ANGLE) — either continuously (sticky) or once during a GL_CALL — GrGLGpu terminates without
// infinite-looping, reports device loss (not OOM), and abandons the context with kDeviceLost.
DEF_GANESH_TEST_FOR_GL_CONTEXT(GaneshSubmitFailure_GLContextLost,
                               reporter,
                               ctxInfo,
                               CtsEnforcement::kNever) {
    struct AbandonTracker {
        int fCallCount = 0;
        GrContextAbandonReason fReason = GrContextAbandonReason::kClientRequested;

        static void Proc(GrDirectContextWillAbandonContext ctx, GrContextAbandonReason reason) {
            auto* self = static_cast<AbandonTracker*>(ctx);
            ++self->fCallCount;
            self->fReason = reason;
        }
    };

    // 1. Sticky GL_CONTEXT_LOST returned during glReadPixels().
    {
        AbandonTracker abandonTracker;
        GLFaultInjector injector;
        sk_sp<GrDirectContext> dContext =
                injector.makeContext(ctxInfo, AbandonTracker::Proc, &abandonTracker);
        REPORTER_ASSERT(reporter, dContext);
        if (dContext) {
            SkImageInfo info = rgba_info(32, 32);
            sk_sp<SkSurface> surface =
                    SkSurfaces::RenderTarget(dContext.get(), skgpu::Budgeted::kYes, info);
            REPORTER_ASSERT(reporter, surface);
            if (surface) {
                surface->getCanvas()->clear(SK_ColorGREEN);
                dContext->flushAndSubmit(surface.get(), GrSyncCpu::kYes);

                SkBitmap bm;
                bm.allocPixels(info);
                bm.eraseColor(0);

                injector.fLoseContextOnNextReadPixels = true;
                REPORTER_ASSERT(reporter, !surface->readPixels(bm, 0, 0));
                REPORTER_ASSERT(reporter, injector.fDroppedReadPixelsCount == 1);
                REPORTER_ASSERT(reporter, bitmap_is_all_zero(bm));
                REPORTER_ASSERT(reporter, dContext->abandoned());
                REPORTER_ASSERT(reporter, dContext->isDeviceLost());
                REPORTER_ASSERT(reporter, !dContext->oomed());
                REPORTER_ASSERT(reporter, abandonTracker.fCallCount == 1);
                REPORTER_ASSERT(reporter,
                                abandonTracker.fReason == GrContextAbandonReason::kDeviceLost);

                surface.reset();
            }
        }
    }

    // 2. Sticky GL_CONTEXT_LOST observed during submit().
    {
        AbandonTracker abandonTracker;
        GLFaultInjector injector;
        sk_sp<GrDirectContext> dContext =
                injector.makeContext(ctxInfo, AbandonTracker::Proc, &abandonTracker);
        REPORTER_ASSERT(reporter, dContext);
        if (dContext) {
            sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(
                    dContext.get(), skgpu::Budgeted::kYes, rgba_info(16, 16));
            REPORTER_ASSERT(reporter, surface);
            if (surface) {
                surface->getCanvas()->clear(SK_ColorMAGENTA);

                CallbackTracker tracker{dContext.get()};
                GrDirectContext::FlushResult flushResult =
                        dContext->flush(surface.get(), tracker.makeFlushInfo());
                REPORTER_ASSERT(reporter, flushResult.fSuccess);
                REPORTER_ASSERT(reporter, !dContext->abandoned());

                injector.fStickyContextLost = true;
                REPORTER_ASSERT(reporter, !dContext->submit(GrSyncCpu::kNo));
                REPORTER_ASSERT(reporter, dContext->abandoned());
                REPORTER_ASSERT(reporter, dContext->isDeviceLost());
                REPORTER_ASSERT(reporter, !dContext->oomed());
                REPORTER_ASSERT(reporter, abandonTracker.fCallCount == 1);
                REPORTER_ASSERT(reporter,
                                abandonTracker.fReason == GrContextAbandonReason::kDeviceLost);
                REPORTER_ASSERT(reporter, tracker.fSubmittedCount == 1);
                REPORTER_ASSERT(reporter, !tracker.fSubmittedSuccess);
                REPORTER_ASSERT(reporter, tracker.fSubmittedObservedAbandoned);
                REPORTER_ASSERT(reporter, tracker.fFinishedCount == 1);
                REPORTER_ASSERT(reporter, tracker.fFinishedObservedAbandoned);

                surface.reset();
            }
        }
    }

    // 3. One-shot (non-sticky) GL_CONTEXT_LOST returned during a GL_CALL draw must not be
    // swallowed by GR_GL_CHECK_ERROR in debug builds.
    {
        AbandonTracker abandonTracker;
        GLFaultInjector injector;
        sk_sp<GrDirectContext> dContext =
                injector.makeContext(ctxInfo, AbandonTracker::Proc, &abandonTracker);
        REPORTER_ASSERT(reporter, dContext);
        if (dContext) {
            SkImageInfo info = rgba_info(32, 32);
            sk_sp<SkSurface> surface =
                    SkSurfaces::RenderTarget(dContext.get(), skgpu::Budgeted::kYes, info);
            REPORTER_ASSERT(reporter, surface);
            if (surface) {
                SkPaint paint;
                paint.setColor(SK_ColorRED);
                surface->getCanvas()->drawRect(SkRect::MakeWH(16, 16), paint);

                injector.fDrawFailError = GR_GL_CONTEXT_LOST;
                injector.fFailNextDraw = true;
                SkBitmap bm;
                bm.allocPixels(info);
                bm.eraseColor(0);

                injector.fReadPixelsCallCount = 0;
                REPORTER_ASSERT(reporter, !surface->readPixels(bm, 0, 0));
                REPORTER_ASSERT(reporter, injector.fDroppedDrawCount == 1);
                REPORTER_ASSERT(reporter, injector.fReadPixelsCallCount == 0);
                REPORTER_ASSERT(reporter, bitmap_is_all_zero(bm));
                REPORTER_ASSERT(reporter, dContext->abandoned());
                REPORTER_ASSERT(reporter, dContext->isDeviceLost());
                REPORTER_ASSERT(reporter, !dContext->oomed());
                REPORTER_ASSERT(reporter, abandonTracker.fCallCount == 1);
                REPORTER_ASSERT(reporter,
                                abandonTracker.fReason == GrContextAbandonReason::kDeviceLost);

                surface.reset();
            }
        }
    }

    // 4. One-shot (non-sticky) GL_CONTEXT_LOST returned during GL_CALL(Flush/Finish) inside
    // onSubmitToGpu() must still be observed by clearErrorsAndCheckForFatalError().
    {
        AbandonTracker abandonTracker;
        GLFaultInjector injector;
        sk_sp<GrDirectContext> dContext =
                injector.makeContext(ctxInfo, AbandonTracker::Proc, &abandonTracker);
        REPORTER_ASSERT(reporter, dContext);
        if (dContext) {
            sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(
                    dContext.get(), skgpu::Budgeted::kYes, rgba_info(16, 16));
            REPORTER_ASSERT(reporter, surface);
            if (surface) {
                surface->getCanvas()->clear(SK_ColorYELLOW);

                CallbackTracker tracker{dContext.get()};
                GrDirectContext::FlushResult flushResult =
                        dContext->flush(surface.get(), tracker.makeFlushInfo());
                REPORTER_ASSERT(reporter, flushResult.fSuccess);
                REPORTER_ASSERT(reporter, !dContext->abandoned());

                injector.fSubmitCallFailError = GR_GL_CONTEXT_LOST;
                injector.fFailNextSubmitCall = true;
                REPORTER_ASSERT(reporter, !dContext->submit(GrSyncCpu::kNo));
                REPORTER_ASSERT(reporter, injector.fFailedSubmitCallCount == 1);
                REPORTER_ASSERT(reporter, dContext->abandoned());
                REPORTER_ASSERT(reporter, dContext->isDeviceLost());
                REPORTER_ASSERT(reporter, !dContext->oomed());
                REPORTER_ASSERT(reporter, abandonTracker.fCallCount == 1);
                REPORTER_ASSERT(reporter,
                                abandonTracker.fReason == GrContextAbandonReason::kDeviceLost);
                REPORTER_ASSERT(reporter, tracker.fSubmittedCount == 1);
                REPORTER_ASSERT(reporter, !tracker.fSubmittedSuccess);
                REPORTER_ASSERT(reporter, tracker.fSubmittedObservedAbandoned);
                REPORTER_ASSERT(reporter, tracker.fFinishedCount == 1);
                REPORTER_ASSERT(reporter, tracker.fFinishedObservedAbandoned);

                surface.reset();
            }
        }
    }
}

// Verifies GrGLGpu::readOrTransferPixelsFrom() handling of non-OOM GL errors:
//   1. A non-OOM error from glReadPixels() fails sync readPixels() without abandoning the context.
//   2. A pre-existing unrelated non-OOM GL error is drained before glReadPixels() and does not
//      falsely fail a healthy sync or async readback.
//   3. A non-OOM error from glReadPixels() during an async PBO transfer fails the readback and
//      delivers nullptr instead of mapping the unwritten ZeroInit::kNo transfer buffer.
DEF_GANESH_TEST_FOR_GL_CONTEXT(GaneshSubmitFailure_GLReadPixelsNonOOMError,
                               reporter,
                               ctxInfo,
                               CtsEnforcement::kNever) {
    // 1 & 2. Sync readPixels error + benign pre-existing non-OOM error.
    {
        GLFaultInjector injector;
        sk_sp<GrDirectContext> dContext = injector.makeContext(ctxInfo);
        REPORTER_ASSERT(reporter, dContext);
        if (dContext) {
            SkImageInfo info = rgba_info(32, 32);
            sk_sp<SkSurface> surface =
                    SkSurfaces::RenderTarget(dContext.get(), skgpu::Budgeted::kYes, info);
            REPORTER_ASSERT(reporter, surface);
            if (surface) {
                surface->getCanvas()->clear(SK_ColorGREEN);
                dContext->flushAndSubmit(surface.get(), GrSyncCpu::kYes);

                SkBitmap bm;
                bm.allocPixels(info);
                bm.eraseColor(0);

                // Non-OOM error from glReadPixels() fails readPixels() without abandoning.
                injector.fReadPixelsFailError = GR_GL_INVALID_OPERATION;
                injector.fFailNextReadPixels = true;
                REPORTER_ASSERT(reporter, !surface->readPixels(bm, 0, 0));
                REPORTER_ASSERT(reporter, injector.fDroppedReadPixelsCount == 1);
                REPORTER_ASSERT(reporter, bitmap_is_all_zero(bm));
                REPORTER_ASSERT(reporter, !dContext->abandoned());
                REPORTER_ASSERT(reporter, !dContext->oomed());
                REPORTER_ASSERT(reporter, !dContext->isDeviceLost());

                // A subsequent healthy readPixels() still succeeds.
                REPORTER_ASSERT(reporter, surface->readPixels(bm, 0, 0));
                REPORTER_ASSERT(reporter, bm.getColor(0, 0) == SK_ColorGREEN);

                // A pre-existing unrelated non-OOM error is drained and does not fail readPixels().
                bm.eraseColor(0);
                injector.fLatchedError = GR_GL_INVALID_ENUM;
                REPORTER_ASSERT(reporter, surface->readPixels(bm, 0, 0));
                REPORTER_ASSERT(reporter, bm.getColor(0, 0) == SK_ColorGREEN);
                REPORTER_ASSERT(reporter, injector.fLatchedError == GR_GL_NO_ERROR);
                REPORTER_ASSERT(reporter, !dContext->abandoned());

                // Same for an async transfer where readOrTransferPixelsFrom() runs before submit().
                GLAsyncTracker asyncTracker{dContext.get()};
                injector.fLatchedError = GR_GL_INVALID_ENUM;
                surface->asyncRescaleAndReadPixels(info,
                                                   SkIRect::MakeWH(32, 32),
                                                   SkImage::RescaleGamma::kSrc,
                                                   SkImage::RescaleMode::kNearest,
                                                   GLAsyncTracker::Callback,
                                                   &asyncTracker);
                REPORTER_ASSERT(reporter, dContext->submit(GrSyncCpu::kYes));
                REPORTER_ASSERT(reporter, asyncTracker.fCount == 1);
                REPORTER_ASSERT(reporter, !asyncTracker.fGotNullResult);
                REPORTER_ASSERT(reporter, injector.fLatchedError == GR_GL_NO_ERROR);
                REPORTER_ASSERT(reporter, !dContext->abandoned());

                surface.reset();
            }
        }
    }

    // 3. Non-OOM error from glReadPixels() during async YUV PBO transfer delivers nullptr.
    {
        GLFaultInjector injector;
        sk_sp<GrDirectContext> dContext = injector.makeContext(ctxInfo);
        REPORTER_ASSERT(reporter, dContext);
        if (dContext) {
            SkImageInfo info = rgba_info(64, 64);
            sk_sp<SkSurface> surface =
                    SkSurfaces::RenderTarget(dContext.get(), skgpu::Budgeted::kYes, info);
            REPORTER_ASSERT(reporter, surface);
            if (surface) {
                surface->getCanvas()->clear(SK_ColorBLUE);
                dContext->flushAndSubmit(surface.get(), GrSyncCpu::kYes);

                GLAsyncTracker asyncTracker{dContext.get()};
                injector.fReadPixelsFailError = GR_GL_INVALID_FRAMEBUFFER_OPERATION;
                injector.fFailNextReadPixels = true;
                surface->asyncRescaleAndReadPixelsYUV420(kRec601_SkYUVColorSpace,
                                                         SkColorSpace::MakeSRGB(),
                                                         SkIRect::MakeWH(64, 64),
                                                         {64, 64},
                                                         SkImage::RescaleGamma::kSrc,
                                                         SkImage::RescaleMode::kNearest,
                                                         GLAsyncTracker::Callback,
                                                         &asyncTracker);
                (void)dContext->submit(GrSyncCpu::kYes);
                REPORTER_ASSERT(reporter, injector.fDroppedReadPixelsCount == 1);
                REPORTER_ASSERT(reporter, asyncTracker.fCount == 1);
                REPORTER_ASSERT(reporter, asyncTracker.fGotNullResult);
                REPORTER_ASSERT(reporter, !dContext->oomed());
                REPORTER_ASSERT(reporter, !dContext->isDeviceLost());
                if (dContext->priv().caps()->transferFromSurfaceToBufferSupport()) {
                    REPORTER_ASSERT(reporter, dContext->abandoned());
                    REPORTER_ASSERT(reporter, asyncTracker.fObservedAbandoned);
                }

                surface.reset();
            }
        }
    }
}

// Verifies that GrGLGpu::checkFinishedCallbacks() / GrDirectContext::checkAsyncWorkCompletion()
// checks for fatal GL errors before firing pending finish callbacks: if OOM or context loss
// occurred after a non-sync submit(), checkAsyncWorkCompletion() must abandon the context first
// and deliver pending callbacks with abandoned() == true (and nullptr for AsyncReadPixelContext).
DEF_GANESH_TEST_FOR_GL_CONTEXT(GaneshSubmitFailure_GLCheckAsyncWorkCompletionFatalError,
                               reporter,
                               ctxInfo,
                               CtsEnforcement::kNever) {
    // 1. OOM detected when polling checkAsyncWorkCompletion() for an async readback.
    {
        GLFaultInjector injector;
        sk_sp<GrDirectContext> dContext = injector.makeContext(ctxInfo);
        REPORTER_ASSERT(reporter, dContext);
        if (dContext && injector.fBase->fFunctions.fClientWaitSync &&
            dContext->priv().caps()->transferFromSurfaceToBufferSupport()) {
            sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(
                    dContext.get(), skgpu::Budgeted::kYes, rgba_info(16, 16));
            REPORTER_ASSERT(reporter, surface);
            if (surface) {
                surface->getCanvas()->clear(SK_ColorGREEN);

                GLAsyncTracker asyncTracker{dContext.get()};
                surface->asyncRescaleAndReadPixels(rgba_info(16, 16),
                                                   SkIRect::MakeWH(16, 16),
                                                   SkImage::RescaleGamma::kSrc,
                                                   SkImage::RescaleMode::kNearest,
                                                   GLAsyncTracker::Callback,
                                                   &asyncTracker);
                REPORTER_ASSERT(reporter, asyncTracker.fCount == 0);

                // Keep the fence unsignaled during submit(kNo) so completion is deferred to
                // checkAsyncWorkCompletion().
                injector.fHoldSync = true;
                REPORTER_ASSERT(reporter, dContext->submit(GrSyncCpu::kNo));
                REPORTER_ASSERT(reporter, !dContext->abandoned());
                REPORTER_ASSERT(reporter, asyncTracker.fCount == 0);

                // Release the fence and latch an OOM before polling completion.
                injector.fHoldSync = false;
                injector.fLatchedError = GR_GL_OUT_OF_MEMORY;
                dContext->checkAsyncWorkCompletion();

                REPORTER_ASSERT(reporter, dContext->abandoned());
                REPORTER_ASSERT(reporter, dContext->oomed());
                REPORTER_ASSERT(reporter, !dContext->oomed());
                REPORTER_ASSERT(reporter, asyncTracker.fCount == 1);
                REPORTER_ASSERT(reporter, asyncTracker.fGotNullResult);
                REPORTER_ASSERT(reporter, asyncTracker.fObservedAbandoned);

                surface.reset();
            }
        }
    }

    // 2. Context loss detected when polling checkAsyncWorkCompletion() for a finish callback.
    {
        GLFaultInjector injector;
        sk_sp<GrDirectContext> dContext = injector.makeContext(ctxInfo);
        REPORTER_ASSERT(reporter, dContext);
        if (dContext && injector.fBase->fFunctions.fClientWaitSync) {
            sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(
                    dContext.get(), skgpu::Budgeted::kYes, rgba_info(16, 16));
            REPORTER_ASSERT(reporter, surface);
            if (surface) {
                surface->getCanvas()->clear(SK_ColorBLUE);

                CallbackTracker tracker{dContext.get()};
                GrDirectContext::FlushResult flushResult =
                        dContext->flush(surface.get(), tracker.makeFlushInfo());
                REPORTER_ASSERT(reporter, flushResult.fSuccess);

                injector.fHoldSync = true;
                REPORTER_ASSERT(reporter, dContext->submit(GrSyncCpu::kNo));
                REPORTER_ASSERT(reporter, !dContext->abandoned());
                REPORTER_ASSERT(reporter, tracker.fSubmittedCount == 1);
                REPORTER_ASSERT(reporter, tracker.fSubmittedSuccess);
                REPORTER_ASSERT(reporter, tracker.fFinishedCount == 0);

                injector.fHoldSync = false;
                injector.fStickyContextLost = true;
                dContext->checkAsyncWorkCompletion();

                REPORTER_ASSERT(reporter, dContext->abandoned());
                REPORTER_ASSERT(reporter, dContext->isDeviceLost());
                REPORTER_ASSERT(reporter, !dContext->oomed());
                REPORTER_ASSERT(reporter, tracker.fFinishedCount == 1);
                REPORTER_ASSERT(reporter, tracker.fFinishedObservedAbandoned);

                surface.reset();
            }
        }
    }
}
#endif  // defined(SK_GL)
