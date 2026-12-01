/*
 * Copyright 2023 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "tests/Test.h"

#include "include/gpu/graphite/BackendTexture.h"
#include "include/gpu/graphite/Context.h"
#include "include/gpu/graphite/Recorder.h"
#include "include/gpu/graphite/Recording.h"
#include "src/gpu/graphite/Caps.h"
#include "src/gpu/graphite/ComputePipeline.h"
#include "src/gpu/graphite/ContextPriv.h"
#include "src/gpu/graphite/RecorderPriv.h"
#include "src/gpu/graphite/RecordingPriv.h"
#include "src/gpu/graphite/ResourceProvider.h"
#include "src/gpu/graphite/Sampler.h"
#include "src/gpu/graphite/Texture.h"
#include "src/gpu/graphite/buffer/Buffer.h"
#include "src/gpu/graphite/buffer/BufferManager.h"
#include "src/gpu/graphite/buffer/UploadBufferManager.h"

#include <cstddef>
#include <memory>

namespace skgpu::graphite {
namespace {

static bool is_offset_aligned(size_t offset, size_t alignment) {
    return 0 == (offset & (alignment - 1));
}

// A Buffer whose mapped storage is allocated from the C++ heap (PartitionAlloc when enabled),
// matching software backends like SwiftShader so DanglingPointerDetector can catch stale
// mapped pointers after unmap/destruction.
class HeapBackedBuffer final : public Buffer {
public:
    HeapBackedBuffer(const SharedContext* sharedContext,
                     size_t size,
                     AccessPattern accessPattern,
                     std::string_view label)
            : Buffer(sharedContext, size, Protected::kNo, label) {
        if (accessPattern == AccessPattern::kHostVisible) {
            // Pre-map host-visible buffers at creation, matching async-map backends like Dawn
            // where Buffer::map() asserts the buffer is already mapped.
            this->onMap();
        }
    }

private:
    void onMap() override {
        fStorage = std::make_unique<std::byte[]>(this->size());
        fMapPtr = fStorage.get();
    }
    void onUnmap() override {
        fMapPtr = nullptr;
        fStorage.reset();
    }
    void freeGpuData() override {
        fMapPtr = nullptr;
        fStorage.reset();
    }

    std::unique_ptr<std::byte[]> fStorage;
};

class HeapBufferResourceProvider final : public ResourceProvider {
public:
    HeapBufferResourceProvider(SharedContext* sharedContext, SingleOwner* singleOwner)
            : ResourceProvider(sharedContext,
                               singleOwner,
                               /*recorderID=*/1,
                               /*resourceBudget=*/1 << 20) {}

private:
    sk_sp<Buffer> createBuffer(size_t size,
                               BufferType,
                               AccessPattern accessPattern,
                               std::string_view label) override {
        return sk_sp<Buffer>(new HeapBackedBuffer(fSharedContext, size, accessPattern, label));
    }
    sk_sp<ComputePipeline> createComputePipeline(const ComputePipelineDesc&) override {
        return nullptr;
    }
    sk_sp<Texture> createTexture(SkISize, const TextureInfo&, std::string_view) override {
        return nullptr;
    }
    sk_sp<Sampler> createSampler(const SamplerDesc&) override { return nullptr; }
    sk_sp<Texture> onCreateWrappedTexture(const BackendTexture&, std::string_view) override {
        return nullptr;
    }
    BackendTexture onCreateBackendTexture(SkISize, const TextureInfo&) override { return {}; }
    void onDeleteBackendTexture(const BackendTexture&) override {}
};

}  // namespace

DEF_GRAPHITE_TEST_FOR_RENDERING_CONTEXTS(BufferManagerGpuOnlyBufferTest, reporter, context,
                                         CtsEnforcement::kApiLevel_202404) {
    std::unique_ptr<Recorder> recorder = context->makeRecorder();
    DrawBufferManager* mgr = recorder->priv().drawBufferManager();

    // Allocate a series of GPU-only buffers. These buffers should not be mapped before and after
    // they get transferred to the recording.
    auto ssbo = mgr->getStorage(10);
    auto vertex = mgr->getVertexStorage(10);
    auto index = mgr->getIndexStorage(10);
    auto indirect = mgr->getIndirectStorage(10);

    REPORTER_ASSERT(reporter, !ssbo.fBuffer->isMapped());
    REPORTER_ASSERT(reporter, !vertex.fBuffer->isMapped());
    REPORTER_ASSERT(reporter, !index.fBuffer->isMapped());
    REPORTER_ASSERT(reporter, !indirect.fBuffer->isMapped());

    // Ensure that the buffers' starting alignment matches the required storage buffer alignment.
    size_t requiredAlignment = context->priv().caps()->requiredStorageBufferAlignment();
    REPORTER_ASSERT(reporter, is_offset_aligned(ssbo.fOffset, requiredAlignment));
    REPORTER_ASSERT(reporter, is_offset_aligned(vertex.fOffset, requiredAlignment));
    REPORTER_ASSERT(reporter, is_offset_aligned(index.fOffset, requiredAlignment));
    REPORTER_ASSERT(reporter, is_offset_aligned(indirect.fOffset, requiredAlignment));

    // Transfers the ownership of used buffers to a Recording.
    auto recording = recorder->snap();

    // Ensure that the buffers are still unmapped.
    REPORTER_ASSERT(reporter, !ssbo.fBuffer->isMapped());
    REPORTER_ASSERT(reporter, !vertex.fBuffer->isMapped());
    REPORTER_ASSERT(reporter, !index.fBuffer->isMapped());
    REPORTER_ASSERT(reporter, !indirect.fBuffer->isMapped());

    // Since these buffers never need their contents to be host-visible, no buffer transfer/copy
    // tasks should have been created for them.
    REPORTER_ASSERT(reporter, !recording->priv().hasTasks());

    // Request a mapped ssbo followed by an unmapped one. The two buffers should be distinct.
    auto [ssboWriter, mappedSsbo, _] = mgr->getMappedStorageBuffer(/*count=*/10, /*stride=*/1);
    ssbo = mgr->getStorage(10);
    REPORTER_ASSERT(reporter, !ssbo.fBuffer->isMapped());
    REPORTER_ASSERT(reporter, ssbo.fBuffer != mappedSsbo.fBuffer);
}

DEF_GRAPHITE_TEST_FOR_RENDERING_CONTEXTS(BufferManagerStaleAllocatorTest, reporter, context,
                                         CtsEnforcement::kApiLevel_202404) {
    std::unique_ptr<Recorder> recorder = context->makeRecorder();
    DrawBufferManager* dbm = recorder->priv().drawBufferManager();

    // Keep a reference to the buffer to prevent reuse false positives.
    sk_sp<const Buffer> rawBuffer;
    {
        auto [writer, binding, allocator] = dbm->getMappedIndexBuffer(/*count=*/16);
        REPORTER_ASSERT(reporter, allocator.isValid());
        rawBuffer = sk_ref_sp(binding.fBuffer);
        REPORTER_ASSERT(reporter, rawBuffer != nullptr);

        // Force the buffer allocator to fail to simulate an allocation failure
        dbm->testingOnly_onFailedBuffer();
        REPORTER_ASSERT(reporter, dbm->hasMappingFailed());

        // BufferSubAllocator::reset() is called on allocator destruction
    }

    // Recorder::snap() failure branch clears fMappingFailed and drops the failed Recording.
    auto failedRecording = recorder->snap();
    REPORTER_ASSERT(reporter, !failedRecording);

    // Purge everything in the cache by setting the max budget to 0 and freeing all resources
    size_t originalBudget = recorder->maxBudgetedBytes();
    recorder->setMaxBudgetedBytes(0);
    recorder->freeGpuResources();
    recorder->setMaxBudgetedBytes(originalBudget); // probably unnecessary but safe

    // Get another allocator
    auto [staleWriter, staleBinding, staleAllocator] = dbm->getMappedIndexBuffer(/*count=*/16);
    REPORTER_ASSERT(reporter, staleAllocator.isValid());

    // The buffer should not be the same as rawBuffer
    REPORTER_ASSERT(reporter, staleBinding.fBuffer != rawBuffer.get());

    auto successRecording = recorder->snap();
    REPORTER_ASSERT(reporter, successRecording);
}

DEF_GRAPHITE_TEST_FOR_RENDERING_CONTEXTS(BufferManagerTransferClearsMappedPtrTest, reporter,
                                         context, CtsEnforcement::kNever) {
    SingleOwner singleOwner;
    HeapBufferResourceProvider provider(context->priv().sharedContext(), &singleOwner);
    const Caps* caps = context->priv().caps();
    UploadBufferManager uploadManager(&provider, caps);
    DrawBufferManager dbm(&provider, caps, &uploadManager, DrawBufferManager::Options{});

    {
        auto [writer, binding, allocator] = dbm.getMappedIndexBuffer(/*count=*/16);
        REPORTER_ASSERT(reporter, allocator.isValid());
    }

    auto recording = context->makeRecorder()->snap();
    REPORTER_ASSERT(reporter, recording && dbm.transferToRecording(recording.get()));
    uploadManager.transferToRecording(recording.get());
    recording.reset();
    provider.freeGpuResources();
}

DEF_GRAPHITE_TEST_FOR_RENDERING_CONTEXTS(BufferManagerFailedBufferClearsMappedPtrTest, reporter,
                                         context, CtsEnforcement::kNever) {
    SingleOwner singleOwner;
    HeapBufferResourceProvider provider(context->priv().sharedContext(), &singleOwner);
    const Caps* caps = context->priv().caps();
    UploadBufferManager uploadManager(&provider, caps);
    DrawBufferManager dbm(&provider, caps, &uploadManager, DrawBufferManager::Options{});

    {
        auto [writer, binding, allocator] = dbm.getMappedIndexBuffer(/*count=*/16);
        REPORTER_ASSERT(reporter, allocator.isValid());
    }

    dbm.testingOnly_onFailedBuffer();
    provider.freeGpuResources();
}

DEF_GRAPHITE_TEST_FOR_RENDERING_CONTEXTS(BufferManagerMoveClearsMappedPtrTest, reporter, context,
                                         CtsEnforcement::kNever) {
    SingleOwner singleOwner;
    HeapBufferResourceProvider provider(context->priv().sharedContext(), &singleOwner);
    const Caps* caps = context->priv().caps();
    UploadBufferManager uploadManager(&provider, caps);
    DrawBufferManager dbm(&provider, caps, &uploadManager, DrawBufferManager::Options{});

    BufferSubAllocator movedFrom;
    {
        auto [writer, binding, allocator] = dbm.getMappedIndexBuffer(/*count=*/16);
        movedFrom = std::move(allocator);
        BufferSubAllocator destination = std::move(movedFrom);
        REPORTER_ASSERT(reporter, destination.isValid());
    }

    auto recording = context->makeRecorder()->snap();
    REPORTER_ASSERT(reporter, recording && dbm.transferToRecording(recording.get()));
    uploadManager.transferToRecording(recording.get());
    recording.reset();
    provider.freeGpuResources();
}

}  // namespace skgpu::graphite
