/*
 * Copyright 2013 Google Inc.
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkAlphaType.h"
#include "include/core/SkBitmap.h"
#include "include/core/SkColor.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkColorType.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkMallocPixelRef.h"
#include "include/core/SkPixelRef.h"
#include "include/core/SkPixmap.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkScalar.h"
#include "include/core/SkTypes.h"
#include "include/private/SkDebug.h"
#include "include/private/SkFloatingPoint.h"
#include "include/private/SkMalloc.h"
#include "include/private/SkTemplates.h"
#include "include/private/SkTo.h"
#include "src/core/SkAutoPixmapStorage.h"
#include "src/core/SkColorData.h"
#include "src/core/SkConvertPixels.h"
#include "src/core/SkRandom.h"
#include "tests/Test.h"
#include "tools/ToolUtils.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <utility>

static void test_peekpixels(skiatest::Reporter* reporter) {
    const SkImageInfo info = SkImageInfo::MakeN32Premul(10, 10);

    SkPixmap pmap;
    SkBitmap bm;

    // empty should return false
    REPORTER_ASSERT(reporter, !bm.peekPixels(nullptr));
    REPORTER_ASSERT(reporter, !bm.peekPixels(&pmap));

    // no pixels should return false
    bm.setInfo(SkImageInfo::MakeN32Premul(10, 10));
    REPORTER_ASSERT(reporter, !bm.peekPixels(nullptr));
    REPORTER_ASSERT(reporter, !bm.peekPixels(&pmap));

    // real pixels should return true
    bm.allocPixels(info);
    REPORTER_ASSERT(reporter, bm.peekPixels(nullptr));
    REPORTER_ASSERT(reporter, bm.peekPixels(&pmap));
    REPORTER_ASSERT(reporter, pmap.info() == bm.info());
    REPORTER_ASSERT(reporter, pmap.addr() == bm.getPixels());
    REPORTER_ASSERT(reporter, pmap.rowBytes() == bm.rowBytes());
}

// https://code.google.com/p/chromium/issues/detail?id=446164
static void test_bigalloc(skiatest::Reporter* reporter) {
    const int width = 0x40000001;
    const int height = 0x00000096;
    const SkImageInfo info = SkImageInfo::MakeN32Premul(width, height);

    SkBitmap bm;
    REPORTER_ASSERT(reporter, !bm.tryAllocPixels(info));

    sk_sp<SkPixelRef> pr = SkMallocPixelRef::MakeAllocate(info, info.minRowBytes());
    REPORTER_ASSERT(reporter, !pr);
}

static void test_allocpixels(skiatest::Reporter* reporter) {
    const int width = 10;
    const int height = 10;
    const SkImageInfo info = SkImageInfo::MakeN32Premul(width, height);
    const size_t explicitRowBytes = info.minRowBytes() + 24;

    SkBitmap bm;
    bm.setInfo(info);
    REPORTER_ASSERT(reporter, info.minRowBytes() == bm.rowBytes());
    bm.allocPixels();
    REPORTER_ASSERT(reporter, info.minRowBytes() == bm.rowBytes());
    bm.reset();
    bm.allocPixels(info);
    REPORTER_ASSERT(reporter, info.minRowBytes() == bm.rowBytes());

    bm.setInfo(info, explicitRowBytes);
    REPORTER_ASSERT(reporter, explicitRowBytes == bm.rowBytes());
    bm.allocPixels();
    REPORTER_ASSERT(reporter, explicitRowBytes == bm.rowBytes());
    bm.reset();
    bm.allocPixels(info, explicitRowBytes);
    REPORTER_ASSERT(reporter, explicitRowBytes == bm.rowBytes());

    bm.reset();
    bm.setInfo(info, 0);
    REPORTER_ASSERT(reporter, info.minRowBytes() == bm.rowBytes());
    bm.reset();
    bm.allocPixels(info, 0);
    REPORTER_ASSERT(reporter, info.minRowBytes() == bm.rowBytes());

    bm.reset();
    bool success = bm.setInfo(info, info.minRowBytes() - 1);   // invalid for 32bit
    REPORTER_ASSERT(reporter, !success);
    REPORTER_ASSERT(reporter, bm.isNull());

    for (SkColorType ct : {
        kAlpha_8_SkColorType,
        kRGB_565_SkColorType,
        kARGB_4444_SkColorType,
        kRGBA_8888_SkColorType,
        kBGRA_8888_SkColorType,
        kRGB_888x_SkColorType,
        kBGR_888x_SkColorType,
        kRGBA_1010102_SkColorType,
        kRGB_101010x_SkColorType,
        kGray_8_SkColorType,
        kRGBA_F16Norm_SkColorType,
        kRGBA_F16_SkColorType,
        kRGBA_F32_SkColorType,
        kR8G8_unorm_SkColorType,
        kA16_unorm_SkColorType,
        kR16_unorm_SkColorType,
        kR16G16_unorm_SkColorType,
        kA16_float_SkColorType,
        kR16_float_SkColorType,
        kR16G16_float_SkColorType,
        kR16G16B16A16_unorm_SkColorType,
    }) {
        SkImageInfo imageInfo = info.makeColorType(ct);
        for (int rowBytesPadding = 1; rowBytesPadding <= 17; rowBytesPadding++) {
            bm.reset();
            success = bm.setInfo(imageInfo, imageInfo.minRowBytes() + rowBytesPadding);
            if (rowBytesPadding % imageInfo.bytesPerPixel() == 0) {
                REPORTER_ASSERT(reporter, success);
                success = bm.tryAllocPixels();
                REPORTER_ASSERT(reporter, success);
            } else {
                // Not pixel aligned.
                REPORTER_ASSERT(reporter, !success);
                REPORTER_ASSERT(reporter, bm.isNull());
            }
        }
    }
}

static void test_bigwidth(skiatest::Reporter* reporter) {
    SkBitmap bm;
    int width = 1 << 29;    // *4 will be the high-bit of 32bit int

    SkImageInfo info = SkImageInfo::MakeA8(width, 1);
    REPORTER_ASSERT(reporter, bm.setInfo(info));
    REPORTER_ASSERT(reporter, bm.setInfo(info.makeColorType(kRGB_565_SkColorType)));

    // for a 4-byte config, this width will compute a rowbytes of 0x80000000,
    // which does not fit in a int32_t. setConfig should detect this, and fail.

    // TODO: perhaps skia can relax this, and only require that rowBytes fit
    //       in a uint32_t (or larger), but for now this is the constraint.

    REPORTER_ASSERT(reporter, !bm.setInfo(info.makeColorType(kN32_SkColorType)));
}

DEF_TEST(Bitmap, reporter) {
    // Zero-sized bitmaps are allowed
    for (int width = 0; width < 2; ++width) {
        for (int height = 0; height < 2; ++height) {
            SkBitmap bm;
            bool setConf = bm.setInfo(SkImageInfo::MakeN32Premul(width, height));
            REPORTER_ASSERT(reporter, setConf);
            if (setConf) {
                bm.allocPixels();
            }
            REPORTER_ASSERT(reporter, SkToBool(width & height) != bm.empty());
        }
    }

    test_bigwidth(reporter);
    test_allocpixels(reporter);
    test_bigalloc(reporter);
    test_peekpixels(reporter);
}

DEF_TEST(Bitmap_setColorSpace, r) {
    // Make a 1x1 bitmap holding 50% gray in default colorspace.
    SkBitmap source;
    source.allocN32Pixels(1,1);
    source.eraseColor(SkColorSetARGB(0xFF, 0x80, 0x80, 0x80));

    // Readback should use the normal sRGB colorspace.
    const SkImageInfo kReadbackInfo = SkImageInfo::Make(/*width=*/1,
                                                        /*height=*/1,
                                                        kN32_SkColorType,
                                                        kOpaque_SkAlphaType,
                                                        SkColorSpace::MakeSRGB());
    // Do readback and verify that the color is gray.
    uint8_t pixelData[4];
    REPORTER_ASSERT(r, source.readPixels(kReadbackInfo,
                                         pixelData,
                                         /*dstRowBytes=*/4,
                                         /*srcX=*/0,
                                         /*srcY=*/0));
    REPORTER_ASSERT(r, pixelData[0] == 0x80);
    REPORTER_ASSERT(r, pixelData[1] == 0x80);
    REPORTER_ASSERT(r, pixelData[2] == 0x80);

    // Also check the color with getColor4f, which does not honor colorspaces.
    uint32_t colorRGBA = source.getColor4f(0, 0).toBytes_RGBA();
    REPORTER_ASSERT(r, colorRGBA == 0xFF808080, "RGBA=%08X", colorRGBA);

    // Convert the SkBitmap's colorspace to linear.
    source.setColorSpace(SkColorSpace::MakeSRGBLinear());

    // Readback again and verify that the color is interpreted differently.
    REPORTER_ASSERT(r, source.readPixels(kReadbackInfo,
                                         pixelData,
                                         /*dstRowBytes=*/4,
                                         /*srcX=*/0,
                                         /*srcY=*/0));
    REPORTER_ASSERT(r, pixelData[0] == 0xBC, "R:%02X", pixelData[0]);
    REPORTER_ASSERT(r, pixelData[1] == 0xBC, "G:%02X", pixelData[1]);
    REPORTER_ASSERT(r, pixelData[2] == 0xBC, "B:%02X", pixelData[2]);

    // Since getColor4f does not honor colorspaces, this should still contain 50% gray.
    colorRGBA = source.getColor4f(0, 0).toBytes_RGBA();
    REPORTER_ASSERT(r, colorRGBA == 0xFF808080, "RGBA=%08X", colorRGBA);
}

/**
 *  This test checks that getColor works for both swizzles.
 */
DEF_TEST(Bitmap_getColor_Swizzle, r) {
    SkBitmap source;
    source.allocN32Pixels(1,1);
    source.eraseColor(SK_ColorRED);
    SkColorType colorTypes[] = {
        kRGBA_8888_SkColorType,
        kBGRA_8888_SkColorType,
    };
    for (SkColorType ct : colorTypes) {
        SkBitmap copy;
        if (!ToolUtils::copy_to(&copy, ct, source)) {
            ERRORF(r, "SkBitmap::copy failed %d", (int)ct);
            continue;
        }
        REPORTER_ASSERT(r, source.getColor(0, 0) == copy.getColor(0, 0));
    }
}

static void test_erasecolor_premul(skiatest::Reporter* reporter, SkColorType ct, SkColor input,
                                   SkColor expected) {
  SkBitmap bm;
  bm.allocPixels(SkImageInfo::Make(1, 1, ct, kPremul_SkAlphaType));
  bm.eraseColor(input);
  INFOF(reporter, "expected: %x actual: %x\n", expected, bm.getColor(0, 0));
  REPORTER_ASSERT(reporter, bm.getColor(0, 0) == expected);
}

/**
 *  This test checks that eraseColor premultiplies the color correctly.
 */
DEF_TEST(Bitmap_eraseColor_Premul, r) {
    SkColor color = 0x80FF0080;
    test_erasecolor_premul(r, kAlpha_8_SkColorType, color, 0x80000000);
    test_erasecolor_premul(r, kRGB_565_SkColorType, color, 0xFF840042);
    test_erasecolor_premul(r, kARGB_4444_SkColorType, color, 0x88FF0080);
    test_erasecolor_premul(r, kRGBA_8888_SkColorType, color, color);
    test_erasecolor_premul(r, kBGRA_8888_SkColorType, color, color);
}

// Test that SkBitmap::ComputeOpaque() is correct for various colortypes.
DEF_TEST(Bitmap_compute_is_opaque, r) {

    for (int i = 1; i <= kLastEnum_SkColorType; ++i) {
        SkColorType ct = (SkColorType) i;
        SkBitmap bm;
        SkAlphaType at = SkColorTypeIsAlwaysOpaque(ct) ? kOpaque_SkAlphaType : kPremul_SkAlphaType;
        bm.allocPixels(SkImageInfo::Make(13, 17, ct, at));
        bm.eraseColor(SkColorSetARGB(255, 10, 20, 30));
        REPORTER_ASSERT(r, SkBitmap::ComputeIsOpaque(bm));

        bm.eraseColor(SkColorSetARGB(128, 255, 255, 255));
        bool isOpaque = SkBitmap::ComputeIsOpaque(bm);
        bool shouldBeOpaque = (at == kOpaque_SkAlphaType);
        REPORTER_ASSERT(r, isOpaque == shouldBeOpaque);
    }
}

// Test that erase+getColor round trips with RGBA_F16 pixels.
DEF_TEST(Bitmap_erase_f16_erase_getColor, r) {
    SkRandom random;
    SkPixmap pm;
    SkBitmap bm;
    bm.allocPixels(SkImageInfo::Make(1, 1, kRGBA_F16_SkColorType, kPremul_SkAlphaType));
    REPORTER_ASSERT(r, bm.peekPixels(&pm));
    for (unsigned i = 0; i < 0x100; ++i) {
        // Test all possible values of blue component.
        SkColor color1 = (SkColor)((random.nextU() & 0xFFFFFF00) | i);
        // Test all possible values of alpha component.
        SkColor color2 = (SkColor)((random.nextU() & 0x00FFFFFF) | (i << 24));
        for (SkColor color : {color1, color2}) {
            pm.erase(color);
            if (SkColorGetA(color) != 0) {
                REPORTER_ASSERT(r, color == pm.getColor(0, 0));
            } else {
                REPORTER_ASSERT(r, 0 == SkColorGetA(pm.getColor(0, 0)));
            }
        }
    }
}

// Verify that SkBitmap::erase erases in SRGB, regardless of the SkColorSpace of the
// SkBitmap.
DEF_TEST(Bitmap_erase_srgb, r) {
    SkBitmap bm;
    // Use a color spin from SRGB.
    bm.allocPixels(SkImageInfo::Make(1, 1, kN32_SkColorType, kPremul_SkAlphaType,
                                     SkColorSpace::MakeSRGB()->makeColorSpin()));
    // RED will be converted into the spun color space.
    bm.eraseColor(SK_ColorRED);
    // getColor doesn't take the color space into account, so the returned color
    // is different due to the color spin.
    REPORTER_ASSERT(r, bm.getColor(0, 0) == SK_ColorBLUE);
}

// Make sure that the bitmap remains valid when pixelref is removed.
DEF_TEST(Bitmap_clear_pixelref_keep_info, r) {
    SkBitmap bm;
    bm.allocPixels(SkImageInfo::MakeN32Premul(100,100));
    bm.setPixelRef(nullptr, 0, 0);
    SkDEBUGCODE(bm.validate();)
}

// At the time of writing, SkBitmap::erase() works when the color is zero for all formats,
// but some formats failed when the color is non-zero!
DEF_TEST(Bitmap_erase, r) {
    SkColorType colorTypes[] = {
        kRGB_565_SkColorType,
        kARGB_4444_SkColorType,
        kRGB_888x_SkColorType,
        kRGBA_8888_SkColorType,
        kBGRA_8888_SkColorType,
        kBGR_888x_SkColorType,
        kRGB_101010x_SkColorType,
        kRGBA_1010102_SkColorType,
    };

    for (SkColorType ct : colorTypes) {
        SkImageInfo info = SkImageInfo::Make(1,1, (SkColorType)ct, kPremul_SkAlphaType);

        SkBitmap bm;
        bm.allocPixels(info);

        bm.eraseColor(0x00000000);
        if (SkColorTypeIsAlwaysOpaque(ct)) {
            REPORTER_ASSERT(r, bm.getColor(0,0) == 0xff000000);
        } else {
            REPORTER_ASSERT(r, bm.getColor(0,0) == 0x00000000);
        }

        bm.eraseColor(0xaabbccdd);
        REPORTER_ASSERT(r, bm.getColor(0,0) != 0xff000000);
        REPORTER_ASSERT(r, bm.getColor(0,0) != 0x00000000);
    }
}

static void check_alphas(skiatest::Reporter* reporter, const SkBitmap& bm,
                         bool (*pred)(float expected, float actual), SkColorType ct) {
    SkASSERT(bm.width() == 16);
    SkASSERT(bm.height() == 16);

    int alpha = 0;
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x) {
            float expected = alpha / 255.0f;
            float actual = bm.getAlphaf(x, y);
            if (!pred(expected, actual)) {
                ERRORF(reporter, "%s: got %g, want %g\n",
                       ToolUtils::colortype_name(ct), actual, expected);
            }
            alpha += 1;
        }
    }
}

static bool unit_compare(float expected, float actual, float tol = 1.0f/(1<<12)) {
    SkASSERT(expected >= 0 && expected <= 1);
    SkASSERT(  actual >= 0 &&   actual <= 1);
    if (expected == 0 || expected == 1) {
        return actual == expected;
    } else {
        return SkScalarNearlyEqual(expected, actual, tol);
    }
}

static float unit_discretize(float value, float scale) {
    SkASSERT(value >= 0 && value <= 1);
    if (value == 1) {
        return 1;
    } else {
        return std::floor(value * scale + 0.5f) / scale;
    }
}

DEF_TEST(getalphaf, reporter) {
    SkImageInfo info = SkImageInfo::MakeN32Premul(16, 16);
    SkBitmap bm;
    bm.allocPixels(info);

    int alpha = 0;
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x) {
            *bm.getAddr32(x, y) = alpha++ << 24;
        }
    }

    auto nearly = [](float expected, float actual) -> bool {
        return unit_compare(expected, actual);
    };
    auto nearly4bit = [](float expected, float actual) -> bool {
        expected = unit_discretize(expected, 15);
        return unit_compare(expected, actual);
    };
    auto nearly2bit = [](float expected, float actual) -> bool {
        expected = unit_discretize(expected, 3);
        return unit_compare(expected, actual);
    };
    auto opaque = [](float expected, float actual) -> bool {
        return actual == 1.0f;
    };

    auto nearly_half = [](float expected, float actual) -> bool {
        return unit_compare(expected, actual, 1.0f/(1<<10));
    };

    const struct {
        SkColorType fColorType;
        bool (*fPred)(float, float);
    } recs[] = {
        { kRGB_565_SkColorType,            opaque },
        { kGray_8_SkColorType,             opaque },
        { kR8G8_unorm_SkColorType,         opaque },
        { kR16_unorm_SkColorType,          opaque },
        { kR16_float_SkColorType,          opaque },
        { kR16G16_unorm_SkColorType,       opaque },
        { kR16G16_float_SkColorType,       opaque },
        { kRGB_888x_SkColorType,           opaque },
        { kBGR_888x_SkColorType,           opaque },
        { kRGB_101010x_SkColorType,        opaque },
        { kRGB_F16F16F16x_SkColorType,     opaque },

        { kAlpha_8_SkColorType,            nearly },
        { kA16_unorm_SkColorType,          nearly },
        { kA16_float_SkColorType,          nearly_half },
        { kRGBA_8888_SkColorType,          nearly },
        { kBGRA_8888_SkColorType,          nearly },
        { kR16G16B16A16_unorm_SkColorType, nearly },
        { kRGBA_F16_SkColorType,           nearly_half },
        { kRGBA_F32_SkColorType,           nearly },

        { kRGBA_1010102_SkColorType,       nearly2bit },

        { kARGB_4444_SkColorType,          nearly4bit },
    };

    for (const auto& rec : recs) {
        SkBitmap tmp;
        tmp.allocPixels(bm.info().makeColorType(rec.fColorType));
        if (bm.readPixels(tmp.pixmap())) {
            check_alphas(reporter, tmp, rec.fPred, rec.fColorType);
        } else {
            SkDebugf("can't readpixels\n");
        }
    }
}

/*  computeByteSize() is documented to return 0 if height is zero, but does not
 *  special-case width==0, so computeByteSize() can return non-zero for that
 *  (since it is defined to return (height-1)*rb + ...
 *
 *  Test that allocPixels() respects this, and allocates a buffer as large as
 *  computeByteSize()... even though the bitmap is logicallly empty.
 */
DEF_TEST(bitmap_zerowidth_crbug_1103827, reporter) {
    const size_t big_rb = 1 << 16;

    struct {
        int width, height;
        size_t rowbytes, expected_size;
    } rec[] = {
        { 2, 0,     big_rb,         0 },    // zero-height means zero-size
        { 0, 2,     big_rb,    big_rb },    // zero-width is computed normally
    };

    for (const auto& r : rec) {
        auto info = SkImageInfo::Make(r.width, r.height,
                                      kRGBA_8888_SkColorType, kPremul_SkAlphaType);
        size_t size = info.computeByteSize(r.rowbytes);
        REPORTER_ASSERT(reporter, size == r.expected_size);

        SkBitmap bm;
        bm.setInfo(info, r.rowbytes);
        REPORTER_ASSERT(reporter, size == bm.computeByteSize());

        // Be sure we can actually write to that much memory. If the bitmap underallocated
        // the buffer, this should trash memory and crash (we hope).
        bm.allocPixels();
        sk_bzero(bm.getPixels(), size);
    }
}

DEF_TEST(AutoPixmapStorage_MoveAndTryAlloc, reporter) {
    const SkImageInfo info = SkImageInfo::MakeN32Premul(4, 4);

    // Move-assign over an existing allocation (frees dst's old buffer).
    SkAutoPixmapStorage dst;
    SkAutoPixmapStorage src;
    REPORTER_ASSERT(reporter, dst.tryAlloc(info));
    REPORTER_ASSERT(reporter, src.tryAlloc(info));
    const void* srcAddr = src.addr();
    dst = std::move(src);
    REPORTER_ASSERT(reporter, dst.addr() == srcAddr);
    REPORTER_ASSERT(reporter, src.addr() == nullptr);  // NOLINT(bugprone-use-after-move)
    REPORTER_ASSERT(reporter, src.isEmpty());          // NOLINT(bugprone-use-after-move)

    // Self-move preserves pixels and metadata.
    SkAutoPixmapStorage& alias = dst;
    dst = std::move(alias);
    REPORTER_ASSERT(reporter, dst.addr() == srcAddr);
    REPORTER_ASSERT(reporter, dst.dimensions() == info.dimensions());

    // Move-assigning a non-owning pixmap preserves the external address.
    uint32_t external[16] = {};
    SkAutoPixmapStorage nonOwning;
    nonOwning.reset(info, external, info.minRowBytes());
    dst = std::move(nonOwning);
    REPORTER_ASSERT(reporter, dst.addr() == external);
    REPORTER_ASSERT(reporter, nonOwning.addr() == nullptr);  // NOLINT(bugprone-use-after-move)

    // Failed tryAlloc() resets the pixmap rather than leaving a stale pointer.
    REPORTER_ASSERT(reporter, dst.tryAlloc(info));
    const SkImageInfo huge = SkImageInfo::MakeN32Premul(1 << 30, 1 << 30);
    REPORTER_ASSERT(reporter, !dst.tryAlloc(huge));
    REPORTER_ASSERT(reporter, dst.addr() == nullptr);
    REPORTER_ASSERT(reporter, dst.isEmpty());
}

DEF_TEST(Pixmap_erase_fastpath_parity, reporter) {
    static constexpr uint8_t kCanaryByte = 0xA5;
    static constexpr size_t kGuardBytes = 32;

    skia_private::AutoTMalloc<uint8_t> scratch;
    size_t scratchCap = 0;

    auto verifyErase = [&](const SkImageInfo& info,
                           const SkColor4f& color,
                           const uint8_t* expectedBytes,
                           const SkIRect* subsetPtr,
                           size_t rowPaddingBytes,
                           const char* csName,
                           const char* subsetName) {
        const size_t bpp = SkTo<size_t>(info.bytesPerPixel());
        const size_t rowSpan = SkTo<size_t>(info.width()) * bpp;
        const size_t rowBytes = rowSpan + rowPaddingBytes;
        const size_t pixmapBytes = rowBytes * SkTo<size_t>(info.height() - 1) + rowSpan;
        const size_t storageBytes = kGuardBytes + pixmapBytes + kGuardBytes;
        if (storageBytes > scratchCap) {
            scratch.reset(storageBytes);
            scratchCap = storageBytes;
        }
        uint8_t* storage = scratch.get();
        std::memset(storage, kCanaryByte, storageBytes);

        SkPixmap pixmap(info, storage + kGuardBytes, rowBytes);
        if (!pixmap.erase(color, subsetPtr)) {
            ERRORF(reporter,
                   "erase() failed: ct=%s at=%d cs=%s subset=%s",
                   ToolUtils::colortype_name(info.colorType()),
                   static_cast<int>(info.alphaType()),
                   csName,
                   subsetName);
            return;
        }

        SkIRect erased = pixmap.bounds();
        if (subsetPtr) {
            REPORTER_ASSERT(reporter, erased.intersect(*subsetPtr));
        }

        for (size_t guardIdx = 0; guardIdx < kGuardBytes; ++guardIdx) {
            if (storage[guardIdx] != kCanaryByte ||
                storage[kGuardBytes + pixmapBytes + guardIdx] != kCanaryByte) {
                ERRORF(reporter,
                       "guard canary clobbered: ct=%s at=%d cs=%s subset=%s",
                       ToolUtils::colortype_name(info.colorType()),
                       static_cast<int>(info.alphaType()),
                       csName,
                       subsetName);
                return;
            }
        }

        for (int y = 0; y < info.height(); ++y) {
            const uint8_t* rowPtr = storage + kGuardBytes + SkTo<size_t>(y) * rowBytes;
            for (int x = 0; x < info.width(); ++x) {
                const uint8_t* pxPtr = rowPtr + SkTo<size_t>(x) * bpp;
                if (erased.contains(x, y)) {
                    if (std::memcmp(pxPtr, expectedBytes, bpp) != 0) {
                        ERRORF(reporter,
                               "pixel mismatch at (%d,%d): ct=%s at=%d cs=%s subset=%s",
                               x,
                               y,
                               ToolUtils::colortype_name(info.colorType()),
                               static_cast<int>(info.alphaType()),
                               csName,
                               subsetName);
                        return;
                    }
                } else {
                    for (size_t byteIdx = 0; byteIdx < bpp; ++byteIdx) {
                        if (pxPtr[byteIdx] != kCanaryByte) {
                            ERRORF(reporter,
                                   "outside-subset byte clobbered at (%d,%d): ct=%s cs=%s "
                                   "subset=%s",
                                   x,
                                   y,
                                   ToolUtils::colortype_name(info.colorType()),
                                   csName,
                                   subsetName);
                            return;
                        }
                    }
                }
            }
            if (y + 1 < info.height()) {
                for (size_t padIdx = 0; padIdx < rowPaddingBytes; ++padIdx) {
                    if (rowPtr[rowSpan + padIdx] != kCanaryByte) {
                        ERRORF(reporter,
                               "row padding clobbered at y=%d: ct=%s cs=%s subset=%s",
                               y,
                               ToolUtils::colortype_name(info.colorType()),
                               csName,
                               subsetName);
                        return;
                    }
                }
            }
        }
    };

    struct NamedColorSpace {
        const char* fName;
        sk_sp<SkColorSpace> fColorSpace;
    };
    const NamedColorSpace colorSpaces[] = {
            {"null", nullptr},
            {"p3", SkColorSpace::MakeRGB(SkNamedTransferFn::kSRGB, SkNamedGamut::kDisplayP3)},
    };
    const SkColor4f testColors[] = {
            {0.0f, 0.0f, 0.0f, 0.0f},
            {-0.0f, -0.0f, -0.0f, -0.0f},
            {1.0f, 1.0f, 1.0f, 0.5f},  // premul produces uniform 0x80 on 8888
            {1.0f, 1.0f, 1.0f, 1.0f},
            {0.2f, 0.4f, 0.6f, 1.0f},
            {1.5f, -0.5f, 0.25f, 0.75f},
    };
    struct SubsetCase {
        const char* fName;
        bool fUseSubset;
        SkIRect fSubset;
        size_t fRowPaddingBytes;
    };
    static constexpr SubsetCase kSubsetCases[] = {
            {.fName = "full_tight", .fUseSubset = false, .fSubset = {}, .fRowPaddingBytes = 0},
            {.fName = "full_padded", .fUseSubset = false, .fSubset = {}, .fRowPaddingBytes = 16},
            {.fName = "band_tight",
             .fUseSubset = true,
             .fSubset = SkIRect::MakeLTRB(0, 1, 7, 4),
             .fRowPaddingBytes = 0},
            {.fName = "interior_padded",
             .fUseSubset = true,
             .fSubset = SkIRect::MakeLTRB(2, 1, 6, 4),
             .fRowPaddingBytes = 16},
            {.fName = "single_row_padded",
             .fUseSubset = true,
             .fSubset = SkIRect::MakeXYWH(1, 2, 4, 1),
             .fRowPaddingBytes = 16},
            {.fName = "partial_oob",
             .fUseSubset = true,
             .fSubset = SkIRect::MakeLTRB(-2, 1, 5, 8),
             .fRowPaddingBytes = 16},
            {.fName = "single_px",
             .fUseSubset = true,
             .fSubset = SkIRect::MakeXYWH(3, 2, 1, 1),
             .fRowPaddingBytes = 0},
    };
    static constexpr SkAlphaType kAlphaTypes[] = {
            kPremul_SkAlphaType,
            kOpaque_SkAlphaType,
            kUnpremul_SkAlphaType,
    };
    const SkImageInfo srcInfo =
            SkImageInfo::Make(1, 1, kRGBA_F32_SkColorType, kPremul_SkAlphaType, nullptr);

    for (int ctIdx = 1; ctIdx <= kLastEnum_SkColorType; ++ctIdx) {
        const SkColorType colorType = static_cast<SkColorType>(ctIdx);
        for (SkAlphaType alphaType : kAlphaTypes) {
            for (const NamedColorSpace& namedCS : colorSpaces) {
                const SkImageInfo dst1x1 =
                        SkImageInfo::Make(1, 1, colorType, alphaType, namedCS.fColorSpace);
                const SkImageInfo info =
                        SkImageInfo::Make(7, 5, colorType, alphaType, namedCS.fColorSpace);
                for (const SkColor4f& color : testColors) {
                    const SkPMColor4f premulColor = color.premul();
                    uint64_t expectedPixel[2] = {};
                    REPORTER_ASSERT(reporter,
                                    SkConvertPixels(dst1x1,
                                                    expectedPixel,
                                                    sizeof(expectedPixel),
                                                    srcInfo,
                                                    &premulColor,
                                                    sizeof(premulColor)));
                    const uint8_t* expectedBytes = reinterpret_cast<const uint8_t*>(expectedPixel);
                    for (const SubsetCase& subsetCase : kSubsetCases) {
                        const SkIRect* subsetPtr =
                                subsetCase.fUseSubset ? &subsetCase.fSubset : nullptr;
                        verifyErase(info,
                                    color,
                                    expectedBytes,
                                    subsetPtr,
                                    subsetCase.fRowPaddingBytes,
                                    namedCS.fName,
                                    subsetCase.fName);
                    }
                }
            }
        }
    }

    // Disjoint subset and kUnknown_SkColorType must return false without touching pixels.
    {
        uint32_t pixels[4] = {0xA5A5A5A5, 0xA5A5A5A5, 0xA5A5A5A5, 0xA5A5A5A5};
        SkPixmap validPixmap(SkImageInfo::MakeN32Premul(2, 2), pixels, 2 * sizeof(uint32_t));
        const SkIRect disjoint = SkIRect::MakeXYWH(10, 10, 2, 2);
        REPORTER_ASSERT(reporter, !validPixmap.erase(SkColors::kTransparent, &disjoint));
        for (uint32_t px : pixels) {
            REPORTER_ASSERT(reporter, px == 0xA5A5A5A5);
        }

        SkPixmap unknownPixmap(
                SkImageInfo::Make(2, 2, kUnknown_SkColorType, kPremul_SkAlphaType), pixels, 8);
        REPORTER_ASSERT(reporter, !unknownPixmap.erase(SkColors::kTransparent));
        for (uint32_t px : pixels) {
            REPORTER_ASSERT(reporter, px == 0xA5A5A5A5);
        }
    }

    // Exercise large tight and padded buffers for both uniform (memset) and non-uniform (memsetT).
    const SkImageInfo largeInfo =
            SkImageInfo::Make(300, 300, kRGBA_8888_SkColorType, kPremul_SkAlphaType);
    const SkColor4f largeColors[] = {SkColors::kTransparent, {0.2f, 0.4f, 0.6f, 1.0f}};
    for (const SkColor4f& color : largeColors) {
        const SkPMColor4f premulColor = color.premul();
        uint64_t expectedPixel[2] = {};
        REPORTER_ASSERT(reporter,
                        SkConvertPixels(largeInfo.makeWH(1, 1),
                                        expectedPixel,
                                        sizeof(expectedPixel),
                                        srcInfo,
                                        &premulColor,
                                        sizeof(premulColor)));
        const uint8_t* expectedBytes = reinterpret_cast<const uint8_t*>(expectedPixel);
        for (size_t padBytes : {size_t{0}, size_t{64}}) {
            verifyErase(
                    largeInfo, color, expectedBytes, nullptr, padBytes, "null", "large_300x300");
        }
    }
}
