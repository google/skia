/*
 * Copyright 2026 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/private/SkPixelStorage.h"

#include "include/private/SkAssert.h"

#include <atomic>

uint64_t SkPixelStorage::NextId() {
    // At 120 fps with 1,000 IDs/frame, 32-bit IDs (2^32) wrap in ~10 hours (~9,942 hours at
    // 1 ID/frame), whereas 64-bit IDs (2^64) take ~4.9 million years (~4.9 billion years at
    // 1 ID/frame).
    static std::atomic<uint64_t> gNextID{1};
    uint64_t id = gNextID.fetch_add(1, std::memory_order_relaxed);
    SkASSERTF_RELEASE(id != 0, "SkPixelStorage::NextId() wrapped (64-bit ID space exhausted)");
    return id;
}

SkPixelStorage::SkPixelStorage(Type type) : fType(type), fID(NextId()) {}
