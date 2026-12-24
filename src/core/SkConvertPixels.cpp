/*
 * Copyright 2014 Google Inc.
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */
#include "src/core/SkConvertPixels.h"

#include "include/core/SkAlphaType.h"
#include "include/core/SkColorType.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkPixmap.h"
#include "include/core/SkSize.h"
#include "include/effects/SkColorMatrix.h"
#include "include/private/SkAssert.h"
#include "include/private/SkTPin.h"
#include "include/private/SkTemplates.h"
#include "include/private/SkTo.h"
#include "include/private/chromium/SkConvertPixelsWithColorMatrix.h"
#include "src/core/SkColorData.h"
#include "src/core/SkColorSpaceXformSteps.h"
#include "src/core/SkHalf.h"
#include "src/core/SkImageInfoPriv.h"
#include "src/core/SkRasterPipeline.h"
#include "src/core/SkRasterPipelineOpContexts.h"
#include "src/core/SkRasterPipelineOpList.h"
#include "src/core/SkRectMemcpy.h"
#include "src/core/SkSwizzlePriv.h"
#include "src/core/SkVx.h"

#include <cstdint>
#include <cstring>

static bool rect_memcpy(const SkImageInfo& dstInfo,       void* dstPixels, size_t dstRB,
                        const SkImageInfo& srcInfo, const void* srcPixels, size_t srcRB,
                        const SkColorSpaceXformSteps& steps) {
    // We can copy the pixels when no color type, alpha type, or color space changes.
    if (dstInfo.colorType() != srcInfo.colorType()) {
        return false;
    }
    if (dstInfo.colorType() != kAlpha_8_SkColorType
            && steps.fFlags.mask() != 0b00000) {
        return false;
    }

    if (srcPixels != dstPixels) {
        SkRectMemcpy(dstPixels, dstRB,
                     srcPixels, srcRB, dstInfo.minRowBytes(), dstInfo.height());
    }
    return true;
}

static bool swizzle_or_premul(const SkImageInfo& dstInfo,       void* dstPixels, size_t dstRB,
                              const SkImageInfo& srcInfo, const void* srcPixels, size_t srcRB,
                              const SkColorSpaceXformSteps& steps) {
    auto is_8888 = [](SkColorType ct) {
        return ct == kRGBA_8888_SkColorType || ct == kBGRA_8888_SkColorType;
    };
    if (!is_8888(dstInfo.colorType()) ||
        !is_8888(srcInfo.colorType()) ||
        steps.fFlags.linearize         ||
        steps.fFlags.gamut_transform   ||
#if !defined(SK_ARM_HAS_NEON)
        steps.fFlags.unpremul          ||
#endif
        steps.fFlags.encode) {
        return false;
    }

    const bool swapRB = dstInfo.colorType() != srcInfo.colorType();

    void (*fn)(uint32_t*, const uint32_t*, int) = nullptr;

    if (steps.fFlags.premul) {
        fn = swapRB ? SkOpts::RGBA_to_bgrA
                    : SkOpts::RGBA_to_rgbA;
    } else if (steps.fFlags.unpremul) {
        fn = swapRB ? SkOpts::rgbA_to_BGRA
                    : SkOpts::rgbA_to_RGBA;
    } else {
        // If we're not swizzling, we ought to have used rect_memcpy().
        SkASSERT(swapRB);
        fn = SkOpts::RGBA_to_BGRA;
    }

    for (int y = 0; y < dstInfo.height(); y++) {
        fn((uint32_t*)dstPixels, (const uint32_t*)srcPixels, dstInfo.width());
        dstPixels = SkTAddOffset<void>(dstPixels, dstRB);
        srcPixels = SkTAddOffset<const void>(srcPixels, srcRB);
    }
    return true;
}

static bool convert_to_alpha8(const SkImageInfo& dstInfo,       void* vdst, size_t dstRB,
                              const SkImageInfo& srcInfo, const void*  src, size_t srcRB,
                              const SkColorSpaceXformSteps&) {
    if (dstInfo.colorType() != kAlpha_8_SkColorType) {
        return false;
    }
    auto dst = (uint8_t*)vdst;

    switch (srcInfo.colorType()) {
        case kUnknown_SkColorType:
        case kAlpha_8_SkColorType: {
            // Unknown should never happen.
            // Alpha8 should have been handled by rect_memcpy().
            SkASSERT(false);
            return false;
        }

        case kA16_unorm_SkColorType: {
            auto src16 = (const uint16_t*) src;
            for (int y = 0; y < srcInfo.height(); y++) {
                for (int x = 0; x < srcInfo.width(); x++) {
                    dst[x] = src16[x] >> 8;
                }
                dst = SkTAddOffset<uint8_t>(dst, dstRB);
                src16 = SkTAddOffset<const uint16_t>(src16, srcRB);
            }
            return true;
        }

        case kGray_8_SkColorType:
        case kRGB_565_SkColorType:
        case kR8G8_unorm_SkColorType:
        case kR16_unorm_SkColorType:
        case kR16_float_SkColorType:
        case kR16G16_unorm_SkColorType:
        case kR16G16_float_SkColorType:
        case kRGB_888x_SkColorType:
        case kBGR_888x_SkColorType:
        case kRGB_101010x_SkColorType:
        case kBGR_101010x_SkColorType:
        case kBGR_101010x_XR_SkColorType:
        case kRGB_F16F16F16x_SkColorType:
        case kR8_unorm_SkColorType: {
            for (int y = 0; y < srcInfo.height(); ++y) {
               memset(dst, 0xFF, srcInfo.width());
               dst = SkTAddOffset<uint8_t>(dst, dstRB);
            }
            return true;
        }

        case kARGB_4444_SkColorType: {
            auto src16 = (const uint16_t*) src;
            for (int y = 0; y < srcInfo.height(); y++) {
                for (int x = 0; x < srcInfo.width(); x++) {
                    dst[x] = SkPacked4444ToA32(src16[x]);
                }
                dst = SkTAddOffset<uint8_t>(dst, dstRB);
                src16 = SkTAddOffset<const uint16_t>(src16, srcRB);
            }
            return true;
        }

        case kBGRA_8888_SkColorType:
        case kRGBA_8888_SkColorType:
        case kSRGBA_8888_SkColorType: {
            auto src32 = (const uint32_t*) src;
            for (int y = 0; y < srcInfo.height(); y++) {
                for (int x = 0; x < srcInfo.width(); x++) {
                    dst[x] = src32[x] >> 24;
                }
                dst = SkTAddOffset<uint8_t>(dst, dstRB);
                src32 = SkTAddOffset<const uint32_t>(src32, srcRB);
            }
            return true;
        }

        case kRGBA_1010102_SkColorType:
        case kBGRA_1010102_SkColorType: {
            auto src32 = (const uint32_t*) src;
            for (int y = 0; y < srcInfo.height(); y++) {
                for (int x = 0; x < srcInfo.width(); x++) {
                    dst[x] = (src32[x] >> 30) * 0x55;
                }
                dst = SkTAddOffset<uint8_t>(dst, dstRB);
                src32 = SkTAddOffset<const uint32_t>(src32, srcRB);
            }
            return true;
        }

        case kRGBA_F16Norm_SkColorType:
        case kRGBA_F16_SkColorType: {
            auto src64 = (const uint64_t*) src;
            for (int y = 0; y < srcInfo.height(); y++) {
                for (int x = 0; x < srcInfo.width(); x++) {
                    dst[x] = (uint8_t)(255.0f * SkTPin(SkHalfToFloat(src64[x] >> 48), 0.0f, 1.0f));
                }
                dst = SkTAddOffset<uint8_t>(dst, dstRB);
                src64 = SkTAddOffset<const uint64_t>(src64, srcRB);
            }
            return true;
        }

        case kRGBA_F32_SkColorType: {
            auto rgba = (const float*)src;
            for (int y = 0; y < srcInfo.height(); y++) {
                for (int x = 0; x < srcInfo.width(); x++) {
                    dst[x] = (uint8_t)(255.0f * SkTPin(rgba[4*x+3], 0.0f, 1.0f));
                }
                dst  = SkTAddOffset<uint8_t>(dst, dstRB);
                rgba = SkTAddOffset<const float>(rgba, srcRB);
            }
            return true;
        }

        case kA16_float_SkColorType: {
            auto srcF16 = (const uint16_t*) src;
            for (int y = 0; y < srcInfo.height(); y++) {
                for (int x = 0; x < srcInfo.width(); x++) {
                    dst[x] = (uint8_t)(255.0f * SkTPin(SkHalfToFloat(srcF16[x]), 0.0f, 1.0f));
                }
                dst = SkTAddOffset<uint8_t>(dst, dstRB);
                srcF16 = SkTAddOffset<const uint16_t>(srcF16, srcRB);
            }
            return true;
        }

        case kBGRA_10101010_XR_SkColorType: {
            auto src64 = (const uint64_t*) src;
            for (int y = 0; y < srcInfo.height(); y++) {
                for (int x = 0; x < srcInfo.width(); x++) {
                    static constexpr int64_t kZero = 384;
                    static constexpr int64_t kRange = 510;
                    static constexpr int64_t kMaxU8 = 0xff;
                    static constexpr int64_t kMinU8 = 0x00;
                    static constexpr int64_t kDivisor = kRange / kMaxU8;
                    int64_t raw_alpha = src64[x] >> 54;
                    // f(384) = 0
                    // f(894) = 255
                    int64_t alpha =
                            SkTPin((raw_alpha - kZero) / kDivisor, kMinU8, kMaxU8);
                    dst[x] = static_cast<uint8_t>(alpha);
                }
                dst = SkTAddOffset<uint8_t>(dst, dstRB);
                src64 = SkTAddOffset<const uint64_t>(src64, srcRB);
            }
            return true;
        }
        case kRGBA_10x6_SkColorType:
        case kR16G16B16A16_unorm_SkColorType: {
            auto src64 = (const uint64_t*) src;
            for (int y = 0; y < srcInfo.height(); y++) {
                for (int x = 0; x < srcInfo.width(); x++) {
                    dst[x] = (src64[x] >> 48) >> 8;
                }
                dst = SkTAddOffset<uint8_t>(dst, dstRB);
                src64 = SkTAddOffset<const uint64_t>(src64, srcRB);
            }
            return true;
        }
    }
    return false;
}

static bool convert_from_f32_1x1(const SkImageInfo& dstInfo,
                                 void* dstPixels,
                                 const SkImageInfo& srcInfo,
                                 const void* srcPixels,
                                 const SkColorSpaceXformSteps& steps) {
    auto nonPremulFlags = steps.fFlags;
    nonPremulFlags.premul = false;
    if (srcInfo.colorType() != kRGBA_F32_SkColorType || srcInfo.width() != 1 ||
        srcInfo.height() != 1 || nonPremulFlags.mask() != 0) {
        return false;
    }

    auto v = skvx::float4::Load(srcPixels);
    // Match SkRasterPipeline's NaN/Inf handling (and satisfy skvx::to_half's non-NaN precondition)
    // by falling back to the pipeline if any channel is non-finite.
    if (!skvx::isfinite(v)) {
        return false;
    }
    if (steps.fFlags.premul) {
        v *= skvx::float4(v[3], v[3], v[3], 1.f);
    }

    const SkColorType dstCT = dstInfo.colorType();
    switch (dstCT) {
        case kRGBA_8888_SkColorType:
        case kBGRA_8888_SkColorType:
        case kRGB_888x_SkColorType:
        case kBGR_888x_SkColorType: {
            if (dstCT == kBGRA_8888_SkColorType || dstCT == kBGR_888x_SkColorType) {
                v = swizzle_rb(v);
            }
            uint32_t px = Sk4f_toL32(v);
            memcpy(dstPixels, &px, sizeof(px));
            return true;
        }
        case kRGB_565_SkColorType: {
            const skvx::float4 scale(31.f, 63.f, 31.f, 1.f);
            auto u = skvx::cast<int>(skvx::pin(v * scale + 0.5f, skvx::float4(0.f), scale));
            uint16_t px = SkToU16((u[0] << 11) | (u[1] << 5) | u[2]);
            memcpy(dstPixels, &px, sizeof(px));
            return true;
        }
        case kRGBA_F16_SkColorType:
        case kRGBA_F16Norm_SkColorType:
        case kRGB_F16F16F16x_SkColorType:
            skvx::to_half(v).store(dstPixels);
            return true;
        case kRGBA_F32_SkColorType:
            v.store(dstPixels);
            return true;
        default:
            return false;
    }
}

// Default: Use the pipeline.
static void convert_with_pipeline(const SkImageInfo& dstInfo,
                                  void* dstRow,
                                  int dstStride,
                                  const SkImageInfo& srcInfo,
                                  const void* srcRow,
                                  int srcStride,
                                  const SkColorSpaceXformSteps& steps,
                                  const SkColorMatrix* srcMatrix,
                                  const SkColorMatrix* dstMatrix) {
    SkRasterPipelineContexts::MemoryCtx src = {const_cast<void*>(srcRow), srcStride},
                                        dst = {dstRow, dstStride};

    float srcRowMajor[20];
    float dstRowMajor[20];

    SkRasterPipeline_<256> pipeline;
    pipeline.appendLoad(srcInfo.colorType(), &src);
    if (srcMatrix) {
        if (srcInfo.alphaType() == kPremul_SkAlphaType) {
            pipeline.append(SkRasterPipelineOp::unpremul);
        }
        srcMatrix->getRowMajor(srcRowMajor);
        pipeline.append(SkRasterPipelineOp::matrix_4x5, srcRowMajor);
        pipeline.append(SkRasterPipelineOp::clamp_a_01);
    }
    steps.apply(&pipeline);
    if (dstMatrix) {
        dstMatrix->getRowMajor(dstRowMajor);
        pipeline.append(SkRasterPipelineOp::matrix_4x5, dstRowMajor);
        pipeline.append(SkRasterPipelineOp::clamp_a_01);
        if (dstInfo.alphaType() == kPremul_SkAlphaType) {
            pipeline.append(SkRasterPipelineOp::premul);
        }
    }
    pipeline.appendStore(dstInfo.colorType(), &dst);
    pipeline.run(0, 0, srcInfo.width(), srcInfo.height());
}

static bool convert_pixels_common(const SkImageInfo& srcInfo,
                                  const void* srcPixels,
                                  size_t srcRB,
                                  const SkColorMatrix* srcMatrix,
                                  const SkImageInfo& dstInfo,
                                  void* dstPixels,
                                  size_t dstRB,
                                  const SkColorMatrix* dstMatrix) {
    SkASSERT(dstInfo.dimensions() == srcInfo.dimensions());
    SkASSERT(SkImageInfoValidConversion(dstInfo, srcInfo));

    const size_t srcBpp = srcInfo.bytesPerPixel();
    const size_t dstBpp = dstInfo.bytesPerPixel();
    int srcStride = (int)(srcRB / srcBpp);
    int dstStride = (int)(dstRB / dstBpp);
    if ((size_t)srcStride * srcBpp != srcRB || (size_t)dstStride * dstBpp != dstRB) {
        return false;
    }

    if (srcPixels == dstPixels && srcBpp != dstBpp) {
        // In-place conversions are not supported for different pixel widths.
        return false;
    }

    SkColorSpaceXformSteps steps{srcInfo.colorSpace(),
                                 srcMatrix ? kUnpremul_SkAlphaType : srcInfo.alphaType(),
                                 dstInfo.colorSpace(),
                                 dstMatrix ? kUnpremul_SkAlphaType : dstInfo.alphaType()};

    if (!srcMatrix && !dstMatrix &&
        (rect_memcpy(dstInfo, dstPixels, dstRB, srcInfo, srcPixels, srcRB, steps) ||
         swizzle_or_premul(dstInfo, dstPixels, dstRB, srcInfo, srcPixels, srcRB, steps) ||
         convert_to_alpha8(dstInfo, dstPixels, dstRB, srcInfo, srcPixels, srcRB, steps) ||
         convert_from_f32_1x1(dstInfo, dstPixels, srcInfo, srcPixels, steps))) {
        return true;
    }

    convert_with_pipeline(dstInfo, dstPixels, dstStride,
                          srcInfo, srcPixels, srcStride,
                          steps, srcMatrix, dstMatrix);
    return true;
}

bool SkConvertPixels(const SkImageInfo& dstInfo,       void* dstPixels, size_t dstRB,
                     const SkImageInfo& srcInfo, const void* srcPixels, size_t srcRB) {
    return convert_pixels_common(srcInfo, srcPixels, srcRB, /*srcMatrix=*/nullptr,
                                 dstInfo, dstPixels, dstRB, /*dstMatrix=*/nullptr);
}

bool SkConvertPixelsWithColorMatrix(const SkPixmap& src,
                                    const SkColorMatrix* srcMatrix,
                                    const SkPixmap& dst,
                                    const SkColorMatrix* dstMatrix) {
    if (!src.addr() || !dst.writable_addr() ||
        src.dimensions() != dst.dimensions() ||
        !SkImageInfoValidConversion(dst.info(), src.info())) {
        return false;
    }
    return convert_pixels_common(src.info(), src.addr(), src.rowBytes(), srcMatrix,
                                 dst.info(), dst.writable_addr(), dst.rowBytes(), dstMatrix);
}
