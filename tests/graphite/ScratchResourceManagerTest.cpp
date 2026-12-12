/*
 * Copyright 2026 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "tests/Test.h"

#include "include/core/SkColor.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkSize.h"
#include "include/gpu/graphite/Context.h"
#include "include/gpu/graphite/Recorder.h"
#include "src/gpu/graphite/Caps.h"
#include "src/gpu/graphite/RecorderPriv.h"
#include "src/gpu/graphite/ResourceProvider.h"
#include "src/gpu/graphite/ResourceTypes.h"
#include "src/gpu/graphite/RuntimeEffectDictionary.h"
#include "src/gpu/graphite/ScratchResourceManager.h"
#include "src/gpu/graphite/Texture.h"
#include "src/gpu/graphite/TextureProxy.h"
#include "src/gpu/graphite/draw/DrawContext.h"
#include "src/gpu/graphite/task/DrawTask.h"
#include "src/gpu/graphite/task/Task.h"
#include "src/gpu/graphite/task/TaskList.h"

#include <memory>
#include <string_view>
#include <utility>

namespace skgpu::graphite {
namespace {

sk_sp<TextureProxy> make_scratch_proxy(Recorder* recorder,
                                       SkISize dimensions,
                                       std::string_view label) {
    const Caps* caps = recorder->priv().caps();
    Protected isProtected = Protected(caps->protectedSupport());
    TextureInfo texInfo = caps->getDefaultSampledTextureInfo(
            kRGBA_8888_SkColorType, Mipmapped::kNo, isProtected, Renderable::kYes);
    return TextureProxy::Make(
            caps, recorder->priv().resourceProvider(), dimensions, texInfo, Budgeted::kYes, label);
}

sk_sp<DrawContext> make_draw_context(const Recorder* recorder, sk_sp<TextureProxy> target) {
    const Caps* caps = recorder->priv().caps();
    SkColorInfo colorInfo{kRGBA_8888_SkColorType, kPremul_SkAlphaType, nullptr};
    SkISize dimensions = target->dimensions();
    return DrawContext::Make(caps,
                             std::move(target),
                             dimensions,
                             colorInfo,
                             {},
                             /*allowUnpremul=*/false);
}

sk_sp<Task> make_clear_draw_task(Recorder* recorder, DrawContext* dc, const SkColor4f& color) {
    dc->clear(color);
    dc->flush(recorder);
    return dc->snapDrawTask();
}

// Test task that optionally marks a proxy in use and then discards itself, setting `*fDestroyed`
// when its destructor runs.
class DiscardingProbeTask final : public Task {
public:
    DiscardingProbeTask(sk_sp<TextureProxy> proxy, bool* destroyed)
            : fProxy(std::move(proxy)), fDestroyed(destroyed) {}
    ~DiscardingProbeTask() override { *fDestroyed = true; }

    Status prepareResources(ResourceProvider*,
                            ScratchResourceManager* scratchManager,
                            sk_sp<const RuntimeEffectDictionary>) override {
        if (fProxy) {
            scratchManager->markResourceInUse(fProxy.get());
        }
        return Status::kDiscard;
    }

    Status addCommands(Context*, CommandBuffer*, ReplayTargetData) override {
        return Status::kSuccess;
    }

private:
    sk_sp<TextureProxy> fProxy;
    bool* fDestroyed;
};

// Test task that asserts `*fFlag == fExpected` during prepareResources().
class AssertFlagTask final : public Task {
public:
    AssertFlagTask(skiatest::Reporter* reporter, const bool* flag, bool expected)
            : fReporter(reporter), fFlag(flag), fExpected(expected) {}

    Status prepareResources(ResourceProvider*,
                            ScratchResourceManager*,
                            sk_sp<const RuntimeEffectDictionary>) override {
        REPORTER_ASSERT(fReporter, *fFlag == fExpected);
        return Status::kSuccess;
    }

    Status addCommands(Context*, CommandBuffer*, ReplayTargetData) override {
        return Status::kSuccess;
    }

private:
    skiatest::Reporter* fReporter;
    const bool* fFlag;
    bool fExpected;
};

}  // namespace

// Regression test for a use-after-free in ScratchResourceManager when a DrawTask registers itself
// as in-use and then returns kDiscard: if TaskList::visitTasks drops the last reference to the
// DrawTask before the following RenderPassTask calls notifyResourcesConsumed(), holding a raw
// pointer to the DrawTask on ScratchResourceManager's stack causes a UAF.
DEF_GRAPHITE_TEST_FOR_ALL_CONTEXTS(GraphiteScratchDiscardedDrawTaskTest,
                                   reporter,
                                   context,
                                   CtsEnforcement::kNextRelease) {
    std::unique_ptr<Recorder> recorder = context->makeRecorder();
    ResourceProvider* resourceProvider = recorder->priv().resourceProvider();
    auto rteDict = sk_make_sp<RuntimeEffectDictionary>();

    constexpr SkISize kLayerSize = {64, 64};
    constexpr SkISize kInnerSize = {32, 32};

    sk_sp<TextureProxy> innerProxy = make_scratch_proxy(recorder.get(), kInnerSize, "InnerLayer");
    sk_sp<TextureProxy> layerProxy = make_scratch_proxy(recorder.get(), kLayerSize, "OuterLayer");
    sk_sp<TextureProxy> tileProxy = make_scratch_proxy(recorder.get(), kLayerSize, "TileTarget");
    sk_sp<TextureProxy> reuseProxy = make_scratch_proxy(recorder.get(), kLayerSize, "ReuseLayer");
    sk_sp<TextureProxy> consumerProxy =
            make_scratch_proxy(recorder.get(), kLayerSize, "ReuseConsumer");
    REPORTER_ASSERT(reporter, innerProxy && layerProxy && tileProxy && reuseProxy && consumerProxy);

    sk_sp<DrawContext> innerDC = make_draw_context(recorder.get(), innerProxy);
    sk_sp<DrawContext> layerDC = make_draw_context(recorder.get(), layerProxy);
    sk_sp<DrawContext> tileDC = make_draw_context(recorder.get(), tileProxy);
    sk_sp<DrawContext> reuseDC = make_draw_context(recorder.get(), reuseProxy);
    sk_sp<DrawContext> consumerDC = make_draw_context(recorder.get(), consumerProxy);
    REPORTER_ASSERT(reporter, innerDC && layerDC && tileDC && reuseDC && consumerDC);

    // 1. Instantiate innerProxy and layerProxy via normal RenderPassTasks.
    sk_sp<Task> innerTask = make_clear_draw_task(recorder.get(), innerDC.get(), SkColors::kRed);
    sk_sp<Task> layerInitTask =
            make_clear_draw_task(recorder.get(), layerDC.get(), SkColors::kBlue);
    REPORTER_ASSERT(reporter, innerTask && layerInitTask);

    // 2. Build a second DrawTask T for layerProxy whose only child is innerTask (which will already
    // be prepared by the time T is visited on the root list, so T returns kDiscard on visit 1).
    layerDC->recordDependency(innerTask);
    sk_sp<Task> discardedLayerTask = layerDC->snapDrawTask();
    REPORTER_ASSERT(reporter, discardedLayerTask);

    // 3. Tile DrawTask references both innerTask and T before its own RenderPassTask.
    tileDC->recordDependency(innerTask);
    tileDC->recordDependency(discardedLayerTask);
    sk_sp<Task> tileTask = make_clear_draw_task(recorder.get(), tileDC.get(), SkColors::kGreen);
    REPORTER_ASSERT(reporter, tileTask);

    // 4. A subsequent same-sized scratch layer to verify layerProxy's scratch texture is returned
    // and recycled after tileTask consumes it.
    sk_sp<Task> reuseLayerTask =
            make_clear_draw_task(recorder.get(), reuseDC.get(), SkColors::kYellow);
    consumerDC->recordDependency(reuseLayerTask);
    sk_sp<Task> consumerTask =
            make_clear_draw_task(recorder.get(), consumerDC.get(), SkColors::kCyan);
    REPORTER_ASSERT(reporter, reuseLayerTask && consumerTask);

    // Assemble the root task list and drop local references so discardedLayerTask is owned only by
    // rootTasks and tileTask.
    TaskList rootTasks;
    rootTasks.add(std::move(layerInitTask));
    rootTasks.add(std::move(innerTask));
    rootTasks.add(std::move(discardedLayerTask));
    rootTasks.add(std::move(tileTask));
    rootTasks.add(std::move(reuseLayerTask));
    rootTasks.add(std::move(consumerTask));

    auto counts = std::make_unique<ProxyReadCountMap>();
    counts->increment(innerProxy.get());
    counts->increment(layerProxy.get());
    counts->increment(reuseProxy.get());

    ScratchResourceManager scratchManager{resourceProvider, std::move(counts)};
    Task::Status status = rootTasks.prepareResources(resourceProvider, &scratchManager, rteDict);
    REPORTER_ASSERT(reporter, status == Task::Status::kSuccess);

    REPORTER_ASSERT(reporter, layerProxy->isInstantiated());
    REPORTER_ASSERT(reporter, reuseProxy->isInstantiated());
    REPORTER_ASSERT(reporter, layerProxy->texture()->shareable() == Shareable::kScratch);
    REPORTER_ASSERT(reporter, reuseProxy->texture() == layerProxy->texture());
    REPORTER_ASSERT(reporter, scratchManager.pendingReadCount(innerProxy.get()) == 0);
    REPORTER_ASSERT(reporter, scratchManager.pendingReadCount(layerProxy.get()) == 0);
    REPORTER_ASSERT(reporter, scratchManager.pendingReadCount(reuseProxy.get()) == 0);
}

// Verify that when a discarded DrawTask was the sole remaining owner of its target TextureProxy,
// TaskList::prepareResources() transfers ownership via ScratchResourceManager::deferRelease(),
// keeping the proxy alive through notifyResourcesConsumed() so its scratch texture is returned.
DEF_GRAPHITE_TEST_FOR_ALL_CONTEXTS(GraphiteScratchDiscardedSoleOwnerProxyTest,
                                   reporter,
                                   context,
                                   CtsEnforcement::kNextRelease) {
    std::unique_ptr<Recorder> recorder = context->makeRecorder();
    ResourceProvider* resourceProvider = recorder->priv().resourceProvider();
    auto rteDict = sk_make_sp<RuntimeEffectDictionary>();

    constexpr SkISize kSize = {48, 48};
    sk_sp<TextureProxy> orphanProxy = make_scratch_proxy(recorder.get(), kSize, "OrphanScratch");
    sk_sp<TextureProxy> tileProxy = make_scratch_proxy(recorder.get(), kSize, "TileTarget");
    REPORTER_ASSERT(reporter, orphanProxy && tileProxy);

    const TextureProxy* orphanProxyPtr = orphanProxy.get();
    auto counts = std::make_unique<ProxyReadCountMap>();
    counts->increment(orphanProxyPtr);

    ScratchResourceManager scratchManager{resourceProvider, std::move(counts)};
    REPORTER_ASSERT(reporter,
                    TextureProxy::InstantiateIfNotLazy(&scratchManager, orphanProxy.get()));
    const Texture* scratchTexPtr = orphanProxy->texture();
    REPORTER_ASSERT(reporter, scratchTexPtr && scratchTexPtr->shareable() == Shareable::kScratch);

    // Move the last ref of orphanProxy into an empty DrawTask (whose empty TaskList returns
    // kDiscard on its very first visit).
    sk_sp<Task> emptyDrawTask = sk_make_sp<DrawTask>(std::move(orphanProxy));

    sk_sp<DrawContext> tileDC = make_draw_context(recorder.get(), tileProxy);
    REPORTER_ASSERT(reporter, tileDC);
    tileDC->recordDependency(std::move(emptyDrawTask));
    sk_sp<Task> tileTask = make_clear_draw_task(recorder.get(), tileDC.get(), SkColors::kGreen);
    REPORTER_ASSERT(reporter, tileTask);

    TaskList rootTasks;
    rootTasks.add(std::move(tileTask));

    Task::Status status = rootTasks.prepareResources(resourceProvider, &scratchManager, rteDict);
    REPORTER_ASSERT(reporter, status == Task::Status::kSuccess);
    REPORTER_ASSERT(reporter, scratchManager.pendingReadCount(orphanProxyPtr) == 0);

    // Confirm the scratch texture was returned to the pool by requesting a matching one and
    // returning it before ~ScratchResourceManager().
    sk_sp<TextureProxy> nextProxy = make_scratch_proxy(recorder.get(), kSize, "NextScratch");
    REPORTER_ASSERT(reporter, nextProxy);
    REPORTER_ASSERT(reporter, TextureProxy::InstantiateIfNotLazy(&scratchManager, nextProxy.get()));
    REPORTER_ASSERT(reporter, nextProxy->texture() == scratchTexPtr);
    scratchManager.returnTexture(nextProxy->refTexture());
}

// Verify that TaskList::prepareResources() releases non-registering discarded tasks immediately,
// and releases deferred tasks as soon as notifyResourcesConsumed() drains the scope (before
// popScope()).
DEF_GRAPHITE_TEST_FOR_ALL_CONTEXTS(GraphiteScratchDeferredReleaseOnConsumeTest,
                                   reporter,
                                   context,
                                   CtsEnforcement::kNextRelease) {
    std::unique_ptr<Recorder> recorder = context->makeRecorder();
    ResourceProvider* resourceProvider = recorder->priv().resourceProvider();
    auto rteDict = sk_make_sp<RuntimeEffectDictionary>();

    constexpr SkISize kSize = {32, 32};
    sk_sp<TextureProxy> trackedProxy = make_scratch_proxy(recorder.get(), kSize, "TrackedScratch");
    sk_sp<TextureProxy> tileProxy = make_scratch_proxy(recorder.get(), kSize, "TileTarget");
    REPORTER_ASSERT(reporter, trackedProxy && tileProxy);

    const TextureProxy* trackedProxyPtr = trackedProxy.get();
    auto counts = std::make_unique<ProxyReadCountMap>();
    counts->increment(trackedProxyPtr);

    ScratchResourceManager scratchManager{resourceProvider, std::move(counts)};
    REPORTER_ASSERT(reporter,
                    TextureProxy::InstantiateIfNotLazy(&scratchManager, trackedProxy.get()));

    bool untrackedDestroyed = false;
    bool trackedDestroyed = false;

    sk_sp<DrawContext> tileDC = make_draw_context(recorder.get(), tileProxy);
    REPORTER_ASSERT(reporter, tileDC);

    // 1. A discarded task that did not register a proxy should be released immediately.
    tileDC->recordDependency(sk_make_sp<DiscardingProbeTask>(nullptr, &untrackedDestroyed));
    tileDC->recordDependency(
            sk_make_sp<AssertFlagTask>(reporter, &untrackedDestroyed, /*expected=*/true));

    // 2. A discarded task that registered a proxy stays alive until the following RenderPassTask
    // calls notifyResourcesConsumed(), and is destroyed immediately afterward (before popScope()).
    tileDC->recordDependency(
            sk_make_sp<DiscardingProbeTask>(std::move(trackedProxy), &trackedDestroyed));
    tileDC->recordDependency(
            sk_make_sp<AssertFlagTask>(reporter, &trackedDestroyed, /*expected=*/false));
    tileDC->clear(SkColors::kGreen);
    tileDC->flush(recorder.get());
    tileDC->recordDependency(
            sk_make_sp<AssertFlagTask>(reporter, &trackedDestroyed, /*expected=*/true));

    sk_sp<Task> tileTask = tileDC->snapDrawTask();
    REPORTER_ASSERT(reporter, tileTask);

    TaskList rootTasks;
    rootTasks.add(std::move(tileTask));

    Task::Status status = rootTasks.prepareResources(resourceProvider, &scratchManager, rteDict);
    REPORTER_ASSERT(reporter, status == Task::Status::kSuccess);
    REPORTER_ASSERT(reporter, untrackedDestroyed);
    REPORTER_ASSERT(reporter, trackedDestroyed);
    REPORTER_ASSERT(reporter, scratchManager.pendingReadCount(trackedProxyPtr) == 0);
}

}  // namespace skgpu::graphite
