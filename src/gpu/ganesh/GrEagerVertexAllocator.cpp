/*
 * Copyright 2021 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "src/gpu/ganesh/GrEagerVertexAllocator.h"

#include "include/private/SkMalloc.h"
#include "src/gpu/ganesh/GrBuffer.h"
#include "src/gpu/ganesh/GrMeshDrawTarget.h"

#include <utility>

//-------------------------------------------------------------------------------------------------
void* GrEagerDynamicVertexAllocator::lock(size_t stride, int eagerCount) {
    SkASSERT(!fLockCount);
    SkASSERT(eagerCount);
    if (void* data = fTarget->makeVertexSpace(stride, eagerCount, fVertexBuffer, fBaseVertex)) {
        fLockStride = stride;
        fLockCount = eagerCount;
        return data;
    }
    fVertexBuffer->reset();
    *fBaseVertex = 0;
    return nullptr;
}

void GrEagerDynamicVertexAllocator::unlock(int actualCount) {
    SkASSERT(fLockCount);
    SkASSERT(actualCount <= fLockCount);
    fTarget->putBackVertices(fLockCount - actualCount, fLockStride);
    if (!actualCount) {
        fVertexBuffer->reset();
        *fBaseVertex = 0;
    }
    fLockCount = 0;
}

//-------------------------------------------------------------------------------------------------
void* GrCpuVertexAllocator::lock(size_t stride, int eagerCount) {
    SkASSERT(!fLockStride && !fLockCount && !fVertices && !fVertexData);
    SkASSERT(stride && eagerCount > 0);

    fVertices.reset(sk_malloc_throw(stride, eagerCount));
    fLockStride = stride;
    fLockCount = eagerCount;

    return fVertices.get();
}

void GrCpuVertexAllocator::unlock(int actualCount) {
    SkASSERT(fLockStride && fLockCount && fVertices && !fVertexData);
    SkASSERT(actualCount <= fLockCount);

    if (actualCount > 0) {
        if (actualCount < fLockCount) {
            fVertices.reset(sk_realloc_throw(fVertices.release(), actualCount * fLockStride));
        }
        fVertexData =
                GrThreadSafeCache::MakeVertexData(fVertices.release(), actualCount, fLockStride);
    } else {
        fVertices.reset();
    }

    fLockStride = 0;
    fLockCount = 0;
}

sk_sp<GrThreadSafeCache::VertexData> GrCpuVertexAllocator::detachVertexData() {
    SkASSERT(!fLockStride && !fVertices && fVertexData);

    return std::move(fVertexData);
}
