/*
 * Copyright 2025 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "src/core/SkSynchronizedResourceCache.h"

#include "include/private/SkAssert.h"
#include "include/private/SkSemaphore.h"
#include "include/private/SkThreadID.h"
#include "src/core/SkCachedData.h"
#include "src/partition_alloc/raw_ptr_exclusion.h"

#include <optional>

namespace {

struct Waiter {
    SK_DECLARE_INTERNAL_LLIST_INTERFACE(Waiter);

    SkSemaphore fSemaphore;
    SkResourceCache::FindVisitor fVisitor = nullptr;
    // RAW_PTR_EXCLUSION: points to caller-owned stack/context for duration of findOrAdd().
    RAW_PTR_EXCLUSION void* fVisitorContext = nullptr;
    bool fFound = false;
};

}  // namespace

struct SkSynchronizedResourceCache::InFlight {
    SK_DECLARE_INTERNAL_LLIST_INTERFACE(InFlight);

    // RAW_PTR_EXCLUSION: points to leader's Key for duration of findOrAdd().
    RAW_PTR_EXCLUSION const Key* fKey = nullptr;
    SkThreadID fOwner = kIllegalThreadID;
    SkTInternalLList<Waiter> fWaiters;
};

SkSynchronizedResourceCache::SkSynchronizedResourceCache(DiscardableFactory fact)
 : SkResourceCache(fact) {}

SkSynchronizedResourceCache::SkSynchronizedResourceCache(size_t byteLimit)
 : SkResourceCache(byteLimit) {}

SkSynchronizedResourceCache::~SkSynchronizedResourceCache() {
    SkDEBUGCODE(SkAutoMutexExclusive am(fMutex);)
    SkASSERT(fInFlight.isEmpty());
}

size_t SkSynchronizedResourceCache::getTotalBytesUsed() const {
    SkAutoMutexExclusive am(fMutex);
    return SkResourceCache::getTotalBytesUsed();
}

size_t SkSynchronizedResourceCache::getTotalByteLimit() const {
    SkAutoMutexExclusive am(fMutex);
    return SkResourceCache::getTotalByteLimit();
}

size_t SkSynchronizedResourceCache::setTotalByteLimit(size_t newLimit) {
    SkAutoMutexExclusive am(fMutex);
    return SkResourceCache::setTotalByteLimit(newLimit);
}

SkResourceCache::DiscardableFactory SkSynchronizedResourceCache::discardableFactory() const {
    SkAutoMutexExclusive am(fMutex);
    return SkResourceCache::discardableFactory();
}

sk_sp<SkCachedData> SkSynchronizedResourceCache::newCachedData(size_t bytes) {
    SkAutoMutexExclusive am(fMutex);
    return SkResourceCache::newCachedData(bytes);
}

void SkSynchronizedResourceCache::dump() const {
    SkAutoMutexExclusive am(fMutex);
    SkResourceCache::dump();
}

size_t SkSynchronizedResourceCache::setSingleAllocationByteLimit(size_t size) {
    SkAutoMutexExclusive am(fMutex);
    return SkResourceCache::setSingleAllocationByteLimit(size);
}

size_t SkSynchronizedResourceCache::getSingleAllocationByteLimit() const {
    SkAutoMutexExclusive am(fMutex);
    return SkResourceCache::getSingleAllocationByteLimit();
}

size_t SkSynchronizedResourceCache::getEffectiveSingleAllocationByteLimit() const {
    SkAutoMutexExclusive am(fMutex);
    return SkResourceCache::getEffectiveSingleAllocationByteLimit();
}

void SkSynchronizedResourceCache::purgeAll() {
    SkAutoMutexExclusive am(fMutex);
    return SkResourceCache::purgeAll();
}

bool SkSynchronizedResourceCache::find(const Key& key, FindVisitor visitor, void* context) {
    SkAutoMutexExclusive am(fMutex);
    return SkResourceCache::find(key, visitor, context);
}

void SkSynchronizedResourceCache::add(Rec* rec, void* payload) {
    SkAutoMutexExclusive am(fMutex);
    SkResourceCache::add(rec, payload);
}

SkSynchronizedResourceCache::InFlight* SkSynchronizedResourceCache::findInFlight(
        const Key& key) const {
    for (InFlight* entry : fInFlight) {
        if (*entry->fKey == key) {
            return entry;
        }
    }
    return nullptr;
}

bool SkSynchronizedResourceCache::findOrAdd(const Key& key,
                                            FindVisitor visitor,
                                            void* visitorContext,
                                            CreateRec createRec,
                                            void* createContext,
                                            void* payload) {
    InFlight entry;
    bool isRecursiveSameKey = false;
    {
        std::optional<Waiter> waiter;
        {
            SkAutoMutexExclusive am(fMutex);
            if (SkResourceCache::find(key, visitor, visitorContext)) {
                return true;
            }
            const SkThreadID self = SkGetThreadID();
            if (InFlight* existing = this->findInFlight(key)) {
                if (existing->fOwner == self) {
                    // Re-entrant lookup for the same key on the same thread; fall through
                    // without waiting to avoid self-deadlock.
                    isRecursiveSameKey = true;
                } else {
                    Waiter& newWaiter = waiter.emplace();
                    newWaiter.fVisitor = visitor;
                    newWaiter.fVisitorContext = visitorContext;
                    existing->fWaiters.addToHead(&newWaiter);
                }
            } else {
                entry.fKey = &key;
                entry.fOwner = self;
                fInFlight.addToHead(&entry);
            }
        }
        if (waiter.has_value()) {
            waiter->fSemaphore.wait();
            // Synchronize with the leader releasing fMutex after signal() returns so `waiter`
            // (and its SkSemaphore) cannot be destroyed while signal() is still running.
            SkAutoMutexExclusive am(fMutex);
            return waiter->fFound;
        }
    }

    Rec* rec = createRec(createContext);
    {
        SkAutoMutexExclusive am(fMutex);
        if (!isRecursiveSameKey) {
            fInFlight.remove(&entry);
        }
        if (rec) {
            // Run visitors before add(): add() calls purgeAsNeeded(), which can immediately delete
            // `rec` if it exceeds the cache budget (and once fMutex is released, another thread
            // could evict `rec` before waiters wake up).
            SkAssertResult(visitor(*rec, visitorContext));
            if (!isRecursiveSameKey) {
                for (Waiter* w : entry.fWaiters) {
                    SkAssertResult(w->fVisitor(*rec, w->fVisitorContext));
                    w->fFound = true;
                }
            }
            SkResourceCache::add(rec, payload);
        }
        if (!isRecursiveSameKey) {
            while (Waiter* w = entry.fWaiters.head()) {
                entry.fWaiters.remove(w);
                w->fSemaphore.signal();
            }
        }
    }
    return rec != nullptr;
}

void SkSynchronizedResourceCache::visitAll(Visitor visitor, void* context) {
    SkAutoMutexExclusive am(fMutex);
    SkResourceCache::visitAll(visitor, context);
}
