/*
 * Copyright 2018 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "skcms_public.h"     // NO_G3_REWRITE
#include "skcms_internals.h"  // NO_G3_REWRITE
#include "skcms_Transform.h"  // NO_G3_REWRITE
#include <assert.h>
#include <float.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#if defined(__ARM_NEON)
    #include <arm_neon.h>
#elif defined(__SSE__)
    #include <immintrin.h>

    #if defined(__clang__)
        // That #include <immintrin.h> is usually enough, but Clang's headers
        // avoid #including the whole kitchen sink when _MSC_VER is defined,
        // because lots of programs on Windows would include that and it'd be
        // a lot slower. But we want all those headers included, so we can use
        // their features (after making runtime checks).
        #include <smmintrin.h>
        #include <avxintrin.h>
        #include <avx2intrin.h>
        #include <avx512fintrin.h>
        #include <avx512dqintrin.h>
    #endif
#endif

namespace skcms_private {
namespace hsw {

#if defined(SKCMS_DISABLE_HSW)

void run_program(const Op* program, const void** contexts, ptrdiff_t programSize,
                 const char* src, char* dst, int n,
                 size_t src_bpp, size_t dst_bpp) {
    skcms_private::baseline::run_program(program, contexts, programSize,
                                         src, dst, n, src_bpp, dst_bpp);
}

void transform_8888_to_888(const uint8_t* src, uint8_t* dst, int n, bool swap_rb) {
    skcms_private::baseline::transform_8888_to_888(src, dst, n, swap_rb);
}

#else

#define USING_AVX
#define USING_AVX_F16C
#define USING_AVX2
#define N 8
template <typename T> using V = skcms_private::Vec<N,T>;

#include "Transform_inl.h"

void transform_8888_to_888(const uint8_t* src, uint8_t* dst, int n, bool swap_rb) {
    if (n >= 8) {
        // Pack 4 pixels per 128-bit lane into 12 RGB bytes (dwords 0..2 and 4..6).
        const char z = (char)-1;
        const __m256i shuf = swap_rb
            ? _mm256_setr_epi8(2, 1, 0,  6, 5, 4,  10, 9, 8,  14, 13, 12,  z, z, z, z,
                               2, 1, 0,  6, 5, 4,  10, 9, 8,  14, 13, 12,  z, z, z, z)
            : _mm256_setr_epi8(0, 1, 2,  4, 5, 6,   8, 9,10,  12, 13, 14,  z, z, z, z,
                               0, 1, 2,  4, 5, 6,   8, 9,10,  12, 13, 14,  z, z, z, z);
        // Compact 24 RGB bytes of v0 into dwords 0..5, and 24 RGB bytes of v1 into
        // dwords 6..7 (bytes 24..31, blended into out0) and dwords 0..3 (bytes 32..47, out1).
        const __m256i pack0 = _mm256_setr_epi32(0, 1, 2, 4, 5, 6, 0, 0);
        const __m256i pack1 = _mm256_setr_epi32(2, 4, 5, 6, 0, 0, 0, 1);

        while (n >= 16) {
            __m256i v0 = _mm256_shuffle_epi8(load<__m256i>(src +  0), shuf);
            __m256i v1 = _mm256_shuffle_epi8(load<__m256i>(src + 32), shuf);
            __m256i p0 = _mm256_permutevar8x32_epi32(v0, pack0);
            __m256i p1 = _mm256_permutevar8x32_epi32(v1, pack1);
            store(dst +  0, _mm256_blend_epi32(p0, p1, 0xC0));
            store(dst + 32, _mm256_castsi256_si128(p1));
            src += 64;
            dst += 48;
            n -= 16;
        }
        if (n >= 8) {
            __m256i v0 = _mm256_shuffle_epi8(load<__m256i>(src), shuf);
            __m256i p0 = _mm256_permutevar8x32_epi32(v0, pack0);
            store(dst, _mm256_castsi256_si128(p0));
            __m128i hi = _mm256_extracti128_si256(p0, 1);
            memcpy(dst + 16, &hi, 8);
            src += 32;
            dst += 24;
            n -= 8;
        }
    }
    if (n > 0) {
        transform_8888_to_888_scalar(src, dst, n, swap_rb);
    }
}

#endif

}  // namespace hsw
}  // namespace skcms_private
