/*
 * Copyright 2026 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkTypes.h"

#if defined(SK_VULKAN)

#include "include/core/SkRefCnt.h"
#include "include/core/SkString.h"
#include "include/gpu/GpuTypes.h"
#include "include/gpu/ganesh/GrContextOptions.h"
#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/ganesh/vk/GrVkDirectContext.h"
#include "include/gpu/vk/VulkanBackendContext.h"
#include "include/gpu/vk/VulkanMemoryAllocator.h"
#include "include/gpu/vk/VulkanTypes.h"
#include "include/private/gpu/ganesh/GrTypesPriv.h"
#include "include/private/gpu/vk/SkiaVulkan.h"
#include "src/gpu/ganesh/GrDirectContextPriv.h"
#include "src/gpu/ganesh/GrGpuBuffer.h"
#include "src/gpu/ganesh/GrResourceProvider.h"
#include "src/gpu/ganesh/vk/GrVkBuffer.h"
#include "src/gpu/ganesh/vk/GrVkCaps.h"
#include "src/gpu/ganesh/vk/GrVkGpu.h"
#include "tests/CtsEnforcement.h"
#include "tests/Test.h"
#include "tools/ganesh/vk/VkTestContext.h"

#include <atomic>
#include <cstdint>
#include <utility>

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

DEF_GANESH_TEST_FOR_VULKAN_CONTEXT(VkBufferPersistentMapTest,
                                   reporter,
                                   ctxInfo,
                                   CtsEnforcement::kNever) {
    auto* vkTestContext = static_cast<sk_gpu_test::VkTestContext*>(ctxInfo.testContext());
    skgpu::VulkanBackendContext backendContext = vkTestContext->getVkBackendContext();
    if (backendContext.fProtectedContext == skgpu::Protected::kYes) {
        return;
    }

    auto allocator = sk_make_sp<CountingMemoryAllocator>(backendContext.fMemoryAllocator);
    backendContext.fMemoryAllocator = allocator;

    {
        sk_sp<GrDirectContext> testCtx =
                GrDirectContexts::MakeVulkan(backendContext, GrContextOptions());
        REPORTER_ASSERT(reporter, testCtx);
        if (!testCtx) {
            return;
        }
        auto* vkGpu = static_cast<GrVkGpu*>(testCtx->priv().getGpu());
        const bool persistCpuToGpu = vkGpu->vkCaps().shouldPersistentlyMapCpuToGpuBuffers();

        auto checkCycles = [&](const char* label,
                               GrGpuBufferType type,
                               GrAccessPattern pattern,
                               int cycles,
                               bool expectPersistent) {
            skiatest::ReporterContext subtest(reporter, SkString(label));
            const auto before = allocator->snapshot();
            {
                sk_sp<GrVkBuffer> buffer = GrVkBuffer::Make(vkGpu, 4096, type, pattern);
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
            testCtx->freeGpuResources();
            const auto after = allocator->snapshot();
            REPORTER_ASSERT(reporter,
                            after.fUnmapCalls - before.fUnmapCalls ==
                                    (expectPersistent ? 1 : cycles));
        };

        checkCycles("kXferCpuToGpu",
                    GrGpuBufferType::kXferCpuToGpu,
                    kDynamic_GrAccessPattern,
                    10,
                    /*expectPersistent=*/true);
        checkCycles("kVertex",
                    GrGpuBufferType::kVertex,
                    kDynamic_GrAccessPattern,
                    10,
                    /*expectPersistent=*/persistCpuToGpu);
        checkCycles("kXferGpuToCpu",
                    GrGpuBufferType::kXferGpuToCpu,
                    kStream_GrAccessPattern,
                    5,
                    /*expectPersistent=*/false);

        if (vkGpu->vkCaps().reuseScratchBuffers()) {
            skiatest::ReporterContext subtest(reporter, SkString("ResourceCacheReuse"));
            const auto before = allocator->snapshot();
            GrResourceProvider* rp = testCtx->priv().resourceProvider();
            void* firstPtr = nullptr;
            for (int i = 0; i < 5; ++i) {
                sk_sp<GrGpuBuffer> buffer =
                        rp->createBuffer(4096,
                                         GrGpuBufferType::kXferCpuToGpu,
                                         kDynamic_GrAccessPattern,
                                         GrResourceProvider::ZeroInit::kNo);
                REPORTER_ASSERT(reporter, buffer);
                if (!buffer) {
                    break;
                }
                void* ptr = buffer->map();
                REPORTER_ASSERT(reporter, ptr != nullptr);
                if (!ptr) {
                    break;
                }
                if (i == 0) {
                    firstPtr = ptr;
                } else {
                    REPORTER_ASSERT(reporter, ptr == firstPtr);
                }
                buffer->unmap();
            }
            const auto cached = allocator->snapshot();
            REPORTER_ASSERT(reporter, cached.fMapCalls - before.fMapCalls == 1);
            REPORTER_ASSERT(reporter, cached.fUnmapCalls - before.fUnmapCalls == 0);
            testCtx->freeGpuResources();
            const auto purged = allocator->snapshot();
            REPORTER_ASSERT(reporter, purged.fUnmapCalls - before.fUnmapCalls == 1);
        }

        {
            skiatest::ReporterContext subtest(reporter, SkString("UpdateData"));
            uint32_t payload[16] = {1, 2, 3, 4};
            auto checkUpdateData =
                    [&](const char* name, GrGpuBufferType type, bool expectPersistent) {
                        skiatest::ReporterContext inner(reporter, SkString(name));
                        const auto before = allocator->snapshot();
                        {
                            sk_sp<GrVkBuffer> buffer =
                                    GrVkBuffer::Make(vkGpu, 1024, type, kDynamic_GrAccessPattern);
                            REPORTER_ASSERT(reporter, buffer);
                            if (!buffer) {
                                return;
                            }
                            for (int i = 0; i < 5; ++i) {
                                REPORTER_ASSERT(reporter,
                                                buffer->updateData(payload,
                                                                   /*offset=*/0,
                                                                   sizeof(payload),
                                                                   /*preserve=*/false));
                                REPORTER_ASSERT(reporter, !buffer->isMapped());
                            }
                            const auto alive = allocator->snapshot();
                            REPORTER_ASSERT(reporter,
                                            alive.fMapCalls - before.fMapCalls ==
                                                    (expectPersistent ? 1 : 5));
                            REPORTER_ASSERT(reporter,
                                            alive.fUnmapCalls - before.fUnmapCalls ==
                                                    (expectPersistent ? 0 : 5));
                        }
                        testCtx->freeGpuResources();
                        const auto after = allocator->snapshot();
                        REPORTER_ASSERT(reporter,
                                        after.fUnmapCalls - before.fUnmapCalls ==
                                                (expectPersistent ? 1 : 5));
                    };
            checkUpdateData("kXferCpuToGpu", GrGpuBufferType::kXferCpuToGpu, true);
            checkUpdateData("kVertex", GrGpuBufferType::kVertex, persistCpuToGpu);
        }

        {
            skiatest::ReporterContext subtest(reporter, SkString("DroppedWhileMapped"));
            const auto before = allocator->snapshot();
            {
                sk_sp<GrVkBuffer> buffer = GrVkBuffer::Make(vkGpu,
                                                            1024,
                                                            GrGpuBufferType::kXferCpuToGpu,
                                                            kDynamic_GrAccessPattern);
                REPORTER_ASSERT(reporter, buffer && buffer->map() != nullptr);
            }
            testCtx->freeGpuResources();
            const auto after = allocator->snapshot();
            REPORTER_ASSERT(reporter, after.fMapCalls - before.fMapCalls == 1);
            REPORTER_ASSERT(reporter, after.fUnmapCalls - before.fUnmapCalls == 1);
        }

        {
            skiatest::ReporterContext subtest(reporter, SkString("NoncoherentFlushAndReadback"));
            allocator->setForceNoncoherent(true);
            {
                const auto before = allocator->snapshot();
                {
                    sk_sp<GrVkBuffer> xfer = GrVkBuffer::Make(vkGpu,
                                                              1024,
                                                              GrGpuBufferType::kXferCpuToGpu,
                                                              kDynamic_GrAccessPattern);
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
                testCtx->freeGpuResources();
                const auto after = allocator->snapshot();
                REPORTER_ASSERT(reporter, after.fUnmapCalls - before.fUnmapCalls == 1);
            }
            {
                const auto beforeUpdate = allocator->snapshot();
                uint32_t payload[16] = {5, 6, 7, 8};
                {
                    sk_sp<GrVkBuffer> xfer = GrVkBuffer::Make(vkGpu,
                                                              1024,
                                                              GrGpuBufferType::kXferCpuToGpu,
                                                              kDynamic_GrAccessPattern);
                    REPORTER_ASSERT(reporter, xfer != nullptr);
                    if (xfer) {
                        for (int i = 0; i < 3; ++i) {
                            REPORTER_ASSERT(reporter,
                                            xfer->updateData(payload,
                                                             /*offset=*/0,
                                                             sizeof(payload),
                                                             /*preserve=*/false));
                        }
                        const auto mid = allocator->snapshot();
                        REPORTER_ASSERT(reporter, mid.fMapCalls - beforeUpdate.fMapCalls == 1);
                        REPORTER_ASSERT(reporter, mid.fUnmapCalls - beforeUpdate.fUnmapCalls == 0);
                        REPORTER_ASSERT(reporter, mid.fFlushCalls - beforeUpdate.fFlushCalls == 3);
                    }
                }
                testCtx->freeGpuResources();
            }
            {
                const auto beforeRb = allocator->snapshot();
                sk_sp<GrVkBuffer> rb = GrVkBuffer::Make(vkGpu,
                                                        1024,
                                                        GrGpuBufferType::kXferGpuToCpu,
                                                        kStream_GrAccessPattern);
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
                testCtx->freeGpuResources();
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
                sk_sp<GrVkBuffer> buffer = GrVkBuffer::Make(vkGpu,
                                                            1024,
                                                            GrGpuBufferType::kXferCpuToGpu,
                                                            kDynamic_GrAccessPattern);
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
            testCtx->freeGpuResources();
            const auto after = allocator->snapshot();
            REPORTER_ASSERT(reporter, after.fUnmapCalls - before.fUnmapCalls == 1);
        }

        {
            skiatest::ReporterContext subtest(reporter, SkString("AbandonContext"));
            const auto before = allocator->snapshot();
            sk_sp<GrVkBuffer> buffer = GrVkBuffer::Make(vkGpu,
                                                        1024,
                                                        GrGpuBufferType::kXferCpuToGpu,
                                                        kDynamic_GrAccessPattern);
            REPORTER_ASSERT(reporter, buffer && buffer->map() != nullptr);
            if (buffer && buffer->isMapped()) {
                buffer->unmap();
                const auto mid = allocator->snapshot();
                REPORTER_ASSERT(reporter, mid.fMapCalls - before.fMapCalls == 1);
                REPORTER_ASSERT(reporter, mid.fUnmapCalls - before.fUnmapCalls == 0);
                testCtx->abandonContext();
                const auto afterAbandon = allocator->snapshot();
                REPORTER_ASSERT(reporter, afterAbandon.fUnmapCalls - before.fUnmapCalls == 1);
                REPORTER_ASSERT(reporter, buffer->map() == nullptr);
            }
        }
    }

    const auto finalCounts = allocator->snapshot();
    REPORTER_ASSERT(reporter, finalCounts.fPersistentFlagAllocCalls == 0);
    REPORTER_ASSERT(reporter, finalCounts.fMapSuccesses == finalCounts.fUnmapCalls);
}

#endif  // defined(SK_VULKAN)
