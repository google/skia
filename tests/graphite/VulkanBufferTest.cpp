/*
 * Copyright 2026 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkRefCnt.h"
#include "include/core/SkString.h"
#include "include/gpu/graphite/Context.h"
#include "include/gpu/graphite/ContextOptions.h"
#include "include/gpu/graphite/vk/VulkanGraphiteContext.h"
#include "include/gpu/vk/VulkanBackendContext.h"
#include "include/gpu/vk/VulkanMemoryAllocator.h"
#include "include/gpu/vk/VulkanTypes.h"
#include "include/private/gpu/vk/SkiaVulkan.h"
#include "src/gpu/graphite/ContextPriv.h"
#include "src/gpu/graphite/ResourceTypes.h"
#include "src/gpu/graphite/buffer/Buffer.h"
#include "src/gpu/graphite/vk/VulkanBuffer.h"
#include "src/gpu/graphite/vk/VulkanCaps.h"
#include "src/gpu/graphite/vk/VulkanSharedContext.h"
#include "tests/CtsEnforcement.h"
#include "tests/Test.h"
#include "tools/gpu/ContextType.h"
#include "tools/graphite/GraphiteTestContext.h"
#include "tools/graphite/vk/GraphiteVulkanTestContext.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <utility>

using namespace skgpu::graphite;

namespace {

class CountingMemoryAllocator final : public skgpu::VulkanMemoryAllocator {
public:
    explicit CountingMemoryAllocator(sk_sp<skgpu::VulkanMemoryAllocator> wrapped)
            : fWrapped(std::move(wrapped)) {}

    struct Counters {
        int fMapCalls = 0;
        int fMapSuccesses = 0;
        int fUnmapCalls = 0;
        int fFlushCalls = 0;
        int fInvalidateCalls = 0;
        int fPersistentFlagAllocCalls = 0;
    };

    Counters snapshot() const {
        return {fMapCalls.load(std::memory_order_relaxed),
                fMapSuccesses.load(std::memory_order_relaxed),
                fUnmapCalls.load(std::memory_order_relaxed),
                fFlushCalls.load(std::memory_order_relaxed),
                fInvalidateCalls.load(std::memory_order_relaxed),
                fPersistentFlagAllocCalls.load(std::memory_order_relaxed)};
    }

    void setForceNoncoherent(bool force) {
        fForceNoncoherent.store(force, std::memory_order_relaxed);
    }
    void setFailNextMap(VkResult result) { fFailNextMap.store(result, std::memory_order_relaxed); }

    VkResult allocateImageMemory(VkImage image,
                                 uint32_t allocationPropertyFlags,
                                 skgpu::VulkanBackendMemory* memory) override {
        return fWrapped->allocateImageMemory(image, allocationPropertyFlags, memory);
    }

    VkResult allocateBufferMemory(VkBuffer buffer,
                                  BufferUsage usage,
                                  uint32_t allocationPropertyFlags,
                                  skgpu::VulkanBackendMemory* memory) override {
        if (allocationPropertyFlags & kPersistentlyMapped_AllocationPropertyFlag) {
            fPersistentFlagAllocCalls.fetch_add(1, std::memory_order_relaxed);
        }
        return fWrapped->allocateBufferMemory(buffer, usage, allocationPropertyFlags, memory);
    }

    void getAllocInfo(const skgpu::VulkanBackendMemory& memory,
                      skgpu::VulkanAlloc* alloc) const override {
        fWrapped->getAllocInfo(memory, alloc);
        if (fForceNoncoherent.load(std::memory_order_relaxed) &&
            (alloc->fFlags & skgpu::VulkanAlloc::kMappable_Flag)) {
            alloc->fFlags |= skgpu::VulkanAlloc::kNoncoherent_Flag;
        }
    }

    VkResult mapMemory(const skgpu::VulkanBackendMemory& memory, void** data) override {
        fMapCalls.fetch_add(1, std::memory_order_relaxed);
        if (VkResult fail = fFailNextMap.exchange(VK_SUCCESS, std::memory_order_relaxed);
            fail != VK_SUCCESS) {
            *data = nullptr;
            return fail;
        }
        VkResult result = fWrapped->mapMemory(memory, data);
        if (result == VK_SUCCESS) {
            fMapSuccesses.fetch_add(1, std::memory_order_relaxed);
        }
        return result;
    }

    void unmapMemory(const skgpu::VulkanBackendMemory& memory) override {
        fUnmapCalls.fetch_add(1, std::memory_order_relaxed);
        fWrapped->unmapMemory(memory);
    }

    VkResult flushMemory(const skgpu::VulkanBackendMemory& memory,
                         VkDeviceSize offset,
                         VkDeviceSize size) override {
        fFlushCalls.fetch_add(1, std::memory_order_relaxed);
        return fWrapped->flushMemory(memory, offset, size);
    }

    VkResult invalidateMemory(const skgpu::VulkanBackendMemory& memory,
                              VkDeviceSize offset,
                              VkDeviceSize size) override {
        fInvalidateCalls.fetch_add(1, std::memory_order_relaxed);
        return fWrapped->invalidateMemory(memory, offset, size);
    }

    void freeMemory(const skgpu::VulkanBackendMemory& memory) override {
        fWrapped->freeMemory(memory);
    }

    std::pair<uint64_t, uint64_t> totalAllocatedAndUsedMemory() const override {
        return fWrapped->totalAllocatedAndUsedMemory();
    }

private:
    sk_sp<skgpu::VulkanMemoryAllocator> fWrapped;
    std::atomic<int> fMapCalls{0};
    std::atomic<int> fMapSuccesses{0};
    std::atomic<int> fUnmapCalls{0};
    std::atomic<int> fFlushCalls{0};
    std::atomic<int> fInvalidateCalls{0};
    std::atomic<int> fPersistentFlagAllocCalls{0};
    std::atomic<bool> fForceNoncoherent{false};
    std::atomic<VkResult> fFailNextMap{VK_SUCCESS};
};

}  // namespace

DEF_GRAPHITE_TEST_FOR_CONTEXTS(VulkanBufferPersistentMapTest,
                               skiatest::IsVulkanContextType,
                               reporter,
                               /*context*/,
                               testContext,
                               CtsEnforcement::kNever) {
    auto* vkTestContext = static_cast<skiatest::graphite::VulkanTestContext*>(testContext);
    skgpu::VulkanBackendContext backendContext = vkTestContext->getBackendContext();
    auto allocator = sk_make_sp<CountingMemoryAllocator>(backendContext.fMemoryAllocator);
    backendContext.fMemoryAllocator = allocator;

    {
        std::unique_ptr<Context> testCtx =
                ContextFactory::MakeVulkan(backendContext, ContextOptions{});
        REPORTER_ASSERT(reporter, testCtx);
        if (!testCtx) {
            return;
        }
        auto* sharedContext =
                static_cast<const VulkanSharedContext*>(testCtx->priv().sharedContext());
        const bool persistCpuToGpu =
                sharedContext->vulkanCaps().shouldPersistentlyMapCpuToGpuBuffers();

        auto checkCycles =
                [&](const char* label, BufferType type, int cycles, bool expectPersistent) {
                    skiatest::ReporterContext subtest(reporter, SkString(label));
                    const auto before = allocator->snapshot();
                    {
                        sk_sp<Buffer> buffer = VulkanBuffer::Make(
                                sharedContext, 4096, type, AccessPattern::kHostVisible, label);
                        REPORTER_ASSERT(reporter, buffer);
                        if (!buffer) {
                            return;
                        }
                        void* firstPtr = nullptr;
                        for (int i = 0; i < cycles; ++i) {
                            REPORTER_ASSERT(reporter, !buffer->isMapped());
                            void* ptr = buffer->map();
                            REPORTER_ASSERT(reporter, ptr != nullptr);
                            if (!ptr) {
                                break;
                            }
                            REPORTER_ASSERT(reporter, buffer->isMapped());
                            if (i == 0) {
                                firstPtr = ptr;
                            } else if (expectPersistent) {
                                REPORTER_ASSERT(reporter, ptr == firstPtr);
                            }
                            buffer->unmap();
                            REPORTER_ASSERT(reporter, !buffer->isMapped());
                        }
                        const auto alive = allocator->snapshot();
                        REPORTER_ASSERT(reporter,
                                        alive.fMapCalls - before.fMapCalls ==
                                                (expectPersistent ? 1 : cycles));
                        REPORTER_ASSERT(reporter,
                                        alive.fUnmapCalls - before.fUnmapCalls ==
                                                (expectPersistent ? 0 : cycles));
                    }
                    const auto after = allocator->snapshot();
                    REPORTER_ASSERT(reporter,
                                    after.fUnmapCalls - before.fUnmapCalls ==
                                            (expectPersistent ? 1 : cycles));
                };

        checkCycles("kXferCpuToGpu", BufferType::kXferCpuToGpu, 10, /*expectPersistent=*/true);
        checkCycles("kVertex", BufferType::kVertex, 10, /*expectPersistent=*/persistCpuToGpu);
        checkCycles("kXferGpuToCpu", BufferType::kXferGpuToCpu, 5, /*expectPersistent=*/false);

        {
            skiatest::ReporterContext subtest(reporter, SkString("DroppedWhileMapped"));
            const auto before = allocator->snapshot();
            {
                sk_sp<Buffer> buffer = VulkanBuffer::Make(sharedContext,
                                                          1024,
                                                          BufferType::kXferCpuToGpu,
                                                          AccessPattern::kHostVisible,
                                                          "DroppedWhileMapped");
                REPORTER_ASSERT(reporter, buffer && buffer->map() != nullptr);
            }
            const auto after = allocator->snapshot();
            REPORTER_ASSERT(reporter, after.fMapCalls - before.fMapCalls == 1);
            REPORTER_ASSERT(reporter, after.fUnmapCalls - before.fUnmapCalls == 1);
        }

        {
            skiatest::ReporterContext subtest(reporter, SkString("NoncoherentFlushAndReadback"));
            allocator->setForceNoncoherent(true);
            const auto before = allocator->snapshot();
            {
                sk_sp<Buffer> xfer = VulkanBuffer::Make(sharedContext,
                                                        1024,
                                                        BufferType::kXferCpuToGpu,
                                                        AccessPattern::kHostVisible,
                                                        "NoncoherentXfer");
                REPORTER_ASSERT(reporter, xfer != nullptr);
                if (xfer) {
                    for (int i = 0; i < 5; ++i) {
                        void* ptr = xfer->map();
                        REPORTER_ASSERT(reporter, ptr != nullptr);
                        if (!ptr) {
                            break;
                        }
                        xfer->unmap();
                    }
                    const auto mid = allocator->snapshot();
                    REPORTER_ASSERT(reporter, mid.fMapCalls - before.fMapCalls == 1);
                    REPORTER_ASSERT(reporter, mid.fUnmapCalls - before.fUnmapCalls == 0);
                    REPORTER_ASSERT(reporter, mid.fFlushCalls - before.fFlushCalls == 5);
                }
            }
            {
                const auto beforeRb = allocator->snapshot();
                sk_sp<Buffer> rb = VulkanBuffer::Make(sharedContext,
                                                      1024,
                                                      BufferType::kXferGpuToCpu,
                                                      AccessPattern::kHostVisible,
                                                      "NoncoherentReadback");
                REPORTER_ASSERT(reporter, rb && rb->map() != nullptr);
                if (rb && rb->isMapped()) {
                    rb->unmap();
                    const auto afterRb = allocator->snapshot();
                    REPORTER_ASSERT(reporter,
                                    afterRb.fInvalidateCalls - beforeRb.fInvalidateCalls == 1);
                    REPORTER_ASSERT(reporter, afterRb.fFlushCalls - beforeRb.fFlushCalls == 0);
                    // Dropping a mapped non-coherent readback buffer must unmap without flushing.
                    REPORTER_ASSERT(reporter, rb->map() != nullptr);
                }
                rb.reset();
                const auto afterDrop = allocator->snapshot();
                REPORTER_ASSERT(reporter, afterDrop.fUnmapCalls - beforeRb.fUnmapCalls == 2);
                REPORTER_ASSERT(reporter, afterDrop.fFlushCalls - beforeRb.fFlushCalls == 0);
            }
            allocator->setForceNoncoherent(false);
        }

        {
            skiatest::ReporterContext subtest(reporter, SkString("FailedMapAndRetry"));
            const auto before = allocator->snapshot();
            {
                sk_sp<Buffer> buffer = VulkanBuffer::Make(sharedContext,
                                                          1024,
                                                          BufferType::kXferCpuToGpu,
                                                          AccessPattern::kHostVisible,
                                                          "FailedMap");
                REPORTER_ASSERT(reporter, buffer != nullptr);
                if (buffer) {
                    allocator->setFailNextMap(VK_ERROR_MEMORY_MAP_FAILED);
                    REPORTER_ASSERT(reporter, buffer->map() == nullptr);
                    REPORTER_ASSERT(reporter, !buffer->isMapped());
                    void* ptr1 = buffer->map();
                    REPORTER_ASSERT(reporter, ptr1 != nullptr);
                    if (ptr1) {
                        buffer->unmap();
                        void* ptr2 = buffer->map();
                        REPORTER_ASSERT(reporter, ptr2 == ptr1);
                        if (ptr2) {
                            buffer->unmap();
                        }
                    }
                    const auto mid = allocator->snapshot();
                    REPORTER_ASSERT(reporter, mid.fMapCalls - before.fMapCalls == 2);
                    REPORTER_ASSERT(reporter, mid.fMapSuccesses - before.fMapSuccesses == 1);
                    REPORTER_ASSERT(reporter, mid.fUnmapCalls - before.fUnmapCalls == 0);
                }
            }
            const auto after = allocator->snapshot();
            REPORTER_ASSERT(reporter, after.fUnmapCalls - before.fUnmapCalls == 1);
        }
    }

    const auto finalCounts = allocator->snapshot();
    REPORTER_ASSERT(reporter, finalCounts.fPersistentFlagAllocCalls == 0);
    REPORTER_ASSERT(reporter, finalCounts.fMapSuccesses == finalCounts.fUnmapCalls);
}
