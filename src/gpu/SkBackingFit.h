/*
 * Copyright 2022 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#ifndef SkBackingFit_DEFINED
#define SkBackingFit_DEFINED

#include "include/core/SkSize.h"

/** Indicates whether a backing store needs to be an exact match or can be
    larger than is strictly necessary.
*/
enum class SkBackingFit { kApprox, kExact };

namespace skgpu {

/** Map dimensions to larger powers of 2. Above a certain tolerance,
    dimensions can also map to the midpoints between powers of 2.
 */
SkISize GetApproxSize(SkISize);

// Conceptually, when clamping a bilinearly filtered coordinate inside a valid domain (e.g. for
// an approx-fit reused scratch texture), it logically should be clamped to a 1/2 pixel inset from
// the texel subset bounds. However, when clamped to this inset texel center, it can be ambiguous
// whether or not linear filtering blends texel (i-1)@0 to i@1 or blends i@1 to (i+1)@0. For
// perfect precision and non-floating point formats, either of these should resolve to the value
// stored in texel i.
//
// For low-precision hardware and floating point formats, this is not necessarily the case.
// Sometimes the filter weight doesn't work out to exactly 0 for texel i+1 and it leaks, and if the
// value were not finite, it would also leak.
//
// Instead, we add an extra inset epsilon that ensures the clamped coordinate will always blend
// between an interior texel and the valid edge texel. There are multiple constraints that led to
// this particular value:
//
//  1. The value must not be so small that it is lost due to floating point precision for a max
//     texture size. The limit is calculated as the vlaue `e` such that
//         (maxSize - 0.5 - e)/maxSize < (maxSize - 0.5)/maxSize -> e = ulp(maxSize-0.5)
//     For maxSize = 16384 (a reasonable upper bound for now), e must be >= 1/1024.
//
//  2. D3D11 texture sampling with linear filtering specifies that the coordinates are converted
//     to at least 16.8 fixed-point precision before determining the texels to be mixed. `e` must
//     be sufficiently large that "to_fixed_16.8(u - 0.5)" (where u has had kLinearInset applied
//     to it already) rounds down to floor(u)-1 instead of snapping to floor(u) (which would then
//     continue to mix in one texel outside of the restricted subset edge).
//
//  3. Vulkan specifies that the floor is applied to (u - 0.5) before limiting the linear weight
//     to `subTexelPrecisionBits` bits of precision. Even on a GPU that has only 4 bits (the Core
//     minimum, raised to 8 in 1.4), performing the floor on the floating point value inset by our
//     kInsetEpsilon should access the correct texels.
//
// Pessimistically we apply rule #2 on all platforms for consistency in rendering, and on the off
// chance that GPUs that support D3D and Vulkan are actually just performing sampling using
// D3D11's implementation. Given this, a value of e = 1/256 is the smallest inset epsilon that
// satisfies these rules.  For an 8 bit texture format, the maximum error relative to clamping to
// the edge's texel center perfectly is limited to 1 out of 255.
//
// See ApproxFitLinearInsetTest for specifics.
static constexpr float kInsetEpsilon = 1.f / 256.f;

// Value to use when insetting a approx-fit texture subset to clamp linear filtering to valid texels
static constexpr float kLinearInset = 0.5 + kInsetEpsilon;

}  // namespace skgpu

#endif
