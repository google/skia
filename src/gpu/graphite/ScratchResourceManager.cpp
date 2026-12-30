/*
 * Copyright 2024 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "src/gpu/graphite/ScratchResourceManager.h"

#include "include/private/SkAssert.h"
#include "src/gpu/graphite/Resource.h"
#include "src/gpu/graphite/ResourceProvider.h"
#include "src/gpu/graphite/ResourceTypes.h"
#include "src/gpu/graphite/Texture.h"
#include "src/gpu/graphite/TextureProxy.h"

#include <utility>

namespace skgpu::graphite {

#if defined(SK_DEBUG)
bool ProxyReadCountMap::hasPendingReads() const {
    bool hasPendingReads = false;
    fCounts.foreach ([&hasPendingReads](const TextureProxy*, const Entry& entry) {
        hasPendingReads |= (entry.fReadCount > 0);
    });
    return hasPendingReads;
}
#endif

ScratchResourceManager::ScratchResourceManager(ResourceProvider* resourceProvider,
                                               std::unique_ptr<ProxyReadCountMap> proxyCounts)
        : fResourceProvider(resourceProvider)
        , fProxyReadCounts(std::move(proxyCounts)) {
    SkASSERT(resourceProvider);
    SkASSERT(fProxyReadCounts);
}

ScratchResourceManager::~ScratchResourceManager() {
    SkASSERT(fUnavailable.empty());
    SkASSERT(!fProxyReadCounts->hasPendingReads());
    SkASSERT(fPendingProxies.empty());
    SkASSERT(fDeferredReleases.empty());
    SkASSERT(fScopeDepth == 0);
}

sk_sp<Texture> ScratchResourceManager::getScratchTexture(SkISize dimensions,
                                                         const TextureInfo& info,
                                                         std::string_view label) {
    sk_sp<Texture> scratchTexture = fResourceProvider->findOrCreateScratchTexture(
            dimensions, info, label, fUnavailable);
    if (!scratchTexture) {
        return nullptr;
    }
    // Store the returned scratch texture into fUnavailable so that it is filtered from the
    // ResourceCache when going through *this* ScratchResourceManager. But the scratch texture will
    // remain visible to other Recorders.
    SkASSERT(!fUnavailable.contains(scratchTexture.get()));
    fUnavailable.add(scratchTexture.get());
    return scratchTexture;
}

void ScratchResourceManager::returnTexture(sk_sp<Texture> texture) {
    // Fails if trying to return a resource that didn't come from getScratchTexture()
    SkASSERT(fUnavailable.contains(texture.get()));
    fUnavailable.remove(texture.get());
}

void ScratchResourceManager::pushScope() {
    // Push a null pointer to mark the beginning of the list of pending proxies in the next depth
    fPendingProxies.push_back(nullptr);
    fScopeDepth++;
}

void ScratchResourceManager::popScope() {
    // Must have at least the null element to start the scope being popped
    SkASSERT(!fPendingProxies.empty());
    SkASSERT(fScopeDepth > 0);

    // TODO: Assert that the current sublist is empty (i.e. the back element is a null pointer) but
    // for now skip over them and leave them unconsumed to keep the unconsumed scratch resources
    // out of the pool so they remain valid in later recordings.
    int n = 0;
    while (fPendingProxies.fromBack(n)) {
        n++;
    }
    SkASSERT(n < fPendingProxies.size() && fPendingProxies.fromBack(n) == nullptr);
    // Remove all non-null proxies after the most recent null entry AND the null entry
    fPendingProxies.pop_back_n(n + 1);

    // Release any deferred objects from this scope now that its raw pointers have been popped.
    this->releaseDeferredForCurrentScope();
    fScopeDepth--;
}

void ScratchResourceManager::notifyResourcesConsumed() {
    // Should only be called inside a scope
    SkASSERT(!fPendingProxies.empty());
    SkASSERT(fScopeDepth > 0);

    int n = 0;
    while (const TextureProxy* proxy = fPendingProxies.fromBack(n)) {
        // Now that the consuming task has completed, decrement the read count of the target proxy.
        // If the count hits zero, this was the last pending read that needed the proxy's results so
        // we can return its scratch texture to the pool for reuse.
        SkASSERT(!proxy->isLazy() && proxy->isInstantiated());
        SkASSERT(fProxyReadCounts->get(proxy) > 0);
        if (fProxyReadCounts->decrement(proxy)) {
            // Targets disallowed from scratch reuse (e.g. copied on the root task list) still
            // decrement tracked reads here, but use non-scratch textures.
            if (proxy->isInstantiated() && proxy->texture()->shareable() == Shareable::kScratch) {
                this->returnTexture(proxy->refTexture());
            }
        }
        n++;
    }
    SkASSERT(n < fPendingProxies.size() && fPendingProxies.fromBack(n) == nullptr);
    // Remove all non-null proxies that were just consumed, but do not remove the null entry that
    // marks the start of this scope boundary.
    if (n > 0) {
        fPendingProxies.pop_back_n(n);
    }

    // All raw pointers in the current scope have been consumed and popped, so any deferred owners
    // for this scope can be released immediately.
    this->releaseDeferredForCurrentScope();
}

void ScratchResourceManager::markResourceInUse(const TextureProxy* proxy) {
    // Should only be called inside a scope with a valid proxy (nullptr marks scope boundaries)
    SkASSERT(!fPendingProxies.empty());
    SkASSERT(proxy);
    fPendingProxies.push_back(proxy);
}

void ScratchResourceManager::deferRelease(sk_sp<SkRefCnt> object) {
    SkASSERT(fScopeDepth > 0);
    SkASSERT(object);
    fDeferredReleases.push_back({fScopeDepth, std::move(object)});
}

void ScratchResourceManager::releaseDeferredForCurrentScope() {
    while (!fDeferredReleases.empty() && fDeferredReleases.back().fScopeDepth == fScopeDepth) {
        fDeferredReleases.pop_back();
    }
}

}  // namespace skgpu::graphite
