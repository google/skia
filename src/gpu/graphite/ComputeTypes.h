/*
 * Copyright 2022 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#ifndef skgpu_graphite_ComputeTypes_DEFINED
#define skgpu_graphite_ComputeTypes_DEFINED

#include "include/private/SkMath.h"
#include "src/sksl/SkSLUtil.h"

#include <cstddef>
#include <cstdint>

namespace skgpu::graphite {

using SubgroupReconvergence = SkSL::SubgroupReconvergence;

// The maximum number of shared resource binding slots permitted for ComputeSteps of a DispatchGroup
constexpr int kMaxComputeDataFlowSlots = 28;

// The minimum element stride of an indirect dispatch argument array in bytes
struct IndirectDispatchArgs {
    uint32_t global_size_x;
    uint32_t global_size_y;
    uint32_t global_size_z;
};
constexpr size_t kIndirectDispatchArgumentSize = sizeof(IndirectDispatchArgs);

/**
 * Defines the space that a compute shader operates on. A problem space is logically divided into
 * abstract "work groups" (or "thread groups" in Metal/D3D12).
 *
 * The "work group count" or "global size" of the work group is a 3-dimensional number that defines
 * the size of the problem space. The user must provide the global size to define the number of
 * work groups that execute as part of a dispatch.
 *
 * The local size of a work group defines the number of parallel execution units that run in that
 * group. The local group size is defined in terms of the "raw number of threads" that run within
 * the group.
 *
 * A local group is further divided into fixed-sized SIMD units called "subgroups" (in Vulkan
 * terminology - these are referred to as "SIMD groups"/"threads" in Metal, "wavefronts" in OpenCL,
 * "warps" in CUDA).
 *
 * The local size is defined in 3 dimensions and must be determined based on hardware limitations,
 * which can be queried via ComputeCaps::fMaxWorkgroupSize (for each individual dimension) and
 * ComputeCaps::fMaxInvocationsPerWorkgroup.
 *
 * The WorkgroupSize type is used to represent both global size and local size.
 */
struct WorkgroupSize {
    WorkgroupSize() = default;
    WorkgroupSize(uint32_t width, uint32_t height, uint32_t depth)
            : fWidth(width)
            , fHeight(height)
            , fDepth(depth) {}

    uint32_t scalarSize() const { return fWidth * fHeight * fDepth; }

    uint32_t fWidth = 1;
    uint32_t fHeight = 1;
    uint32_t fDepth = 1;
};

/**
 * Inclusive range [fMin, fMax] of power-of-two subgroup sizes (number of invocations per subgroup).
 * Both bounds must be non-zero powers of two with fMin <= fMax. Use Exact(size) (or {size, size})
 * to require a single subgroup size.
 */
struct SubgroupSizeRange {
    uint32_t fMin = 0;
    uint32_t fMax = 0;

    static constexpr SubgroupSizeRange Exact(uint32_t size) { return {size, size}; }

    constexpr bool isValid() const {
        return fMin > 0 && fMax >= fMin && SkIsPow2(fMin) && SkIsPow2(fMax);
    }
    constexpr bool contains(uint32_t size) const { return size >= fMin && size <= fMax; }
    constexpr bool contains(SubgroupSizeRange other) const {
        return other.fMin >= fMin && other.fMax <= fMax;
    }
    constexpr bool operator==(const SubgroupSizeRange& o) const {
        return fMin == o.fMin && fMax == o.fMax;
    }
    constexpr bool operator!=(const SubgroupSizeRange& o) const { return !(*this == o); }
};

}  // namespace skgpu::graphite

#endif  // skgpu_graphite_ComputeTypes_DEFINED
