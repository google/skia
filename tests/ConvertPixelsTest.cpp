/*
 * Copyright 2026 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkAlphaType.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkColorType.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkPixmap.h"
#include "include/core/SkSize.h"
#include "include/core/SkSurface.h"
#include "include/effects/SkColorMatrix.h"
#include "include/private/chromium/SkConvertPixelsWithColorMatrix.h"
#include "src/core/SkAutoPixmapStorage.h"
#include "src/core/SkConvertPixels.h"
#include "tests/Test.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

DEF_TEST(ConvertPixels_in_place, r) {
    static constexpr SkISize kTestSize = { 256, 256 };
    static constexpr SkColorType gTestCTs[] = {
        kAlpha_8_SkColorType,
        kRGB_565_SkColorType,
        kARGB_4444_SkColorType,
        kRGBA_8888_SkColorType,
        kBGRA_8888_SkColorType,
        kRGBA_1010102_SkColorType,
        kBGRA_1010102_SkColorType,
        kGray_8_SkColorType,
        kRGBA_F16Norm_SkColorType,
        kRGBA_F16_SkColorType,
        kRGBA_F32_SkColorType,
    };

    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(kTestSize));
    surface->getCanvas()->drawColor(SK_ColorGREEN);
    auto image = surface->makeImageSnapshot();

    for (const auto& srcCT :gTestCTs) {
        const auto srcInfo = SkImageInfo::Make(kTestSize, srcCT, kPremul_SkAlphaType);
        SkAutoPixmapStorage pm;
        pm.alloc(srcInfo);
        REPORTER_ASSERT(r, image->readPixels(nullptr, pm, 0, 0));

        for (const auto& dstCT : gTestCTs) {
            const auto dstInfo = SkImageInfo::Make(kTestSize, dstCT, kPremul_SkAlphaType);
            // Expected to succeed iff bpp matches.
            const bool should_succeed = srcInfo.bytesPerPixel() == dstInfo.bytesPerPixel();
            REPORTER_ASSERT(r, SkConvertPixels(dstInfo, pm.writable_addr(), dstInfo.minRowBytes(),
                                               srcInfo, pm.addr()         , srcInfo.minRowBytes())
                                    == should_succeed);
        }
    }
}

DEF_TEST(ConvertPixelsWithColorMatrix, r) {
    auto nearly_equal = [](float a, float b, float tol = 1e-4f) {
        return std::fabs(a - b) <= tol;
    };

    // 1. Test applying srcMatrix and dstMatrix to unpremul pixels when src and dst are premul.
    {
        const auto infoPremul =
                SkImageInfo::Make(1, 1, kRGBA_F32_SkColorType, kPremul_SkAlphaType);
        const auto infoUnpremul =
                SkImageInfo::Make(1, 1, kRGBA_F32_SkColorType, kUnpremul_SkAlphaType);

        // Source pixel has unpremul (0.2, 0.4, 0.6, 0.5) -> premul (0.1, 0.2, 0.3, 0.5).
        SkColor4f srcPixel = {0.1f, 0.2f, 0.3f, 0.5f};
        SkColor4f dstPixel = {0.f, 0.f, 0.f, 0.f};
        SkPixmap srcPm(infoPremul, &srcPixel, sizeof(SkColor4f));
        SkPixmap dstPm(infoPremul, &dstPixel, sizeof(SkColor4f));

        // Matrix adds (0.1, 0.2, 0.3, 0.0) to unpremul channels.
        // If applied to unpremul (0.2, 0.4, 0.6, 0.5), result is unpremul (0.3, 0.6, 0.9, 0.5),
        // which premultiplies to (0.15, 0.30, 0.45, 0.5).
        SkColorMatrix translate;
        translate.postTranslate(0.1f, 0.2f, 0.3f, 0.0f);

        REPORTER_ASSERT(r, SkConvertPixelsWithColorMatrix(srcPm, &translate, dstPm, nullptr));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fR, 0.15f));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fG, 0.30f));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fB, 0.45f));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fA, 0.50f));

        // Same with dstMatrix only.
        dstPixel = {0.f, 0.f, 0.f, 0.f};
        REPORTER_ASSERT(r, SkConvertPixelsWithColorMatrix(srcPm, nullptr, dstPm, &translate));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fR, 0.15f));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fG, 0.30f));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fB, 0.45f));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fA, 0.50f));

        // Output to unpremul dst should not premultiply.
        SkPixmap dstUnpremulPm(infoUnpremul, &dstPixel, sizeof(SkColor4f));
        REPORTER_ASSERT(r,
                        SkConvertPixelsWithColorMatrix(srcPm, &translate, dstUnpremulPm, nullptr));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fR, 0.30f));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fG, 0.60f));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fB, 0.90f));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fA, 0.50f));
    }

    // 2. Test order of operations: unpremul -> srcMatrix -> CS xform -> dstMatrix -> premul,
    // and verify unclamped intermediate/output values.
    {
        auto srcCS = SkColorSpace::MakeSRGBLinear();
        auto dstCS = SkColorSpace::MakeRGB({2.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f},
                                           SkNamedGamut::kSRGB);
        const auto srcInfo =
                SkImageInfo::Make(1, 1, kRGBA_F32_SkColorType, kPremul_SkAlphaType, srcCS);
        const auto dstInfo =
                SkImageInfo::Make(1, 1, kRGBA_F32_SkColorType, kPremul_SkAlphaType, dstCS);

        // Start with premul (0.25, 0.0, 0.0, 0.5) -> unpremul (0.5, 0.0, 0.0, 0.5).
        SkColor4f srcPixel = {0.25f, 0.0f, 0.0f, 0.5f};
        SkColor4f dstPixel = {0.f, 0.f, 0.f, 0.f};
        SkPixmap srcPm(srcInfo, &srcPixel, sizeof(SkColor4f));
        SkPixmap dstPm(dstInfo, &dstPixel, sizeof(SkColor4f));

        // srcMatrix adds 0.5 to R -> unpremul linear R becomes 1.0, G becomes 4.0 (unclamped > 1).
        SkColorMatrix srcMatrix;
        srcMatrix.postTranslate(0.5f, 4.0f, 0.0f, 0.0f);

        // CS xform applies invTF (gamma 1/2 = sqrt) -> unpremul dst R = 1.0, G = sqrt(4.0) = 2.0.
        // dstMatrix scales R by 2.0 and G by 0.25 -> unpremul dst R = 2.0, G = 0.5.
        SkColorMatrix dstMatrix;
        dstMatrix.setScale(2.0f, 0.25f, 1.0f, 1.0f);

        // Finally premul by A = 0.5 -> premul dst R = 1.0, G = 0.25, B = 0.0, A = 0.5.
        REPORTER_ASSERT(r,
                        SkConvertPixelsWithColorMatrix(srcPm, &srcMatrix, dstPm, &dstMatrix));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fR, 1.0f));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fG, 0.25f));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fB, 0.0f));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fA, 0.5f));

        // Also test srcMatrix only with CS xform (ensuring no double unpremul/premul):
        // unpremul (0.5, 0, 0, 0.5) -> srcMatrix (1.0, 4.0, 0, 0.5) -> invTF (1.0, 2.0, 0, 0.5)
        // -> premul (0.5, 1.0, 0, 0.5).
        dstPixel = {0.f, 0.f, 0.f, 0.f};
        REPORTER_ASSERT(r, SkConvertPixelsWithColorMatrix(srcPm, &srcMatrix, dstPm, nullptr));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fR, 0.5f));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fG, 1.0f));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fB, 0.0f));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fA, 0.5f));

        // And dstMatrix only with CS xform (ensuring no double unpremul/premul):
        // unpremul (0.5, 0, 0, 0.5) -> invTF (sqrt(0.5), 0, 0, 0.5)
        // -> dstMatrix (2 * sqrt(0.5), 0, 0, 0.5) -> premul (sqrt(0.5), 0, 0, 0.5).
        dstPixel = {0.f, 0.f, 0.f, 0.f};
        REPORTER_ASSERT(r, SkConvertPixelsWithColorMatrix(srcPm, nullptr, dstPm, &dstMatrix));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fR, std::sqrt(0.5f)));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fG, 0.0f));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fB, 0.0f));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fA, 0.5f));
    }

    // 3. Test that alpha is clamped to [0, 1] after each matrix while RGB remains unclamped.
    {
        const auto infoPremul =
                SkImageInfo::Make(1, 1, kRGBA_F32_SkColorType, kPremul_SkAlphaType);
        SkColor4f srcPixel = {0.5f, 0.5f, 0.5f, 1.0f};
        SkColor4f dstPixel = {0.f, 0.f, 0.f, 0.f};
        SkPixmap srcPm(infoPremul, &srcPixel, sizeof(SkColor4f));
        SkPixmap dstPm(infoPremul, &dstPixel, sizeof(SkColor4f));

        // Push RGB above 1 / below 0, and push alpha above 1.
        SkColorMatrix overAlpha;
        overAlpha.postTranslate(1.5f, -1.0f, 0.0f, 2.0f);
        REPORTER_ASSERT(r, SkConvertPixelsWithColorMatrix(srcPm, &overAlpha, dstPm, nullptr));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fR, 2.0f));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fG, -0.5f));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fB, 0.5f));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fA, 1.0f));

        // Push alpha below 0 in dstMatrix; premul with clamped alpha (0) should zero RGB.
        SkColorMatrix underAlpha;
        underAlpha.postTranslate(1.5f, -1.0f, 0.0f, -2.0f);
        REPORTER_ASSERT(r, SkConvertPixelsWithColorMatrix(srcPm, nullptr, dstPm, &underAlpha));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fR, 0.0f));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fG, 0.0f));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fB, 0.0f));
        REPORTER_ASSERT(r, nearly_equal(dstPixel.fA, 0.0f));
    }

    // 3. Test validation failure cases.
    {
        SkColor4f pixel = {0.f, 0.f, 0.f, 1.f};
        SkPixmap validPm(SkImageInfo::Make(2, 2, kRGBA_F32_SkColorType, kPremul_SkAlphaType),
                         &pixel,
                         2 * sizeof(SkColor4f));
        SkPixmap diffDimPm(SkImageInfo::Make(1, 2, kRGBA_F32_SkColorType, kPremul_SkAlphaType),
                           &pixel,
                           sizeof(SkColor4f));
        SkPixmap nullPm(SkImageInfo::Make(2, 2, kRGBA_F32_SkColorType, kPremul_SkAlphaType),
                        nullptr,
                        2 * sizeof(SkColor4f));
        SkColorMatrix m;
        REPORTER_ASSERT(r, !SkConvertPixelsWithColorMatrix(validPm, &m, diffDimPm, nullptr));
        REPORTER_ASSERT(r, !SkConvertPixelsWithColorMatrix(nullPm, &m, validPm, nullptr));
        REPORTER_ASSERT(r, !SkConvertPixelsWithColorMatrix(validPm, &m, nullPm, nullptr));
    }
}

DEF_TEST(ConvertPixels_float_to_alpha8_clamping, r) {
    const float kInf = std::numeric_limits<float>::infinity();
    const float kNaN = std::numeric_limits<float>::quiet_NaN();
    const auto dstInfo = SkImageInfo::Make(1, 1, kAlpha_8_SkColorType, kPremul_SkAlphaType);

    struct F32Case {
        float alpha;
        uint8_t expected;
    };
    const F32Case kF32Cases[] = {
            {kNaN,  0},
            {-kInf, 0},
            {-0.5f, 0},
            {0.0f,  0},
            {0.5f,  127},
            {1.0f,  255},
            {1.5f,  255},
            {kInf,  255},
    };
    const auto srcF32 = SkImageInfo::Make(1, 1, kRGBA_F32_SkColorType, kPremul_SkAlphaType);
    for (const auto& tc : kF32Cases) {
        const SkColor4f px = {0.25f, 0.5f, 0.75f, tc.alpha};
        uint8_t got = 0xA5;
        REPORTER_ASSERT(r, SkConvertPixels(dstInfo, &got, 1, srcF32, &px, sizeof(px)));
        REPORTER_ASSERT(r, got == tc.expected, "F32 alpha=%g got=%u expected=%u",
                        tc.alpha, got, tc.expected);
    }

    struct F16Case {
        uint16_t halfBits;
        uint8_t expected;
    };
    static constexpr F16Case kF16Cases[] = {
            {0x7e00, 0},    // NaN
            {0xfc00, 0},    // -Inf
            {0xb800, 0},    // -0.5
            {0x0000, 0},    // 0.0
            {0x3800, 127},  // 0.5
            {0x3c00, 255},  // 1.0
            {0x3e00, 255},  // 1.5
            {0x7c00, 255},  // +Inf
    };
    for (SkColorType ct : {kRGBA_F16_SkColorType, kRGBA_F16Norm_SkColorType}) {
        const auto srcF16 = SkImageInfo::Make(1, 1, ct, kPremul_SkAlphaType);
        for (const auto& tc : kF16Cases) {
            const uint16_t px[4] = {0, 0, 0, tc.halfBits};
            uint8_t got = 0xA5;
            REPORTER_ASSERT(r, SkConvertPixels(dstInfo, &got, 1, srcF16, px, sizeof(px)));
            REPORTER_ASSERT(r, got == tc.expected, "F16 ct=%d bits=0x%04x got=%u expected=%u",
                            ct, tc.halfBits, got, tc.expected);
        }
    }

    const auto srcA16 = SkImageInfo::Make(1, 1, kA16_float_SkColorType, kPremul_SkAlphaType);
    for (const auto& tc : kF16Cases) {
        uint8_t got = 0xA5;
        REPORTER_ASSERT(r,
                        SkConvertPixels(dstInfo, &got, 1, srcA16, &tc.halfBits, sizeof(uint16_t)));
        REPORTER_ASSERT(r, got == tc.expected, "A16_float bits=0x%04x got=%u expected=%u",
                        tc.halfBits, got, tc.expected);
    }
}

DEF_TEST(ConvertPixels_f32_1x1_parity, r) {
    // Part 1: Direct expected-value assertions on the 1x1 F32 fast path (independent of whether
    // SkRasterPipeline uses round-half-up or truncating to_half on a given CPU target).
    {
        const auto srcPm = SkImageInfo::Make(1, 1, kRGBA_F32_SkColorType, kPremul_SkAlphaType);
        const auto srcUm = SkImageInfo::Make(1, 1, kRGBA_F32_SkColorType, kUnpremul_SkAlphaType);

        // Round-half-up ties (matching Sk4f_toL32) for 8888 / BGRA / 888x / BGR_888x.
        const SkColor4f ties8888 = {126.5f / 255.f, 127.5f / 255.f, 0.5f / 255.f, 1.5f / 255.f};
        auto checkBytes4 = [&](SkColorType ct, uint8_t e0, uint8_t e1, uint8_t e2, int e3) {
            uint8_t got[16];
            std::memset(got, 0xA5, sizeof(got));
            const auto dst = SkImageInfo::Make(1, 1, ct, kPremul_SkAlphaType);
            REPORTER_ASSERT(
                    r, SkConvertPixels(dst, got, sizeof(got), srcPm, &ties8888, sizeof(ties8888)));
            REPORTER_ASSERT(r, got[0] == e0 && got[1] == e1 && got[2] == e2);
            if (e3 >= 0) {
                REPORTER_ASSERT(r, got[3] == e3);
            }
            for (size_t i = 4; i < sizeof(got); ++i) {
                REPORTER_ASSERT(r, got[i] == 0xA5);
            }
        };
        checkBytes4(kRGBA_8888_SkColorType, 127, 128, 1, 2);
        checkBytes4(kBGRA_8888_SkColorType, 1, 128, 127, 2);
        checkBytes4(kRGB_888x_SkColorType, 127, 128, 1, -1);
        checkBytes4(kBGR_888x_SkColorType, 1, 128, 127, -1);

        // Round-half-up ties (consistent with Sk4f_toL32) for RGB_565.
        const SkColor4f ties565 = {2.5f / 31.f, 4.5f / 63.f, 3.5f / 31.f, 1.0f};
        uint16_t got565 = 0;
        const auto dst565 = SkImageInfo::Make(1, 1, kRGB_565_SkColorType, kOpaque_SkAlphaType);
        REPORTER_ASSERT(
                r,
                SkConvertPixels(dst565, &got565, sizeof(got565), srcPm, &ties565, sizeof(ties565)));
        REPORTER_ASSERT(r, got565 == ((3u << 11) | (5u << 5) | 4u));

        // IEEE-754 half-float encoding (-0.0f, RNE, subnormal, overflow to +Inf).
        const SkColor4f f16In = {-0.0f, 126.5f / 255.f, 1e-7f, 65520.f};
        uint16_t gotF16[4] = {};
        for (SkColorType ct :
             {kRGBA_F16_SkColorType, kRGBA_F16Norm_SkColorType, kRGB_F16F16F16x_SkColorType}) {
            const auto dst = SkImageInfo::Make(1, 1, ct, kPremul_SkAlphaType);
            REPORTER_ASSERT(
                    r, SkConvertPixels(dst, gotF16, sizeof(gotF16), srcPm, &f16In, sizeof(f16In)));
            REPORTER_ASSERT(r, gotF16[0] == 0x8000 && gotF16[1] == 0x37f0 && gotF16[2] == 0x0002);
            if (ct != kRGB_F16F16F16x_SkColorType) {
                REPORTER_ASSERT(r, gotF16[3] == 0x7c00);
            }
        }

        // Premul overflow (finite * finite -> +/-Inf) must saturate cleanly without NaN.
        const SkColor4f bigUm = {1e30f, -1e30f, 0.0f, 1e30f};
        {
            uint8_t got8[4] = {};
            const auto dst = SkImageInfo::Make(1, 1, kRGBA_8888_SkColorType, kPremul_SkAlphaType);
            REPORTER_ASSERT(r,
                            SkConvertPixels(dst, got8, sizeof(got8), srcUm, &bigUm, sizeof(bigUm)));
            REPORTER_ASSERT(r, got8[0] == 255 && got8[1] == 0 && got8[2] == 0 && got8[3] == 255);
        }
        {
            uint16_t gotBig565 = 0;
            const auto dst = SkImageInfo::Make(1, 1, kRGB_565_SkColorType, kOpaque_SkAlphaType);
            REPORTER_ASSERT(
                    r,
                    SkConvertPixels(
                            dst, &gotBig565, sizeof(gotBig565), srcUm, &bigUm, sizeof(bigUm)));
            REPORTER_ASSERT(r, gotBig565 == (31u << 11));
        }
        {
            uint16_t gotH[4] = {};
            const auto dst = SkImageInfo::Make(1, 1, kRGBA_F16_SkColorType, kPremul_SkAlphaType);
            REPORTER_ASSERT(r,
                            SkConvertPixels(dst, gotH, sizeof(gotH), srcUm, &bigUm, sizeof(bigUm)));
            REPORTER_ASSERT(r,
                            gotH[0] == 0x7c00 && gotH[1] == 0xfc00 && gotH[2] == 0x0000 &&
                                    gotH[3] == 0x7c00);
        }
        {
            float gotF[4] = {};
            const auto dst = SkImageInfo::Make(1, 1, kRGBA_F32_SkColorType, kPremul_SkAlphaType);
            REPORTER_ASSERT(r,
                            SkConvertPixels(dst, gotF, sizeof(gotF), srcUm, &bigUm, sizeof(bigUm)));
            REPORTER_ASSERT(r,
                            std::isinf(gotF[0]) && gotF[0] > 0 && std::isinf(gotF[1]) &&
                                    gotF[1] < 0 && gotF[2] == 0.0f && gotF[3] == 1e30f);
        }

        // Zero rowBytes and unaligned src/dst pointers.
        {
            alignas(16) uint8_t srcBuf[sizeof(SkColor4f) + 1] = {};
            alignas(16) uint8_t dstBuf[sizeof(uint32_t) + 1] = {};
            const SkColor4f c = {0.25f, 0.5f, 0.75f, 1.0f};
            std::memcpy(srcBuf + 1, &c, sizeof(c));
            const auto dst = SkImageInfo::Make(1, 1, kRGBA_8888_SkColorType, kPremul_SkAlphaType);
            REPORTER_ASSERT(r, SkConvertPixels(dst, dstBuf + 1, 0, srcPm, srcBuf + 1, 0));
            REPORTER_ASSERT(
                    r, dstBuf[1] == 64 && dstBuf[2] == 128 && dstBuf[3] == 191 && dstBuf[4] == 255);
        }

        // In-place F32 -> F32 with Unpremul -> Premul (fast path) and with CS xform (fallback).
        for (const sk_sp<SkColorSpace>& dstCS :
             {sk_sp<SkColorSpace>(nullptr),
              SkColorSpace::MakeRGB(SkNamedTransferFn::kSRGB, SkNamedGamut::kDisplayP3)}) {
            const auto dstInfo =
                    SkImageInfo::Make(1, 1, kRGBA_F32_SkColorType, kPremul_SkAlphaType, dstCS);
            SkColor4f inPlace = {0.25f, 0.5f, 0.75f, 0.5f};
            SkColor4f outOfPlace = {};
            const SkColor4f srcCopy = inPlace;
            REPORTER_ASSERT(
                    r,
                    SkConvertPixels(
                            dstInfo, &inPlace, sizeof(inPlace), srcUm, &inPlace, sizeof(inPlace)));
            REPORTER_ASSERT(r,
                            SkConvertPixels(dstInfo,
                                            &outOfPlace,
                                            sizeof(outOfPlace),
                                            srcUm,
                                            &srcCopy,
                                            sizeof(srcCopy)));
            REPORTER_ASSERT(r, std::memcmp(&inPlace, &outOfPlace, sizeof(inPlace)) == 0);
        }
    }

    // Part 2: Strict bit-exact 1x1 vs 2x1 (SkRasterPipeline oracle) parity across all fast-path
    // and representative fallback color types, alpha types, and color-space pairs. Inputs are
    // exact dyadics/extremes so both RNE and round-half-up / portable to_half agree bit-for-bit.
    static constexpr SkColorType kDstTypes[] = {
            kRGBA_8888_SkColorType,
            kBGRA_8888_SkColorType,
            kRGB_888x_SkColorType,
            kBGR_888x_SkColorType,
            kRGB_565_SkColorType,
            kRGBA_F16_SkColorType,
            kRGBA_F16Norm_SkColorType,
            kRGB_F16F16F16x_SkColorType,
            kRGBA_F32_SkColorType,
            kAlpha_8_SkColorType,
            kRGBA_1010102_SkColorType,
            kSRGBA_8888_SkColorType,
    };
    static constexpr SkAlphaType kAlphaTypes[] = {
            kPremul_SkAlphaType,
            kUnpremul_SkAlphaType,
            kOpaque_SkAlphaType,
    };

    const float kInf = std::numeric_limits<float>::infinity();
    const float kNaN = std::numeric_limits<float>::quiet_NaN();
    const SkColor4f kColors[] = {
            {0.0f, 0.0f, 0.0f, 0.0f},
            {1.0f, 1.0f, 1.0f, 1.0f},
            {0.25f, 0.5f, 0.75f, 0.5f},
            {0.25f, 0.5f, 0.75f, 0.0f},
            {-0.5f, 1.5f, 0.125f, 0.5f},
            {kInf, -kInf, 0.0f, 1.0f},
            {kNaN, 0.5f, 0.25f, 1.0f},
            {0.5f, 0.5f, 0.5f, kNaN},
    };

    const auto srgb = SkColorSpace::MakeSRGB();
    const auto linear = SkColorSpace::MakeSRGBLinear();
    const auto linearP3 =
            SkColorSpace::MakeRGB(SkNamedTransferFn::kLinear, SkNamedGamut::kDisplayP3);
    struct CSPair {
        sk_sp<SkColorSpace> src;
        sk_sp<SkColorSpace> dst;
    };
    const CSPair kCSPairs[] = {
            {nullptr, nullptr},
            {nullptr, linear},
            {linear, srgb},
            {linear, linearP3},
    };

    for (SkColorType dstCT : kDstTypes) {
        const size_t bpp = SkColorTypeBytesPerPixel(dstCT);
        size_t compareBytes = bpp;
        if (dstCT == kRGB_888x_SkColorType || dstCT == kBGR_888x_SkColorType) {
            compareBytes = 3;
        } else if (dstCT == kRGB_F16F16F16x_SkColorType) {
            compareBytes = 6;
        }
        for (SkAlphaType srcAT : kAlphaTypes) {
            for (SkAlphaType dstAT : kAlphaTypes) {
                for (const CSPair& cs : kCSPairs) {
                    const auto src1 = SkImageInfo::Make(1, 1, kRGBA_F32_SkColorType, srcAT, cs.src);
                    const auto dst1 = SkImageInfo::Make(1, 1, dstCT, dstAT, cs.dst);
                    const auto src2 = src1.makeWH(2, 1);
                    const auto dst2 = dst1.makeWH(2, 1);

                    for (const SkColor4f& c : kColors) {
                        const SkColor4f srcBuf2[2] = {c, c};
                        uint8_t got[16];
                        uint8_t ref[32];
                        std::memset(got, 0xA5, sizeof(got));
                        std::memset(ref, 0x5A, sizeof(ref));

                        bool ok1 = SkConvertPixels(dst1, got, bpp, src1, &c, sizeof(c));
                        bool ok2 =
                                SkConvertPixels(dst2, ref, bpp * 2, src2, srcBuf2, sizeof(srcBuf2));
                        REPORTER_ASSERT(r, ok1 == ok2);
                        if (!ok1) {
                            continue;
                        }

                        for (size_t i = bpp; i < sizeof(got); ++i) {
                            REPORTER_ASSERT(r, got[i] == 0xA5);
                        }
                        if (std::memcmp(got, ref, compareBytes) != 0) {
                            ERRORF(r,
                                   "Mismatch ct=%d srcAT=%d dstAT=%d c=(%g,%g,%g,%g)",
                                   dstCT,
                                   srcAT,
                                   dstAT,
                                   c.fR,
                                   c.fG,
                                   c.fB,
                                   c.fA);
                        }
                    }
                }
            }
        }
    }
}
