/*
 * Copyright 2023 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "tests/Test.h"

#include "include/core/SkSpan.h"
#include "include/core/SkString.h"
#include "include/gpu/graphite/BackendTexture.h"
#include "include/gpu/graphite/Context.h"
#include "include/gpu/graphite/Recorder.h"
#include "include/gpu/graphite/Recording.h"
#include "include/gpu/graphite/TextureInfo.h"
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

#include <array>
#include <cstddef>
#include <cstring>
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

    SkSpan<const std::byte> storageBytes() const {
        return fStorage ? SkSpan<const std::byte>(fStorage.get(), this->size())
                        : SkSpan<const std::byte>();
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

class TestAlignmentCaps final : public Caps {
public:
    TestAlignmentCaps(size_t uniformAlign, size_t storageAlign) {
        fRequiredUniformBufferAlignment = uniformAlign;
        fRequiredStorageBufferAlignment = storageAlign;
        fRequiredTransferBufferAlignment = 4;
        fDrawBufferCanBeMapped = true;
    }

    UniqueKey makeGraphicsPipelineKey(const GraphicsPipelineDesc&,
                                      const RenderPassDesc&) const override {
        return {};
    }
    UniqueKey makeComputePipelineKey(const ComputePipelineDesc&) const override { return {}; }
    void buildKeyForTexture(SkISize,
                            const TextureInfo&,
                            ResourceType,
                            GraphiteResourceKey*) const override {}
    TextureInfo onGetDefaultTextureInfo(SkEnumBitMask<TextureUsage>,
                                        TextureFormat,
                                        SampleCount,
                                        Mipmapped,
                                        Protected,
                                        Discardable) const override {
        return {};
    }
    std::pair<SkEnumBitMask<TextureUsage>, Tiling> getTextureUsage(
            const TextureInfo&) const override {
        return {{}, Tiling::kOptimal};
    }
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

DEF_GRAPHITE_TEST_FOR_RENDERING_CONTEXTS(BufferManagerUniformAlignmentPackingTest,
                                         reporter,
                                         context,
                                         CtsEnforcement::kNever) {
    // Verify BufferAligner::LcmAlignment fast paths and general LCM behavior.
    REPORTER_ASSERT(reporter, BufferAligner::LcmAlignment(256, 16) == 256);
    REPORTER_ASSERT(reporter, BufferAligner::LcmAlignment(64, 32) == 64);
    REPORTER_ASSERT(reporter, BufferAligner::LcmAlignment(48, 16) == 48);
    REPORTER_ASSERT(reporter, BufferAligner::LcmAlignment(64, 1) == 64);
    REPORTER_ASSERT(reporter, BufferAligner::LcmAlignment(1, 48) == 48);
    REPORTER_ASSERT(reporter, BufferAligner::LcmAlignment(256, 144) == 2304);
    REPORTER_ASSERT(reporter, BufferAligner::LcmAlignment(64, 144) == 576);

    struct PackingCase {
        size_t fUniformAlign;
        size_t fUboSize;
        size_t fHeadroom;
        uint32_t fExpectedStep;
        int fExpectedCountIn2KB;
    };
    const std::array<PackingCase, 3> kCases = {{
            // 144 B UBO with 256 B headroom on 256 B alignment:
            // LCM(256, 144) = 2304 would overflow a 2 KiB buffer after 1 UBO; aligning only to
            // fMinAlignment packs 8 UBOs at 0, 256, ..., 1792 (1792 + 256 == 2048).
            {/*fUniformAlign=*/256,
             /*fUboSize=*/144,
             /*fHeadroom=*/256,
             /*fExpectedStep=*/256,
             /*fExpectedCountIn2KB=*/8},
            // Same 144 B UBO on 64 B alignment:
            // Step is AlignTo(144, 64) = 192 B (vs LCM(64, 144) = 576 B), packing 10 UBOs at
            // 0, 192, ..., 1728 (1728 + 256 == 1984 <= 2048; 1920 + 256 > 2048).
            {/*fUniformAlign=*/64,
             /*fUboSize=*/144,
             /*fHeadroom=*/256,
             /*fExpectedStep=*/192,
             /*fExpectedCountIn2KB=*/10},
            // Headroom-only rejection case on 64 B alignment:
            // 5 UBOs fit at 0, 320, 640, 960, 1280 (fOffset = 1552). A 6th at 1600 would fit
            // fUboSize (1600 + 272 == 1872 <= 2048) but must fail headroom (1600 + 512 > 2048).
            {/*fUniformAlign=*/64,
             /*fUboSize=*/272,
             /*fHeadroom=*/512,
             /*fExpectedStep=*/320,
             /*fExpectedCountIn2KB=*/5},
    }};

    for (const PackingCase& c : kCases) {
        skiatest::ReporterContext ctx(
                reporter, SkStringPrintf("align=%zu size=%zu", c.fUniformAlign, c.fUboSize));
        SingleOwner singleOwner;
        HeapBufferResourceProvider provider(context->priv().sharedContext(), &singleOwner);
        TestAlignmentCaps caps(c.fUniformAlign, /*storageAlign=*/64);
        UploadBufferManager uploadManager(&provider, &caps);
        DrawBufferManager::Options opts;
        opts.fStorageBufferMinSize = 2048;
        DrawBufferManager dbm(&provider, &caps, &uploadManager, opts);

        const Buffer* firstBuffer = nullptr;
        {
            auto [writer, binding, allocator] = dbm.getMappedUniformBuffer(c.fUboSize, c.fHeadroom);
            REPORTER_ASSERT(reporter, allocator.isValid());
            REPORTER_ASSERT(reporter, writer);
            REPORTER_ASSERT(reporter, binding.fBuffer != nullptr);
            REPORTER_ASSERT(reporter, binding.fBuffer->size() == 2048);
            REPORTER_ASSERT(reporter, binding.fOffset == 0);
            REPORTER_ASSERT(reporter, binding.fSize == c.fUboSize);

            firstBuffer = binding.fBuffer;
            std::array<std::byte, 512> payload;
            REPORTER_ASSERT(reporter, c.fUboSize <= payload.size());
            for (int i = 0; i < c.fExpectedCountIn2KB; ++i) {
                if (i > 0) {
                    std::tie(writer, binding) =
                            allocator.getMappedSubrangeWithHeadroom(c.fUboSize, c.fHeadroom);
                }
                REPORTER_ASSERT(reporter, writer);
                REPORTER_ASSERT(reporter, binding.fBuffer == firstBuffer);
                REPORTER_ASSERT(reporter,
                                binding.fOffset == static_cast<uint32_t>(i) * c.fExpectedStep);
                REPORTER_ASSERT(reporter, is_offset_aligned(binding.fOffset, c.fUniformAlign));
                REPORTER_ASSERT(reporter, binding.fOffset + c.fHeadroom <= firstBuffer->size());
                payload.fill(static_cast<std::byte>(0x10 + i));
                writer.write(payload.data(), c.fUboSize);
            }

            // Next subrange should not fit within the 2 KiB buffer (respecting headroom).
            auto [overflowWriter, overflowBinding] =
                    allocator.getMappedSubrangeWithHeadroom(c.fUboSize, c.fHeadroom);
            REPORTER_ASSERT(reporter, !overflowWriter);
            REPORTER_ASSERT(reporter, !overflowBinding);

            // Verify every written UBO remained intact without overlapping neighboring writes.
            const auto* heapBuf = static_cast<const HeapBackedBuffer*>(firstBuffer);
            for (int i = 0; i < c.fExpectedCountIn2KB; ++i) {
                payload.fill(static_cast<std::byte>(0x10 + i));
                const uint32_t offset = static_cast<uint32_t>(i) * c.fExpectedStep;
                SkSpan<const std::byte> stored =
                        heapBuf->storageBytes().subspan(offset, c.fUboSize);
                REPORTER_ASSERT(reporter,
                                std::memcmp(stored.data(), payload.data(), c.fUboSize) == 0);
            }
        }

        // Verify fAvailableBuffer reuse respects both fMinAlignment (not LCM) and headroom:
        // for the 272 B / 512 B case, firstBuffer was stashed with 448 B aligned space left
        // (enough for size=272 but not headroom=512), so the next request must allocate a new one.
        {
            const Buffer* reusedBuffer = nullptr;
            {
                auto [writer, binding, allocator] =
                        dbm.getMappedUniformBuffer(c.fUboSize, c.fHeadroom);
                REPORTER_ASSERT(reporter, writer && binding.fBuffer);
                REPORTER_ASSERT(reporter, binding.fBuffer != firstBuffer);
                REPORTER_ASSERT(reporter, binding.fOffset == 0);
                reusedBuffer = binding.fBuffer;
                // allocator resets here and stashes the remaining space in fAvailableBuffer.
            }
            auto [writer2, binding2, allocator2] =
                    dbm.getMappedUniformBuffer(c.fUboSize, c.fHeadroom);
            REPORTER_ASSERT(reporter, writer2 && allocator2.isValid());
            REPORTER_ASSERT(reporter, binding2.fBuffer == reusedBuffer);
            REPORTER_ASSERT(reporter, binding2.fOffset == c.fExpectedStep);
            REPORTER_ASSERT(reporter, is_offset_aligned(binding2.fOffset, c.fUniformAlign));
            REPORTER_ASSERT(reporter, binding2.fOffset + c.fHeadroom <= binding2.fBuffer->size());
        }

        // Verify strided SSBOs still preserve offset % stride == 0 (and storage alignment).
        {
            constexpr size_t kStride = 144;
            auto [w1, b1, ssboAlloc] = dbm.getMappedStorageBuffer(/*count=*/1, kStride);
            REPORTER_ASSERT(reporter, w1 && b1.fBuffer);
            REPORTER_ASSERT(reporter, b1.fOffset == 0);
            ssboAlloc.resetForNewBinding();
            auto [w2, b2] = ssboAlloc.getMappedSubrange(/*count=*/1, kStride);
            REPORTER_ASSERT(reporter, w2 && b2.fBuffer == b1.fBuffer);
            REPORTER_ASSERT(reporter, b2.fOffset % kStride == 0);
            REPORTER_ASSERT(reporter, is_offset_aligned(b2.fOffset, 64));
            REPORTER_ASSERT(reporter, b2.fOffset == 576);  // LCM(64, 144)
        }

        auto recording = context->makeRecorder()->snap();
        REPORTER_ASSERT(reporter, recording && dbm.transferToRecording(recording.get()));
        uploadManager.transferToRecording(recording.get());
        recording.reset();
        provider.freeGpuResources();
    }

    // Verify mixed UBO sizes, overlapping read-only headroom tails, and headroom == 0.
    {
        SingleOwner singleOwner;
        HeapBufferResourceProvider provider(context->priv().sharedContext(), &singleOwner);
        TestAlignmentCaps caps(/*uniformAlign=*/64, /*storageAlign=*/64);
        UploadBufferManager uploadManager(&provider, &caps);
        DrawBufferManager::Options opts;
        opts.fStorageBufferMinSize = 2048;
        DrawBufferManager dbm(&provider, &caps, &uploadManager, opts);

        {
            auto [w0, b0, alloc] = dbm.getMappedUniformBuffer(/*size=*/144, /*headroom=*/256);
            REPORTER_ASSERT(reporter, w0 && b0.fBuffer && b0.fOffset == 0 && b0.fSize == 144);
            std::array<std::byte, 144> p0;
            p0.fill(std::byte{0xAA});
            w0.write(p0.data(), p0.size());

            // Starts at 192 (inside b0's unread 256 B headroom tail, disjoint from [0, 144)).
            auto [w1, b1] = alloc.getMappedSubrangeWithHeadroom(/*size=*/48, /*headroom=*/64);
            REPORTER_ASSERT(reporter,
                            w1 && b1.fBuffer == b0.fBuffer && b1.fOffset == 192 && b1.fSize == 48);
            std::array<std::byte, 48> p1;
            p1.fill(std::byte{0xBB});
            w1.write(p1.data(), p1.size());

            // headroom == 0 (compute UBO pattern from DispatchGroup).
            auto [w2, b2] = alloc.getMappedSubrangeWithHeadroom(/*size=*/16, /*headroom=*/0);
            REPORTER_ASSERT(reporter,
                            w2 && b2.fBuffer == b0.fBuffer && b2.fOffset == 256 && b2.fSize == 16);
            std::array<std::byte, 16> p2;
            p2.fill(std::byte{0xCC});
            w2.write(p2.data(), p2.size());

            const auto* heapBuf = static_cast<const HeapBackedBuffer*>(b0.fBuffer);
            REPORTER_ASSERT(reporter,
                            std::memcmp(heapBuf->storageBytes().subspan(0, 144).data(),
                                        p0.data(),
                                        p0.size()) == 0);
            REPORTER_ASSERT(reporter,
                            std::memcmp(heapBuf->storageBytes().subspan(192, 48).data(),
                                        p1.data(),
                                        p1.size()) == 0);
            REPORTER_ASSERT(reporter,
                            std::memcmp(heapBuf->storageBytes().subspan(256, 16).data(),
                                        p2.data(),
                                        p2.size()) == 0);
        }

        auto recording = context->makeRecorder()->snap();
        REPORTER_ASSERT(reporter, recording && dbm.transferToRecording(recording.get()));
        uploadManager.transferToRecording(recording.get());
        recording.reset();
        provider.freeGpuResources();
    }
}

}  // namespace skgpu::graphite
