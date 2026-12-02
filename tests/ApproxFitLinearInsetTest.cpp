/*
 * Copyright 2026 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "src/core/SkFloatBits.h"
#include "src/gpu/SkBackingFit.h"
#include "tests/Test.h"

// Uncomment for exhaustive texture dimension/subset checking
// #define TEST_ALL_DIMENSIONS

namespace {

static constexpr int kMaxTextureSize = 16384;

// Matches reference implementation of Float<->Fixed-point conversion in D3D11.3:
// https://microsoft.github.io/DirectX-Specs/d3d/archive/D3D11_3_FunctionalSpec.htm#FLOATtoFIXED

int32_t to_fixed_16_8(float v) {
    uint32_t bits = SkFloat2Bits(v);
    int32_t fxp = 0;
    fxp |= (bits & ((1 << 23) - 1)); // Copy bits 0:22
    fxp |= (1 << 23); // hidden bit;

    int exp = ((bits >> 23) & 0xFF) - 127; // unbiased
    int extraBits = (23 - 8) - exp;
    // NOTE: This impl skips the guards for NaN and infinity, or handling max values, since the
    // values its used for are limited to the max texture size in these tests.
    SkASSERT(extraBits >= 0);

    if (bits & (1 << 31)) {
        fxp = ~fxp; // 2s complement for negative value
    }

    if (extraBits > 0) {
        // nearest even round on the last `extraBits`
        fxp += (1 << (extraBits - 1));
        // Shift to remove the excess bits, with sign extension
        fxp >>= extraBits;
    }
    return fxp;
}

float from_fixed_16_8(int32_t fxp) {
    return (float) (fxp >> 8) +
           ((float)(fxp & ((1 << 8) - 1)) / 256.f);
}

SkString to_string(int32_t fxp) {
    int32_t lhs = fxp >> 8; // keep the sign
    uint32_t rhs = (((uint32_t) fxp & ((1 << 8) - 1)) * 10000) >> 8; // 4 decimals
    return SkStringPrintf("%d.%40u", lhs, rhs);
}

#define CHECK_OR_RETURN(r, cond, ...) \
    do { if (!(cond)) { \
        REPORTER_ASSERT(r, cond, __VA_ARGS__); \
        return false; \
    } } while(0)

bool test_inset_preservation(skiatest::Reporter* reporter,
                             int edgeClamp,
                             int textureDim,
                             float* normalizedOut) {
    float logicalClampEdge = edgeClamp - 0.5f;
    CHECK_OR_RETURN(reporter, logicalClampEdge < edgeClamp,
                    "Cannot even represent 1/2pixel inset at edge clamp = %d!", edgeClamp);

    float safeClampEdge = logicalClampEdge - skgpu::kInsetEpsilon;
    CHECK_OR_RETURN(reporter, safeClampEdge < logicalClampEdge,
                    "Safe inset is not preserved at edge clamp = %d", edgeClamp);

    // Ensure that the condition holds after normalizing coordinates too
    float invDim = 1.0f / textureDim;
    logicalClampEdge *= invDim;
    safeClampEdge *= invDim;
    CHECK_OR_RETURN(reporter, safeClampEdge < logicalClampEdge,
                    "Normalized safe inset at edge %d is not preserved for dim = %d",
                    edgeClamp, textureDim);

    *normalizedOut = safeClampEdge;
    return true;
}

// Test strict sampling against an approx-fit texture (valid content up to `edgeClamp`, stored in
// `textureDim` backing texture).
bool test_vulkan_sampling(skiatest::Reporter* reporter, int edgeClamp, int textureDim) {
    float normalized = 0.f;
    if (!test_inset_preservation(reporter, edgeClamp, textureDim, &normalized)) {
        return false;
    }

    // Implements VK_FILTER_LINEAR as described in
    // https://docs.vulkan.org/spec/latest/chapters/textures.html#textures-unnormalized-operations
    {
        const float shift = 0.5f;
        const float u = normalized * textureDim - shift;

        // The Vulkan spec claims that the floor of `u` is taken before the weight between texels is
        // calculated with reduced precision.
        const int i0 = sk_float_floor2int(u);
        const int32_t wFixed = to_fixed_16_8(u - i0);
        const float w = from_fixed_16_8(wFixed);

        // What we want is i0 = edgeClamp - 2 and i1 = edgeClamp - 1, with a weight close to 1.0
        // vs. i0 = edgeClamp - 1 and i1 = edgeClamp and a weight close to 0 (since then it would blend
        // in the color outside of the clamp).
        CHECK_OR_RETURN(reporter, i0 == edgeClamp - 2,
                        "Clamped linear sampling should blend texels %d and %d, not %d and %d",
                        edgeClamp - 2, edgeClamp - 1, i0, i0 + 1);
        // For an 8-bit texture, the maximum error from the epsilon inset comes when filtering
        // a fully black texel vs. a fully white texel. Accept up to 1 channel of error in order
        // to guarantee we don't bleed into the texel index at `edgeClamp`.
        const float filteredBW = w * 255 + (1 - w) * 0; // black on the inside, white on the edge
        const float filteredWB = w * 0 + (1 - w) * 255; // white on the inside, black on the edge
        CHECK_OR_RETURN(reporter, 255 - filteredBW <= 1,
                        "Expected strict sample B->W to close to 255, but was %g, weight=%s",
                        filteredBW, to_string(wFixed).c_str());
        CHECK_OR_RETURN(reporter, filteredWB <= 1,
                        "Expected strict sample W->B to close to 0, but was %g, weight=%s",
                        filteredWB, to_string(wFixed).c_str());

        // If a GPU does not convert `w` to fixed precision, the error is still bounded.
        // NOTE: The fixed precision actually helps keep the error lower compared to using pure
        // float sampling. For these tests, we check that after converting back to an 8-bit output
        // the error is limited to 1 channel.
        const float wIdeal = u - i0;
        const int filteredIdealBW = sk_float_round2int(wIdeal * 255 + (wIdeal) * 0);
        const int filteredIdealWB = sk_float_round2int(wIdeal * 0 + (1 - wIdeal) * 255);
        CHECK_OR_RETURN(reporter, 255 - filteredIdealBW <= 1,
                        "Expected strict sample B->W to close to 255, but was %d, weight=%g",
                        filteredIdealBW, wIdeal);
        CHECK_OR_RETURN(reporter, filteredIdealWB <= 1,
                        "Expected strict sample W->B to close to 0, but was %d, weight=%g",
                        filteredIdealWB, wIdeal);
    }
    // VK_FILTER_NEAREST
    {
        const float shift = 0.f;
        const float u = normalized * textureDim - shift;
        int i = sk_float_floor2int(u);
        CHECK_OR_RETURN(reporter, i == edgeClamp - 1,
                        "Clamped nearest sampling should access %d, not %d", edgeClamp - 1, i);
    }

    return true; // valid
}

// As above, but following D3D11's conventions for texture coordinate calculations
bool test_d3d11_sampling(skiatest::Reporter* reporter, int edgeClamp, int textureDim) {
    float normalized = 0.f;
    if (!test_inset_preservation(reporter, edgeClamp, textureDim, &normalized)) {
        return false;
    }

    // Implements linear filtering according to D3D 11.3's rules as described in
    // https://microsoft.github.io/DirectX-Specs/d3d/archive/D3D11_3_FunctionalSpec.htm#7.18.8%20Linear%20Sample%20Addressing
    {
        const float shift = 0.5f;
        const float u = normalized * textureDim - shift; // 0.5 is subtracted *before* conversion

        // Diverging from Vulkan, D3D11 converts `u` to fixed point 16.8 to derive the texel indices
        // and calculate the weight in reduced precision (standing in for the floating point floor).
        const int32_t fxp = to_fixed_16_8(u);
        const int i0 = fxp >> 8;
        const int32_t wFixed = fxp - (i0 << 8);
        const float w = from_fixed_16_8(wFixed);

        CHECK_OR_RETURN(reporter, i0 == edgeClamp - 2,
                        "Clamped linear sampling should blend texels %d and %d, not %d and %d",
                        edgeClamp - 2, edgeClamp - 1, i0, i0 + 1);
        // For an 8-bit texture, the maximum error from the epsilon inset comes when filtering
        // a fully black texel vs. a fully white texel. Accept up to 1 channel of error in order
        // to guarantee we don't bleed into the texel index at `edgeClamp`.
        const float filteredBW = w * 255 + (1 - w) * 0; // black on the inside, white on the edge
        const float filteredWB = w * 0 + (1 - w) * 255; // white on the inside, black on the edge
        CHECK_OR_RETURN(reporter, 255 - filteredBW <= 1,
                        "Expected strict sample B->W to close to 255, but was %g, weight=%s",
                        filteredBW, to_string(wFixed).c_str());
        CHECK_OR_RETURN(reporter, filteredWB <= 1,
                        "Expected strict sample W->B to close to 0, but was %g, weight=%s",
                        filteredWB, to_string(wFixed).c_str());
    }
    // Nearest
    {
        const float u = normalized * textureDim;
        const int32_t fxp = to_fixed_16_8(u);
        int i = (int) (fxp >> 8);
        CHECK_OR_RETURN(reporter, i == edgeClamp - 1,
                        "Clamped nearest sampling should access %d, not %d", edgeClamp - 1, i);
    }

    return true; // valid
}

template <typename SamplingFn>
void run_sampling_test(skiatest::Reporter* reporter, SamplingFn testFn) {
#if defined(TEST_ALL_DIMENSIONS)
    // Confirmd locally on a MBAir M3
    for (int textureDim = 2; textureDim <= kMaxTextureSize; ++textureDim) {
#else
    // Don't run every dimension by default; it doesn't really change the fixed-point math or the
    // unnormalized coordinates (only possibly influencing the normalized values).
    for (int textureDim : {2, 51, 128, 1000, kMaxTextureSize}) {
#endif
        for (int edgeClamp = 1; edgeClamp <= textureDim; ++edgeClamp) {
            if (!testFn(reporter, edgeClamp, textureDim)) {
                return;
            }
        }
    }
}

} // anonymous namespace

DEF_TEST(ApproxFitLinearInset_VulkanConventions, r) {
    run_sampling_test(r, test_vulkan_sampling);
}

DEF_TEST(ApproxFitLinearInset_D3D11Conventions, r) {
    run_sampling_test(r, test_d3d11_sampling);
}

#undef CHECK_OR_RETURN
