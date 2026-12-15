/*
 * Copyright 2024 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#ifndef skgpu_graphite_ScratchResourceManager_DEFINED
#define skgpu_graphite_ScratchResourceManager_DEFINED

#include "include/core/SkRefCnt.h"
#include "include/core/SkSize.h"
#include "include/private/SkTArray.h"
#include "src/core/SkTHash.h"
#include "src/partition_alloc/raw_ptr.h"

#include <string_view>

namespace skgpu::graphite {

class Resource;
class ResourceProvider;
class Texture;
class TextureInfo;
class TextureProxy;

// NOTE: This is temporary while atlas management requires flushing an entire Recorder. That
// can break a scratch Device into multiple DrawTasks and the proxy read count needs to count
// all reads regardless of which DrawTask is referenced. Once scratch devices only produce a
// single DrawTask, DrawTask can hold the pending read count directly.
class ProxyReadCountMap {
public:
    ProxyReadCountMap() = default;

    void increment(const TextureProxy* proxy) {
        Entry& entry = fCounts[proxy];
        entry.fReadCount++;
        entry.fHasUnreadWrite = false;
    }

    bool decrement(const TextureProxy* proxy) {
        Entry* entry = fCounts.find(proxy);
        SkASSERT(entry);
        SkASSERT(entry->fReadCount > 0);
        entry->fReadCount--;
        return entry->fReadCount == 0;
    }

    int get(const TextureProxy* proxy) const {
        const Entry* entry = fCounts.find(proxy);
        return entry ? entry->fReadCount : 0;
    }

    // Marks proxy as having a snapped DrawTask write with no subsequent tracked read yet
    void recordWrite(const TextureProxy* proxy) { fCounts[proxy].fHasUnreadWrite = true; }

    // Marks an already-tracked proxy ineligible for scratch instantiation when its contents must
    // outlive intra-Recording tracked reads (open Device across snap() or untracked root copy)
    void disallowScratch(const TextureProxy* proxy) {
        // Only update existing entries: increment() and recordWrite() only insert proxies whose
        // lifetime is anchored until snap() by a DrawTask in fRootTaskList, avoiding dangling keys
        // when unused unique() scratch Devices are cleaned up mid-Recording
        if (Entry* entry = fCounts.find(proxy)) {
            entry->fDisallowed = true;
        }
    }

    // Returns true iff proxy has pending tracked reads, no trailing unread write, and has not
    // been disallowed from scratch reuse
    bool canInstantiateAsScratch(const TextureProxy* proxy) const {
        const Entry* entry = fCounts.find(proxy);
        return entry && entry->fReadCount > 0 && !entry->fHasUnreadWrite && !entry->fDisallowed;
    }

    SkDEBUGCODE(bool hasPendingReads() const;)

private:
    // A scratch texture may be reused once its read count drops to zero only if every use in this
    // Recording is a tracked read and the last one releases it; each field records how that fails
    struct Entry {
        // Tracked reads not yet completed; notifyResourcesConsumed returns the texture at zero
        int fReadCount = 0;
        // A flushed write has no tracked read after it; releasing at zero would let that write land
        // in a texture already handed to another layer. Cleared by the next increment()
        bool fHasUnreadWrite = false;
        // Used outside tracked reads (Device still open at snap() or copied on the root task list),
        // so fReadCount does not bound its lifetime. Never cleared within a Recording
        bool fDisallowed = false;
    };

    skia_private::THashMap<const TextureProxy*, Entry> fCounts;
};

/**
 * ScratchResourceManager helps coordinate the reuse of resources *within* a Recording that would
 * not otherwise be returned from the ResourceProvider/Cache because the Recorder is holds usage
 * refs on the resources and they are typically not Shareable.
 *
 * A ScratchResourceManager maintains a pool of resources that have been handed out for some use
 * case and then been explicitly returned by the original holder. It is up to the callers to
 * return resources in an optimal manner (for best reuse) and not use them after they've been
 * returned for a later task's use. To help callers manage when they can return resources,
 * the manager maintains a stack that corresponds with the depth-first traversal of the tasks
 * during prepareResources() and provides hooks to register pending texture proxy uses that are
 * completed when tasks read or sample resources.
 *
 * Once all uninstantiated resources are assigned and prepareResources() succeeds, the
 * ScratchResourceManager can be discarded. The reuse within a Recording's task graph is fixed at
 * that point and remains valid even if the recording is replayed.
 */
class ScratchResourceManager {
public:
    ScratchResourceManager(ResourceProvider* resourceProvider,
                           std::unique_ptr<ProxyReadCountMap>);
    ~ScratchResourceManager();

    // Get a scratch texture with the given size and texture info. The returned texture will
    // not be reusable until the caller invokes `returnResource()`. At that point, subsequent
    // compatible calls to getScratchTexture() may return the texture. If there is no compatible
    // available texture to be reused, the ResourceProvider will be used to find or create one.
    //
    // It is the caller's responsibility to determine when it's acceptable to return a resource.
    // That said, it's not mandatory that the scratch resources be returned. In that case, they just
    // stop being available for reuse for later tasks in a Recording.
    sk_sp<Texture> getScratchTexture(SkISize, const TextureInfo&, std::string_view label);

    // TODO: Eventually update BufferSubAllocator and DrawBufferManager to leverage the
    // BufferSubAllocator. There are a few open issues to address first:
    //  - BufferSubAllocator uses RAII to return the resource; ScratchResourceManager could adopt
    //    this for buffers but that may only make sense if textures could also operate that way.
    //    Alternatively, BufferSubAllocator remains an RAII abstraction on top of
    //    ScratchResourceManager.
    //  - ScratchResourceManager is currently only available in snap(), but DrawBufferManager needs
    //    to be available at all times because a DrawPass could be created whenever. b/335644795
    //    considers moving all DrawPass creation into snap() so that would avoid this issue.
    //    Alternatively, ScratchResourceManager could have the same lifetime as the buffer manager.

    // Mark the resource as available for reuse. Must have been previously returned by this manager.
    // If the caller does not ensure that all of its uses of the resource are prepared before
    // tasks that are processed after this call, then undefined results can occur.
    void returnTexture(sk_sp<Texture>);

    // Graphite accumulates tasks into a graph (implicit dependencies defined by the order they are
    // added to the root task list, or explicitly when appending child tasks). The depth-first
    // traversal of this graph helps impose constraints on the read/write windows of resources. To
    // help Tasks with this tracking, ScratchResourceManager maintains a stack of lists of "pending
    // uses".
    //
    // Each recursion in the depth-first traversal of the task graph pushes the stack. Going up
    // pops the stack. A "pending use" allows a task that modifies a texture proxy to register that
    // proxy so its pending read count is decremented when a consuming task reads it (e.g. a
    // RenderPassTask or CopyTask that samples a scratch texture), returning its scratch texture
    // to the pool once the count hits zero without coupling producer and consumer tasks directly.
    //
    // When a task calls notifyResourcesConsumed(), all pending proxies in the current scope have
    // their pending read counts decremented and are removed from the list. This means that tasks
    // must be externally organized such that only the tasks that prepare the scratch resources for
    // that consuming task are at the same depth. Intermingling writes to multiple scratch textures
    // before they are sampled by separate renderpasses would mean that all the scratch textures
    // could be returned for reuse at the first renderpass. Instead, a TaskList can be used to
    // group the scratch writes with the renderpass that samples it to introduce a scope in the
    // stack. Alternatively, if the caller constructs a single list directly to avoid this issue,
    // the extra stack manipulation can be avoided.

    // Push a new scope onto the stack, preventing previously added pending proxies from being
    // consumed when a task consumes resources.
    void pushScope();

    // Pop the current scope off the stack. This does not decrement read counts for any pending
    // proxies that were not consumed by a task within the ending scope. This can happen if an
    // offscreen layer is flushed in a Recording snap() before it's actually been drawn to its
    // target. That final draw can then happen in a subsequent Recording even. By not consuming
    // the pending entry, it will not return the scratch resource, correctly keeping it in use
    // across multiple Recordings.
    // TODO: Eventually, the above scenario should not happen, but that requires atlasing to not
    // force a flush of every Device. Once that is the case, popScope() can ideally assert that
    // there are no more pending proxies remaining (otherwise it means the tasks were linked
    // incorrectly).
    void popScope();

    // Invoked by tasks that sample from or read from resources. All pending proxies marked in the
    // current scope will have their pending read counts decremented, returning any scratch
    // textures whose count reaches zero.
    void notifyResourcesConsumed();

    // Register a proxy whose pending read count will be decremented on the next call to
    // notifyResourcesConsumed() within the current scope. Registering the same proxy multiple
    // times will decrement its read count multiple times.
    //
    // ScratchResourceManager does not take ownership of `proxy`; callers (e.g.
    // TaskList::prepareResources()) must keep the proxy alive (such as via deferRelease()) until
    // it is consumed or its scope is popped.
    void markResourceInUse(const TextureProxy* proxy);

    // Returns the current size of the pending proxy stack (including scope sentinels) so callers
    // can tell whether a task registered any pending proxy in the current scope.
    int pendingProxyCount() const { return fPendingProxies.size(); }

    // Retain ownership of `object` (e.g. a discarded Task owning a tracked TextureProxy) until
    // the current scope's pending proxies are consumed by notifyResourcesConsumed() or discarded
    // by popScope().
    void deferRelease(sk_sp<SkRefCnt> object);

    // Temporary access to the proxy read counts stored in the ScratchResourceManager
    int pendingReadCount(const TextureProxy* proxy) const {
        return fProxyReadCounts->get(proxy);
    }

    // Returns true if proxy has pending reads in this Recording, has no trailing unread writes,
    // and does not outlive this Recording on a tracked Device or untracked copy
    bool canInstantiateAsScratch(const TextureProxy* proxy) const {
        return fProxyReadCounts->canInstantiateAsScratch(proxy);
    }

private:
    void releaseDeferredForCurrentScope();

    raw_ptr<ResourceProvider> fResourceProvider;

    // ScratchResourceManager holds a pointer to each un-returned scratch resource that it's
    // fetched from the ResourceProvider that should be considered unavailable when making
    // additional resource requests from the cache with compatible keys. They are bare pointers
    // because the resources are kept alive by the proxies and tasks that queried the
    // ScratchResourceManager.
    // NOTE: This is the same type as ResourceCache::ScratchResourceSet but cannot be forward
    // declared because it's both a template and an inner type.
    skia_private::THashSet<const Resource*> fUnavailable;

    // Objects (e.g. discarded DrawTasks) whose destruction is deferred until the current scope's
    // raw TextureProxy pointers are consumed or popped. Stored by scope depth so pushScope() does
    // not allocate when no tasks discard. Declared before fPendingProxies so fPendingProxies is
    // destroyed first on teardown.
    struct DeferredRelease {
        int fScopeDepth;
        sk_sp<SkRefCnt> fObject;
    };
    skia_private::TArray<DeferredRelease> fDeferredReleases;
    int fScopeDepth = 0;

    // This single list is organized into a stack of sublists by using null pointers to mark the
    // start of a new scope.
    skia_private::TArray<const TextureProxy*> fPendingProxies;

    std::unique_ptr<ProxyReadCountMap> fProxyReadCounts;
};

} // namespace skgpu::graphite

#endif // skgpu_graphite_ResourceReuseManager_DEFINED
