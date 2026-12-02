/*
 * Copyright 2016 Google Inc.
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
#include "include/core/SkRefCnt.h"
#include "include/core/SkSurface.h"
#include "include/core/SkTypes.h"
#include "include/gpu/GpuTypes.h"
#include "include/gpu/ganesh/GrBackendSurface.h"
#include "include/gpu/ganesh/GrContextOptions.h"
#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/ganesh/GrTypes.h"
#include "include/gpu/ganesh/SkSurfaceGanesh.h"
#include "include/gpu/ganesh/mock/GrMockTypes.h"
#include "include/private/chromium/GrPromiseImageTexture.h"
#include "include/private/chromium/SkImageChromium.h"
#include "src/gpu/ganesh/GrDirectContextPriv.h"
#include "src/gpu/ganesh/GrOnFlushResourceProvider.h"
#include "src/gpu/ganesh/mock/GrMockGpu.h"
#include "tests/CtsEnforcement.h"
#include "tests/Test.h"
#include "tools/gpu/ContextType.h"

#include <optional>
#include <string_view>
#include <vector>

using namespace sk_gpu_test;

DEF_GANESH_TEST(GrContext_abandonContext, reporter, options, CtsEnforcement::kApiLevel_T) {
    for (int testType = 0; testType < 6; ++testType) {
        for (int i = 0; i < skgpu::kContextTypeCount; ++i) {
            GrContextFactory testFactory(options);
            auto ctxType = static_cast<skgpu::ContextType>(i);
            ContextInfo info = testFactory.getContextInfo(ctxType);
            if (auto context = info.directContext()) {
                switch (testType) {
                    case 0:
                        context->abandonContext();
                        break;
                    case 1:
                        context->releaseResourcesAndAbandonContext();
                        break;
                    case 2:
                        context->abandonContext();
                        context->abandonContext();
                        break;
                    case 3:
                        context->abandonContext();
                        context->releaseResourcesAndAbandonContext();
                        break;
                    case 4:
                        context->releaseResourcesAndAbandonContext();
                        context->abandonContext();
                        break;
                    case 5:
                        context->releaseResourcesAndAbandonContext();
                        context->releaseResourcesAndAbandonContext();
                        break;
                }
            }
        }
    }
}

namespace {

class FailingPreFlushCallback : public GrOnFlushCallbackObject {
public:
    explicit FailingPreFlushCallback(GrMockGpu* loseDeviceGpu = nullptr)
            : fLoseDeviceGpu(loseDeviceGpu) {}

    bool preFlush(GrOnFlushResourceProvider*) override {
        if (fLoseDeviceGpu) {
            fLoseDeviceGpu->testingOnly_setDeviceLost();
        }
        return false;
    }

    bool retainOnFreeGpuResources() override { return true; }

private:
    GrMockGpu* fLoseDeviceGpu;
};

struct AbandonState {
    int fCallCount = 0;
    int fResourceCountInCallback = -1;
    std::optional<GrContextAbandonReason> fReason;
    bool fWasAbandonedInCallback = false;
    bool fReentrantAbandon = false;
    GrDirectContext* fContext = nullptr;
    std::vector<std::string_view>* fEvents = nullptr;
};

void record_abandon(GrDirectContextWillAbandonContext ctx, GrContextAbandonReason reason) {
    auto* state = static_cast<AbandonState*>(ctx);
    ++state->fCallCount;
    state->fReason = reason;
    if (state->fEvents) {
        state->fEvents->push_back("abandon");
    }
    if (state->fContext) {
        state->fWasAbandonedInCallback = state->fContext->abandoned();
        state->fContext->getResourceCacheUsage(&state->fResourceCountInCallback, nullptr);
        if (state->fReentrantAbandon) {
            state->fContext->abandonContext();
            state->fContext->releaseResourcesAndAbandonContext();
        }
    }
}

}  // namespace

DEF_GANESH_TEST(GrContext_abandonCallbackClientRequested,
                reporter,
                baseOptions,
                CtsEnforcement::kNextRelease) {
    for (int testType = 0; testType < 6; ++testType) {
        for (int i = 0; i < skgpu::kContextTypeCount; ++i) {
            AbandonState state;
            state.fReentrantAbandon = true;

            GrContextOptions options = baseOptions;
            options.fContextWillAbandonContext = &state;
            options.fContextWillAbandonProc = record_abandon;

            GrContextFactory testFactory(options);
            auto ctxType = static_cast<skgpu::ContextType>(i);
            ContextInfo info = testFactory.getContextInfo(ctxType);
            if (auto context = info.directContext()) {
                state.fContext = context;
                REPORTER_ASSERT(reporter, state.fCallCount == 0);
                switch (testType) {
                    case 0:
                        context->abandonContext();
                        break;
                    case 1:
                        context->releaseResourcesAndAbandonContext();
                        break;
                    case 2:
                        context->abandonContext();
                        context->abandonContext();
                        break;
                    case 3:
                        context->abandonContext();
                        context->releaseResourcesAndAbandonContext();
                        break;
                    case 4:
                        context->releaseResourcesAndAbandonContext();
                        context->abandonContext();
                        break;
                    case 5:
                        context->releaseResourcesAndAbandonContext();
                        context->releaseResourcesAndAbandonContext();
                        break;
                }
                REPORTER_ASSERT(reporter, state.fCallCount == 1);
                REPORTER_ASSERT(reporter,
                                state.fReason == GrContextAbandonReason::kClientRequested);
                REPORTER_ASSERT(reporter, state.fWasAbandonedInCallback);
            }
        }
    }
}

DEF_GANESH_TEST(GrContext_abandonCallbackFlushFailure,
                reporter,
                /* options */,
                CtsEnforcement::kNever) {
    std::vector<std::string_view> events;
    AbandonState state;
    state.fEvents = &events;

    GrMockOptions mockOptions;
    GrContextOptions ctxOptions;
    ctxOptions.fContextWillAbandonContext = &state;
    ctxOptions.fContextWillAbandonProc = record_abandon;

    sk_sp<GrDirectContext> dContext = GrDirectContext::MakeMock(&mockOptions, ctxOptions);
    REPORTER_ASSERT(reporter, dContext);
    if (!dContext) {
        return;
    }
    state.fContext = dContext.get();

    SkImageInfo ii = SkImageInfo::MakeN32Premul(16, 16);
    sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(dContext.get(), skgpu::Budgeted::kNo, ii);
    REPORTER_ASSERT(reporter, surface);
    if (!surface) {
        return;
    }

    FailingPreFlushCallback failCB;
    dContext->priv().addOnFlushCallbackObject(&failCB);

    surface->getCanvas()->clear(SK_ColorRED);

    GrFlushInfo flushInfo;
    flushInfo.fSubmittedContext = &events;
    flushInfo.fSubmittedProc = [](GrGpuSubmittedContext ctx, bool success) {
        static_cast<std::vector<std::string_view>*>(ctx)->push_back(
                success ? "submitted_ok" : "submitted_fail");
    };
    flushInfo.fFinishedContext = &events;
    flushInfo.fFinishedProc = [](GrGpuFinishedContext ctx) {
        static_cast<std::vector<std::string_view>*>(ctx)->push_back("finished");
    };

    GrDirectContext::FlushResult result = dContext->flush(surface.get(), flushInfo);
    REPORTER_ASSERT(reporter, !result.fSuccess);
    dContext->priv().testingOnly_removeOnFlushCallbackObject(&failCB);

#if defined(SK_LEGACY_FLUSH_FAILURE)
    REPORTER_ASSERT(reporter, !dContext->abandoned());
    REPORTER_ASSERT(reporter, state.fCallCount == 0);
#else
    REPORTER_ASSERT(reporter, dContext->abandoned());
    REPORTER_ASSERT(reporter, state.fCallCount == 1);
    REPORTER_ASSERT(reporter, state.fReason == GrContextAbandonReason::kFlushFailure);
    REPORTER_ASSERT(reporter, state.fWasAbandonedInCallback);
    // The abandon callback must fire before GrFlushInfo's submitted/finished procs.
    REPORTER_ASSERT(reporter, events.size() == 3);
    if (events.size() == 3) {
        REPORTER_ASSERT(reporter, events[0] == "abandon");
        REPORTER_ASSERT(reporter, events[1] == "submitted_fail");
        REPORTER_ASSERT(reporter, events[2] == "finished");
    }
#endif
}

DEF_GANESH_TEST(GrContext_abandonCallbackPromiseImageNullFulfill,
                reporter,
                /* options */,
                CtsEnforcement::kNever) {
    AbandonState state;
    GrMockOptions mockOptions;
    GrContextOptions ctxOptions;
    ctxOptions.fContextWillAbandonContext = &state;
    ctxOptions.fContextWillAbandonProc = record_abandon;

    sk_sp<GrDirectContext> dContext = GrDirectContext::MakeMock(&mockOptions, ctxOptions);
    REPORTER_ASSERT(reporter, dContext);
    if (!dContext) {
        return;
    }

    SkImageInfo ii = SkImageInfo::MakeN32Premul(16, 16);
    sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(dContext.get(), skgpu::Budgeted::kNo, ii);
    REPORTER_ASSERT(reporter, surface);
    if (!surface) {
        return;
    }

    GrBackendFormat format =
            dContext->defaultBackendFormat(kRGBA_8888_SkColorType, GrRenderable::kNo);
    auto fulfill = [](SkImages::PromiseImageTextureContext) {
        return sk_sp<GrPromiseImageTexture>();
    };
    auto release = [](SkImages::PromiseImageTextureContext) {};

    sk_sp<SkImage> promiseImg = SkImages::PromiseTextureFrom(dContext->threadSafeProxy(),
                                                             format,
                                                             {16, 16},
                                                             skgpu::Mipmapped::kNo,
                                                             kTopLeft_GrSurfaceOrigin,
                                                             kRGBA_8888_SkColorType,
                                                             kPremul_SkAlphaType,
                                                             nullptr,
                                                             fulfill,
                                                             release,
                                                             nullptr);
    REPORTER_ASSERT(reporter, promiseImg);
    if (!promiseImg) {
        return;
    }

    surface->getCanvas()->drawImage(promiseImg, 0, 0);
    GrDirectContext::FlushResult result = dContext->flushAndSubmit(surface.get(), GrSyncCpu::kYes);
    REPORTER_ASSERT(reporter, !result.fSuccess);
    REPORTER_ASSERT(reporter, !dContext->abandoned());
    REPORTER_ASSERT(reporter, state.fCallCount == 0);
}

DEF_GANESH_TEST(GrContext_abandonCallbackDeviceLostAndSubmit,
                reporter,
                /* options */,
                CtsEnforcement::kNever) {
    auto makeMockContext = [](AbandonState* state) {
        GrMockOptions mockOptions;
        GrContextOptions ctxOptions;
        ctxOptions.fContextWillAbandonContext = state;
        ctxOptions.fContextWillAbandonProc = record_abandon;
        sk_sp<GrDirectContext> dContext = GrDirectContext::MakeMock(&mockOptions, ctxOptions);
        if (dContext) {
            state->fContext = dContext.get();
        }
        return dContext;
    };

    // 1. Device lost detected via abandoned().
    {
        AbandonState state;
        sk_sp<GrDirectContext> dContext = makeMockContext(&state);
        REPORTER_ASSERT(reporter, dContext);
        if (dContext) {
            auto* mockGpu = static_cast<GrMockGpu*>(dContext->priv().getGpu());
            mockGpu->testingOnly_setDeviceLost();
            REPORTER_ASSERT(reporter, dContext->abandoned());
            REPORTER_ASSERT(reporter, state.fCallCount == 1);
            REPORTER_ASSERT(reporter, state.fReason == GrContextAbandonReason::kDeviceLost);
            REPORTER_ASSERT(reporter, state.fWasAbandonedInCallback);
            // Subsequent calls must not fire the callback again.
            REPORTER_ASSERT(reporter, dContext->isDeviceLost());
            dContext->abandonContext();
            REPORTER_ASSERT(reporter, state.fCallCount == 1);
        }
    }

    // 2. Device lost detected via isDeviceLost().
    {
        AbandonState state;
        sk_sp<GrDirectContext> dContext = makeMockContext(&state);
        REPORTER_ASSERT(reporter, dContext);
        if (dContext) {
            auto* mockGpu = static_cast<GrMockGpu*>(dContext->priv().getGpu());
            mockGpu->testingOnly_setDeviceLost();
            REPORTER_ASSERT(reporter, dContext->isDeviceLost());
            REPORTER_ASSERT(reporter, state.fCallCount == 1);
            REPORTER_ASSERT(reporter, state.fReason == GrContextAbandonReason::kDeviceLost);
            REPORTER_ASSERT(reporter, state.fWasAbandonedInCallback);
        }
    }

    // 3. Device lost during submit().
    {
        AbandonState state;
        sk_sp<GrDirectContext> dContext = makeMockContext(&state);
        REPORTER_ASSERT(reporter, dContext);
        if (dContext) {
            auto* mockGpu = static_cast<GrMockGpu*>(dContext->priv().getGpu());
            mockGpu->testingOnly_setFailNextSubmit(/*loseDevice=*/true);
            REPORTER_ASSERT(reporter, !dContext->submit());
            REPORTER_ASSERT(reporter, dContext->abandoned());
            REPORTER_ASSERT(reporter, dContext->isDeviceLost());
            REPORTER_ASSERT(reporter, state.fCallCount == 1);
            REPORTER_ASSERT(reporter, state.fReason == GrContextAbandonReason::kDeviceLost);
            REPORTER_ASSERT(reporter, state.fWasAbandonedInCallback);
        }
    }

    // 4. Non-device-lost failure during submit().
    {
        AbandonState state;
        sk_sp<GrDirectContext> dContext = makeMockContext(&state);
        REPORTER_ASSERT(reporter, dContext);
        if (dContext) {
            auto* mockGpu = static_cast<GrMockGpu*>(dContext->priv().getGpu());
            mockGpu->testingOnly_setFailNextSubmit(/*loseDevice=*/false);
            REPORTER_ASSERT(reporter, !dContext->submit());
#if defined(SK_LEGACY_FLUSH_FAILURE)
            REPORTER_ASSERT(reporter, !dContext->abandoned());
            REPORTER_ASSERT(reporter, state.fCallCount == 0);
#else
            REPORTER_ASSERT(reporter, dContext->abandoned());
            REPORTER_ASSERT(reporter, !dContext->isDeviceLost());
            REPORTER_ASSERT(reporter, state.fCallCount == 1);
            REPORTER_ASSERT(reporter, state.fReason == GrContextAbandonReason::kFlushFailure);
            REPORTER_ASSERT(reporter, state.fWasAbandonedInCallback);
#endif
        }
    }

    // 5. Device lost during a failing flush reports kDeviceLost (not kFlushFailure).
    {
        AbandonState state;
        sk_sp<GrDirectContext> dContext = makeMockContext(&state);
        REPORTER_ASSERT(reporter, dContext);
        if (dContext) {
            SkImageInfo ii = SkImageInfo::MakeN32Premul(16, 16);
            sk_sp<SkSurface> surface =
                    SkSurfaces::RenderTarget(dContext.get(), skgpu::Budgeted::kNo, ii);
            REPORTER_ASSERT(reporter, surface);
            if (surface) {
                auto* mockGpu = static_cast<GrMockGpu*>(dContext->priv().getGpu());
                FailingPreFlushCallback failCB(mockGpu);
                dContext->priv().addOnFlushCallbackObject(&failCB);
                surface->getCanvas()->clear(SK_ColorBLUE);
                GrDirectContext::FlushResult result = dContext->flush(surface.get(), GrFlushInfo{});
                REPORTER_ASSERT(reporter, !result.fSuccess);
                dContext->priv().testingOnly_removeOnFlushCallbackObject(&failCB);
#if !defined(SK_LEGACY_FLUSH_FAILURE)
                REPORTER_ASSERT(reporter, dContext->abandoned());
                REPORTER_ASSERT(reporter, state.fCallCount == 1);
                REPORTER_ASSERT(reporter, state.fReason == GrContextAbandonReason::kDeviceLost);
#endif
            }
        }
    }
}

DEF_GANESH_TEST(GrContext_abandonCallbackOOM,
                reporter,
                /* options */,
                CtsEnforcement::kNever) {
    auto makeMockContext = [](AbandonState* state) {
        GrMockOptions mockOptions;
        GrContextOptions ctxOptions;
        ctxOptions.fContextWillAbandonContext = state;
        ctxOptions.fContextWillAbandonProc = record_abandon;
        sk_sp<GrDirectContext> dContext = GrDirectContext::MakeMock(&mockOptions, ctxOptions);
        if (dContext) {
            state->fContext = dContext.get();
        }
        return dContext;
    };

    // 1. OOM detected via abandoned().
    {
        AbandonState state;
        sk_sp<GrDirectContext> dContext = makeMockContext(&state);
        REPORTER_ASSERT(reporter, dContext);
        if (dContext) {
            auto* mockGpu = static_cast<GrMockGpu*>(dContext->priv().getGpu());
            mockGpu->testingOnly_setOOMed();
            REPORTER_ASSERT(reporter, dContext->abandoned());
            REPORTER_ASSERT(reporter, state.fCallCount == 1);
            REPORTER_ASSERT(reporter, state.fReason == GrContextAbandonReason::kOutOfMemory);
            REPORTER_ASSERT(reporter, state.fWasAbandonedInCallback);
            // abandoned() must not reset the OOM flag so oomed() still reports it once.
            REPORTER_ASSERT(reporter, dContext->oomed());
            REPORTER_ASSERT(reporter, !dContext->oomed());
            // Subsequent abandon calls must not fire the callback again.
            dContext->abandonContext();
            REPORTER_ASSERT(reporter, state.fCallCount == 1);
        }
    }

    // 2. OOM detected via oomed().
    {
        AbandonState state;
        sk_sp<GrDirectContext> dContext = makeMockContext(&state);
        REPORTER_ASSERT(reporter, dContext);
        if (dContext) {
            auto* mockGpu = static_cast<GrMockGpu*>(dContext->priv().getGpu());
            mockGpu->testingOnly_setOOMed();
            REPORTER_ASSERT(reporter, dContext->oomed());
            REPORTER_ASSERT(reporter, dContext->abandoned());
            REPORTER_ASSERT(reporter, state.fCallCount == 1);
            REPORTER_ASSERT(reporter, state.fReason == GrContextAbandonReason::kOutOfMemory);
            REPORTER_ASSERT(reporter, state.fWasAbandonedInCallback);
            REPORTER_ASSERT(reporter, !dContext->oomed());
            REPORTER_ASSERT(reporter, state.fCallCount == 1);
        }
    }
}

DEF_GANESH_TEST(GrContext_abandonCallbackNotCalledOnDestruction,
                reporter,
                /* options */,
                CtsEnforcement::kNever) {
    // 1. Normal destruction does not invoke the abandon callback.
    {
        AbandonState state;
        int deleteCount = 0;

        GrMockOptions mockOptions;
        GrContextOptions ctxOptions;
        ctxOptions.fContextWillAbandonContext = &state;
        ctxOptions.fContextWillAbandonProc = record_abandon;
        ctxOptions.fContextDeleteContext = &deleteCount;
        ctxOptions.fContextDeleteProc = [](GrDirectContextDestroyedContext ctx) {
            ++(*static_cast<int*>(ctx));
        };

        {
            sk_sp<GrDirectContext> dContext = GrDirectContext::MakeMock(&mockOptions, ctxOptions);
            REPORTER_ASSERT(reporter, dContext);
        }

        REPORTER_ASSERT(reporter, state.fCallCount == 0);
        REPORTER_ASSERT(reporter, deleteCount == 1);
    }

    // 2. A failing flush during ~GrDirectContext() must not invoke the abandon callback.
    {
        AbandonState state;
        int deleteCount = 0;
        FailingPreFlushCallback failCB;

        GrMockOptions mockOptions;
        GrContextOptions ctxOptions;
        ctxOptions.fContextWillAbandonContext = &state;
        ctxOptions.fContextWillAbandonProc = record_abandon;
        ctxOptions.fContextDeleteContext = &deleteCount;
        ctxOptions.fContextDeleteProc = [](GrDirectContextDestroyedContext ctx) {
            ++(*static_cast<int*>(ctx));
        };

        {
            sk_sp<GrDirectContext> dContext = GrDirectContext::MakeMock(&mockOptions, ctxOptions);
            REPORTER_ASSERT(reporter, dContext);
            if (dContext) {
                SkImageInfo ii = SkImageInfo::MakeN32Premul(16, 16);
                sk_sp<SkSurface> surface =
                        SkSurfaces::RenderTarget(dContext.get(), skgpu::Budgeted::kNo, ii);
                REPORTER_ASSERT(reporter, surface);
                if (surface) {
                    dContext->priv().addOnFlushCallbackObject(&failCB);
                    surface->getCanvas()->clear(SK_ColorGREEN);
                    // Drop the surface while leaving the unflushed draw pending so
                    // ~GrDirectContext() triggers flushAndSubmit(), which fails.
                    surface.reset();
                }
            }
        }

        REPORTER_ASSERT(reporter, state.fCallCount == 0);
        REPORTER_ASSERT(reporter, deleteCount == 1);
    }
}

DEF_GANESH_TEST(GrContext_abandonCallbackFiresBeforeResourceRelease,
                reporter,
                /* options */,
                CtsEnforcement::kNever) {
    enum class Mode {
        kAbandonContext,
        kReleaseResourcesAndAbandonContext,
        kFlushFailure,
    };

    for (Mode mode : {Mode::kAbandonContext,
                      Mode::kReleaseResourcesAndAbandonContext,
                      Mode::kFlushFailure}) {
#if defined(SK_LEGACY_FLUSH_FAILURE)
        if (mode == Mode::kFlushFailure) {
            continue;
        }
#endif
        std::vector<std::string_view> events;
        AbandonState state;
        state.fEvents = &events;

        GrMockOptions mockOptions;
        GrContextOptions ctxOptions;
        ctxOptions.fContextWillAbandonContext = &state;
        ctxOptions.fContextWillAbandonProc = record_abandon;

        sk_sp<GrDirectContext> dContext = GrDirectContext::MakeMock(&mockOptions, ctxOptions);
        REPORTER_ASSERT(reporter, dContext);
        if (!dContext) {
            continue;
        }
        state.fContext = dContext.get();

        // Create and instantiate a budgeted surface so the resource cache is non-empty.
        SkImageInfo ii = SkImageInfo::MakeN32Premul(16, 16);
        sk_sp<SkSurface> budgetedSurface =
                SkSurfaces::RenderTarget(dContext.get(), skgpu::Budgeted::kYes, ii);
        REPORTER_ASSERT(reporter, budgetedSurface);
        if (!budgetedSurface) {
            continue;
        }
        budgetedSurface->getCanvas()->clear(SK_ColorRED);
        dContext->flushAndSubmit(budgetedSurface.get(), GrSyncCpu::kYes);

        int resourceCountBefore = 0;
        dContext->getResourceCacheUsage(&resourceCountBefore, nullptr);
        REPORTER_ASSERT(reporter, resourceCountBefore > 0);

        // Wrap a backend texture with a release proc so we can verify callback ordering.
        GrBackendTexture beTex = dContext->createBackendTexture(
                16, 16, kRGBA_8888_SkColorType, skgpu::Mipmapped::kNo, GrRenderable::kYes);
        REPORTER_ASSERT(reporter, beTex.isValid());
        if (!beTex.isValid()) {
            continue;
        }
        auto releaseProc = [](SkSurfaces::ReleaseContext ctx) {
            static_cast<std::vector<std::string_view>*>(ctx)->push_back("release");
        };
        sk_sp<SkSurface> wrappedSurface = SkSurfaces::WrapBackendTexture(dContext.get(),
                                                                         beTex,
                                                                         kTopLeft_GrSurfaceOrigin,
                                                                         1,
                                                                         kRGBA_8888_SkColorType,
                                                                         nullptr,
                                                                         nullptr,
                                                                         releaseProc,
                                                                         &events);
        REPORTER_ASSERT(reporter, wrappedSurface);
        if (!wrappedSurface) {
            dContext->deleteBackendTexture(beTex);
            continue;
        }

        switch (mode) {
            case Mode::kAbandonContext:
                dContext->abandonContext();
                break;
            case Mode::kReleaseResourcesAndAbandonContext:
                dContext->releaseResourcesAndAbandonContext();
                break;
            case Mode::kFlushFailure: {
                FailingPreFlushCallback failCB;
                dContext->priv().addOnFlushCallbackObject(&failCB);
                budgetedSurface->getCanvas()->clear(SK_ColorBLUE);
                GrDirectContext::FlushResult result =
                        dContext->flush(budgetedSurface.get(), GrFlushInfo{});
                REPORTER_ASSERT(reporter, !result.fSuccess);
                dContext->priv().testingOnly_removeOnFlushCallbackObject(&failCB);
                break;
            }
        }

        int resourceCountAfter = -1;
        dContext->getResourceCacheUsage(&resourceCountAfter, nullptr);

        REPORTER_ASSERT(reporter, state.fCallCount == 1);
        REPORTER_ASSERT(reporter, state.fWasAbandonedInCallback);
        // GPU resources must still be live when the abandon callback fires, and released/abandoned
        // afterward.
        REPORTER_ASSERT(reporter, state.fResourceCountInCallback == resourceCountBefore);
        REPORTER_ASSERT(reporter, resourceCountAfter == 0);
        // The abandon callback must fire before the wrapped surface's release proc.
        REPORTER_ASSERT(reporter, events.size() == 2);
        if (events.size() == 2) {
            REPORTER_ASSERT(reporter, events[0] == "abandon");
            REPORTER_ASSERT(reporter, events[1] == "release");
        }

        wrappedSurface.reset();
        budgetedSurface.reset();
        dContext->deleteBackendTexture(beTex);
    }
}
