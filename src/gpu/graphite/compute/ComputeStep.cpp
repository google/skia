/*
 * Copyright 2023 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "src/gpu/graphite/compute/ComputeStep.h"

#include "include/core/SkColorType.h"
#include "include/core/SkSize.h"
#include "include/core/SkTileMode.h"
#include "include/private/SkAssert.h"
#include "include/private/SkDebug.h"
#include "src/gpu/graphite/Caps.h"

#include <algorithm>
#include <atomic>
#include <unordered_set>

namespace skgpu::graphite {
namespace {

static uint32_t next_id() {
    static std::atomic<uint32_t> nextId{0};
    // Not worried about overflow since a Context isn't expected to have that many ComputeSteps.
    // Even if this it wraps around to 0, that ComputeStep will not be in the same Context as the
    // original 0.
    return nextId.fetch_add(1, std::memory_order_relaxed);
}

std::optional<uint32_t> find_locked_subgroup_size(SubgroupSizeRange required,
                                                  WorkgroupSize localSize,
                                                  const ComputeCaps& compute) {
    if (!compute.fMaxWorkgroupSubgroups) {
        return std::nullopt;
    }
    SkASSERT(compute.fSubgroupSizeRange);
    const uint32_t lo = std::max(required.fMin, compute.fSubgroupSizeRange->fMin);
    const uint32_t hi = std::min(required.fMax, compute.fSubgroupSizeRange->fMax);
    if (lo > hi) {
        return std::nullopt;
    }
    // Vulkan requires a workgroup to fit in fMaxWorkgroupSubgroups subgroups of the required size,
    // so pick the smallest power-of-two in [lo, hi] that fits.
    const uint64_t invocations = uint64_t{localSize.fWidth} * localSize.fHeight * localSize.fDepth;
    uint32_t size = lo;
    while (uint64_t{size} * (*compute.fMaxWorkgroupSubgroups) < invocations) {
        if (size >= hi) {
            return std::nullopt;
        }
        size *= 2;
    }
    return size;
}

}  // namespace

ComputeStep::ComputeStep(const Caps* caps,
                         std::string_view name,
                         WorkgroupSize localDispatchSize,
                         SkSpan<const ResourceDesc> resources,
                         SkSpan<const WorkgroupBufferDesc> workgroupBuffers,
                         SkEnumBitMask<Flags> baseFlags)
        : ComputeStep(caps, name, localDispatchSize, resources, workgroupBuffers, baseFlags, {}) {}

ComputeStep::ComputeStep(const Caps* caps,
                         std::string_view name,
                         WorkgroupSize localDispatchSize,
                         SkSpan<const ResourceDesc> resources,
                         SkSpan<const WorkgroupBufferDesc> workgroupBuffers,
                         SkEnumBitMask<Flags> baseFlags,
                         const Requirements& requirements)
        : fUniqueID(next_id())
        , fFlags(baseFlags)
        , fName(name)
        , fResources(resources.data(), resources.size())
        , fWorkgroupBuffers(workgroupBuffers.data(), workgroupBuffers.size())
        , fLocalDispatchSize(localDispatchSize)
        , fRequiredSubgroupSizeRange(requirements.fRequiredSubgroupSizeRange)
        SkDEBUGCODE(, fCaps(caps)) {
    SkASSERT(caps);
    SkASSERT(!fRequiredSubgroupSizeRange || fRequiredSubgroupSizeRange->isValid());
#ifdef SK_DEBUG
    std::unordered_set<int> slots;
    for (const ResourceDesc& r : fResources) {
        // Validate that slot assignments within a ComputeStep are unique.
        if (r.fFlow == DataFlow::kShared) {
            SkASSERT(r.fSlot > -1);
            SkASSERT(r.fSlot < kMaxComputeDataFlowSlots);
            auto [_, inserted] = slots.insert(r.fSlot);
            SkASSERT(inserted);
        }
    }
#endif  // SK_DEBUG

    const std::optional<ComputeCaps>& compute = caps->computeCaps();
    if (!compute) {
        return;
    }
    if (this->requiresSubgroups() && !caps->subgroupSupport()) {
        return;
    }
    const WorkgroupSize maxLocalSize = compute->fMaxWorkgroupSize;
    uint64_t workgroupBufferBytes = 0;
    for (const WorkgroupBufferDesc& buffer : fWorkgroupBuffers) {
        workgroupBufferBytes += buffer.size;
    }
    if (fLocalDispatchSize.fWidth > maxLocalSize.fWidth ||
        fLocalDispatchSize.fHeight > maxLocalSize.fHeight ||
        fLocalDispatchSize.fDepth > maxLocalSize.fDepth ||
        uint64_t{fLocalDispatchSize.fWidth} * fLocalDispatchSize.fHeight *
                 fLocalDispatchSize.fDepth > compute->fMaxInvocationsPerWorkgroup ||
        workgroupBufferBytes > compute->fMaxWorkgroupStorageSize) {
        return;
    }
    std::optional<uint32_t> requiredSubgroupSize;
    if (fRequiredSubgroupSizeRange &&
        (!compute->fSubgroupSizeRange ||
         !fRequiredSubgroupSizeRange->contains(*compute->fSubgroupSizeRange))) {
        requiredSubgroupSize = find_locked_subgroup_size(
            *fRequiredSubgroupSizeRange, fLocalDispatchSize, *compute);
        if (!requiredSubgroupSize) {
            return;
        }
    }

    // Any step that requires subgroups must run with full subgroups (REQUIRE_FULL_SUBGROUPS on
    // Vulkan), even if it doesn't specify a subgroup size range. This requires the workgroup's X
    // dimension to be a multiple of the locked subgroup size, or fSubgroupSizeRange->fMax when
    // unlocked.
    if (this->requiresSubgroups()) {
        SkASSERT(compute->fSubgroupSizeRange);
        const uint32_t alignment =
                requiredSubgroupSize.value_or(compute->fSubgroupSizeRange->fMax);
        SkASSERT(alignment != 0);
        SkASSERT(fLocalDispatchSize.fWidth % alignment == 0);
        if (alignment == 0 || fLocalDispatchSize.fWidth % alignment != 0) {
            return;
        }
    }

    fRequiredSubgroupSize = requiredSubgroupSize;
    fIsValid = true;
}

void ComputeStep::prepareStorageBuffer(int, const ResourceDesc&, BufferWriter&&) const {
    SK_ABORT("ComputeSteps that initialize a mapped storage buffer must override "
             "prepareStorageBuffer()");
}

void ComputeStep::prepareUniformBuffer(int, const ResourceDesc&, UniformManager*) const {
    SK_ABORT("ComputeSteps that initialize a uniform buffer must override prepareUniformBuffer()");
}

std::string ComputeStep::computeSkSL() const {
    SK_ABORT("ComputeSteps must override computeSkSL() unless they support native shader source");
}

ComputeStep::NativeShaderSource ComputeStep::nativeShaderSource(NativeShaderFormat) const {
    SK_ABORT("ComputeSteps that support native shader source must override nativeShaderSource()");
}

size_t ComputeStep::calculateBufferSize(int, const ResourceDesc&) const {
    SK_ABORT("ComputeSteps that initialize a storage buffer must override calculateBufferSize()");
}

std::tuple<SkISize, SkColorType> ComputeStep::calculateTextureParameters(
        int, const ResourceDesc&) const {
    SK_ABORT("ComputeSteps that initialize a texture must override calculateTextureParameters()");
}

SamplerDesc ComputeStep::calculateSamplerParameters(int resourceIndex, const ResourceDesc&) const {
    SK_ABORT("ComputeSteps that initialize a sampler must override calculateSamplerParameters()");
}

WorkgroupSize ComputeStep::calculateGlobalDispatchSize() const {
    SK_ABORT("ComputeSteps must override calculateGlobalDispatchSize() unless "
             "the workgroup count is determined out-of-band");
}

}  // namespace skgpu::graphite
