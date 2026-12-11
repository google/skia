 /*
  * Copyright 2016 Google Inc.
  *
  * Use of this source code is governed by a BSD-style license that can be
  * found in the LICENSE file.
  */

#include "include/core/SkAlphaType.h"
#include "include/core/SkBitmap.h"
#include "include/core/SkBlendMode.h"
#include "include/core/SkColor.h"
#include "include/core/SkColorFilter.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkColorType.h"
#include "include/core/SkGraphics.h"
#include "include/core/SkImage.h"
#include "include/core/SkImageFilter.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkMatrix.h"
#include "include/core/SkPoint.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkSurfaceProps.h"
#include "include/core/SkTypes.h"
#include "include/effects/SkImageFilters.h"
#include "include/private/SkDebug.h"
#include "include/private/gpu/ganesh/GrTypesPriv.h"
#include "src/core/SkChecksum.h"
#include "src/core/SkImageFilterCache.h"
#include "src/core/SkImageFilterTypes.h"
#include "src/core/SkSpecialImage.h"
#include "src/core/SkUtils.h"
#include "tests/CtsEnforcement.h"
#include "tests/Test.h"

#if defined(SK_GANESH)
#include "include/gpu/ganesh/GrBackendSurface.h"
#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/ganesh/GrTypes.h"
#include "include/gpu/ganesh/SkImageGanesh.h"
#include "src/gpu/ganesh/GrColorInfo.h"  // IWYU pragma: keep
#include "src/gpu/ganesh/GrDirectContextPriv.h"
#include "src/gpu/ganesh/GrSurfaceProxy.h"
#include "src/gpu/ganesh/GrSurfaceProxyView.h"
#include "src/gpu/ganesh/GrTexture.h"
#include "src/gpu/ganesh/SkGr.h"
#include "src/gpu/ganesh/image/GrMippedBitmap.h"
#include "src/gpu/ganesh/image/SkSpecialImage_Ganesh.h"
#endif

#include <cstddef>
#include <cstdint>
#include <tuple>
#include <utility>

 class GrRecordingContext;
 struct GrContextOptions;

 static const int kSmallerSize = 10;
 static const int kPad = 3;
 static const int kFullSize = kSmallerSize + 2 * kPad;

 static SkBitmap create_bm() {
     SkImageInfo ii =
             SkImageInfo::Make(kFullSize, kFullSize, kRGBA_8888_SkColorType, kPremul_SkAlphaType);

     SkBitmap bm;
     bm.allocPixels(ii);
     bm.eraseColor(SK_ColorTRANSPARENT);
     bm.setImmutable();
     return bm;
 }

static sk_sp<SkImageFilter> make_filter() {
    sk_sp<SkColorFilter> filter(SkColorFilters::Blend(SK_ColorBLUE, SkBlendMode::kSrcIn));
    return SkImageFilters::ColorFilter(std::move(filter), nullptr, nullptr);
}

// Ensure the cache can return a cached image
static void test_find_existing(skiatest::Reporter* reporter,
                               const sk_sp<SkSpecialImage>& image,
                               const sk_sp<SkSpecialImage>& subset) {
    static const size_t kCacheSize = 1000000;
    sk_sp<SkImageFilterCache> cache(SkImageFilterCache::Create(kCacheSize));

    SkIRect clip = SkIRect::MakeWH(100, 100);
    SkImageFilterCacheKey key1(0, SkMatrix::I(), clip, image->uniqueID(), image->subset());
    SkImageFilterCacheKey key2(0, SkMatrix::I(), clip, subset->uniqueID(), subset->subset());

    SkIPoint offset = SkIPoint::Make(3, 4);
    auto filter = make_filter();
    cache->set(key1, filter.get(), skif::FilterResult(image, skif::LayerSpace<SkIPoint>(offset)));

    skif::FilterResult foundImage;
    REPORTER_ASSERT(reporter, cache->get(key1, &foundImage));
    REPORTER_ASSERT(reporter,
            SkIRect::MakeXYWH(offset.fX, offset.fY, image->width(), image->height()) ==
            SkIRect(foundImage.layerBounds()));

    REPORTER_ASSERT(reporter, !cache->get(key2, &foundImage));
}

// If either id is different or the clip or the matrix are different the
// cached image won't be found. Even if it is caching the same bitmap.
static void test_dont_find_if_diff_key(skiatest::Reporter* reporter,
                                       const sk_sp<SkSpecialImage>& image,
                                       const sk_sp<SkSpecialImage>& subset) {
    static const size_t kCacheSize = 1000000;
    sk_sp<SkImageFilterCache> cache(SkImageFilterCache::Create(kCacheSize));

    SkIRect clip1 = SkIRect::MakeWH(100, 100);
    SkIRect clip2 = SkIRect::MakeWH(200, 200);
    SkImageFilterCacheKey key0(0, SkMatrix::I(), clip1, image->uniqueID(), image->subset());
    SkImageFilterCacheKey key1(1, SkMatrix::I(), clip1, image->uniqueID(), image->subset());
    SkImageFilterCacheKey key2(1ULL << 32, SkMatrix::I(), clip1,
                               image->uniqueID(), image->subset());
    SkImageFilterCacheKey key3(0, SkMatrix::Translate(5, 5), clip1,
                               image->uniqueID(), image->subset());
    SkImageFilterCacheKey key4(0, SkMatrix::I(), clip2, image->uniqueID(), image->subset());
    SkImageFilterCacheKey key5(0, SkMatrix::I(), clip1, subset->uniqueID(), subset->subset());

    SkIPoint offset = SkIPoint::Make(3, 4);
    auto filter = make_filter();
    cache->set(key0, filter.get(), skif::FilterResult(image, skif::LayerSpace<SkIPoint>(offset)));

    skif::FilterResult foundImage;
    REPORTER_ASSERT(reporter, !cache->get(key1, &foundImage));
    REPORTER_ASSERT(reporter, !cache->get(key2, &foundImage));
    REPORTER_ASSERT(reporter, !cache->get(key3, &foundImage));
    REPORTER_ASSERT(reporter, !cache->get(key4, &foundImage));
    REPORTER_ASSERT(reporter, !cache->get(key5, &foundImage));
}

// Test purging when the max cache size is exceeded
static void test_internal_purge(skiatest::Reporter* reporter, const sk_sp<SkSpecialImage>& image) {
    SkASSERT(image->getSize());
    const size_t kCacheSize = image->getSize() + 10;
    sk_sp<SkImageFilterCache> cache(SkImageFilterCache::Create(kCacheSize));

    SkIRect clip = SkIRect::MakeWH(100, 100);
    SkImageFilterCacheKey key1(0, SkMatrix::I(), clip, image->uniqueID(), image->subset());
    SkImageFilterCacheKey key2(1, SkMatrix::I(), clip, image->uniqueID(), image->subset());

    SkIPoint offset = SkIPoint::Make(3, 4);
    auto filter1 = make_filter();
    cache->set(key1, filter1.get(), skif::FilterResult(image, skif::LayerSpace<SkIPoint>(offset)));

    skif::FilterResult foundImage;
    REPORTER_ASSERT(reporter, cache->get(key1, &foundImage));

    // This should knock the first one out of the cache
    auto filter2 = make_filter();
    cache->set(key2, filter2.get(),
               skif::FilterResult(image, skif::LayerSpace<SkIPoint>(offset)));

    REPORTER_ASSERT(reporter, cache->get(key2, &foundImage));
    REPORTER_ASSERT(reporter, !cache->get(key1, &foundImage));
}

// Exercise the purgeByKey and purge methods
static void test_explicit_purging(skiatest::Reporter* reporter,
                                  const sk_sp<SkSpecialImage>& image,
                                  const sk_sp<SkSpecialImage>& subset) {
    static const size_t kCacheSize = 1000000;
    sk_sp<SkImageFilterCache> cache(SkImageFilterCache::Create(kCacheSize));

    SkIRect clip = SkIRect::MakeWH(100, 100);
    SkImageFilterCacheKey key1(0, SkMatrix::I(), clip, image->uniqueID(), image->subset());
    SkImageFilterCacheKey key2(1, SkMatrix::I(), clip, subset->uniqueID(), image->subset());

    SkIPoint offset = SkIPoint::Make(3, 4);
    auto filter1 = make_filter();
    auto filter2 = make_filter();
    cache->set(key1, filter1.get(),
               skif::FilterResult(image, skif::LayerSpace<SkIPoint>(offset)));
    cache->set(key2, filter2.get(),
               skif::FilterResult(image, skif::LayerSpace<SkIPoint>(offset)));
    SkDEBUGCODE(REPORTER_ASSERT(reporter, 2 == cache->count());)

    skif::FilterResult foundImage;
    REPORTER_ASSERT(reporter, cache->get(key1, &foundImage));
    REPORTER_ASSERT(reporter, cache->get(key2, &foundImage));

    cache->purgeByImageFilter(filter1.get());
    SkDEBUGCODE(REPORTER_ASSERT(reporter, 1 == cache->count());)

    REPORTER_ASSERT(reporter, !cache->get(key1, &foundImage));
    REPORTER_ASSERT(reporter, cache->get(key2, &foundImage));

    cache->purge();
    SkDEBUGCODE(REPORTER_ASSERT(reporter, 0 == cache->count());)

    REPORTER_ASSERT(reporter, !cache->get(key1, &foundImage));
    REPORTER_ASSERT(reporter, !cache->get(key2, &foundImage));
}

DEF_TEST(ImageFilterCache_RasterBacked, reporter) {
    SkBitmap srcBM = create_bm();

    const SkIRect& full = SkIRect::MakeWH(kFullSize, kFullSize);

    sk_sp<SkSpecialImage> fullImg(SkSpecialImages::MakeFromRaster(full, srcBM, SkSurfaceProps()));

    const SkIRect& subset = SkIRect::MakeXYWH(kPad, kPad, kSmallerSize, kSmallerSize);

    sk_sp<SkSpecialImage> subsetImg(
            SkSpecialImages::MakeFromRaster(subset, srcBM, SkSurfaceProps()));

    test_find_existing(reporter, fullImg, subsetImg);
    test_dont_find_if_diff_key(reporter, fullImg, subsetImg);
    test_internal_purge(reporter, fullImg);
    test_explicit_purging(reporter, fullImg, subsetImg);
}


// Shared test code for both the raster and gpu-backed image cases
static void test_image_backed(skiatest::Reporter* reporter,
                              GrRecordingContext* rContext,
                              const sk_sp<SkImage>& srcImage) {
    const SkIRect& full = SkIRect::MakeWH(kFullSize, kFullSize);

    sk_sp<SkSpecialImage> fullImg;
#if defined(SK_GANESH)
    if (rContext) {
        fullImg = SkSpecialImages::MakeFromTextureImage(rContext, full, srcImage, {});
    } else
#endif
    {
        fullImg = SkSpecialImages::MakeFromRaster(full, srcImage, {});
    }

    const SkIRect& subset = SkIRect::MakeXYWH(kPad, kPad, kSmallerSize, kSmallerSize);

    sk_sp<SkSpecialImage> subsetImg;
#if defined(SK_GANESH)
    if (rContext) {
        subsetImg = SkSpecialImages::MakeFromTextureImage(rContext, subset, srcImage, {});
    } else
#endif
    {
        subsetImg = SkSpecialImages::MakeFromRaster(subset, srcImage, {});
    }

    test_find_existing(reporter, fullImg, subsetImg);
    test_dont_find_if_diff_key(reporter, fullImg, subsetImg);
    test_internal_purge(reporter, fullImg);
    test_explicit_purging(reporter, fullImg, subsetImg);
}

DEF_TEST(ImageFilterCache_ImageBackedRaster, reporter) {
    SkBitmap srcBM = create_bm();

    sk_sp<SkImage> srcImage(srcBM.asImage());

    test_image_backed(reporter, nullptr, srcImage);
}

#if defined(SK_GANESH)
static GrSurfaceProxyView create_proxy_view(GrRecordingContext* rContext) {
    SkBitmap srcBM = create_bm();
    return std::get<0>(GrMakeUncachedBitmapProxyView(rContext, GrMippedBitmap(srcBM)));
}

DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(ImageFilterCache_ImageBackedGPU,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNever) {
    auto dContext = ctxInfo.directContext();

    GrSurfaceProxyView srcView = create_proxy_view(dContext);
    if (!srcView.proxy()) {
        return;
    }

    if (!srcView.proxy()->instantiate(dContext->priv().resourceProvider())) {
        return;
    }
    GrTexture* tex = srcView.proxy()->peekTexture();

    GrBackendTexture backendTex = tex->getBackendTexture();

    GrSurfaceOrigin texOrigin = kTopLeft_GrSurfaceOrigin;
    sk_sp<SkImage> srcImage(SkImages::BorrowTextureFrom(dContext,
                                                        backendTex,
                                                        texOrigin,
                                                        kRGBA_8888_SkColorType,
                                                        kPremul_SkAlphaType,
                                                        nullptr,
                                                        nullptr,
                                                        nullptr));
    if (!srcImage) {
        return;
    }

    GrSurfaceOrigin readBackOrigin;
    GrBackendTexture readBackBackendTex;
    bool ok = SkImages::GetBackendTextureFromImage(
            srcImage, &readBackBackendTex, false, &readBackOrigin);
    REPORTER_ASSERT(reporter, ok);
    if (!GrBackendTexture::TestingOnly_Equals(readBackBackendTex, backendTex)) {
        ERRORF(reporter, "backend mismatch\n");
    }
    REPORTER_ASSERT(reporter, GrBackendTexture::TestingOnly_Equals(readBackBackendTex, backendTex));

    if (readBackOrigin != texOrigin) {
        ERRORF(reporter, "origin mismatch %d %d\n", readBackOrigin, texOrigin);
    }
    REPORTER_ASSERT(reporter, readBackOrigin == texOrigin);

    test_image_backed(reporter, dContext, srcImage);
}

DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(ImageFilterCache_GPUBacked,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNever) {
    auto dContext = ctxInfo.directContext();

    GrSurfaceProxyView srcView = create_proxy_view(dContext);
    if (!srcView.proxy()) {
        return;
    }

    const SkIRect& full = SkIRect::MakeWH(kFullSize, kFullSize);

    sk_sp<SkSpecialImage> fullImg(SkSpecialImages::MakeDeferredFromGpu(
            dContext,
            full,
            kNeedNewImageUniqueID_SpecialImage,
            srcView,
            {GrColorType::kRGBA_8888, kPremul_SkAlphaType, nullptr},
            SkSurfaceProps()));

    const SkIRect& subset = SkIRect::MakeXYWH(kPad, kPad, kSmallerSize, kSmallerSize);

    sk_sp<SkSpecialImage> subsetImg(SkSpecialImages::MakeDeferredFromGpu(
            dContext,
            subset,
            kNeedNewImageUniqueID_SpecialImage,
            std::move(srcView),
            {GrColorType::kRGBA_8888, kPremul_SkAlphaType, nullptr},
            SkSurfaceProps()));

    test_find_existing(reporter, fullImg, subsetImg);
    test_dont_find_if_diff_key(reporter, fullImg, subsetImg);
    test_internal_purge(reporter, fullImg);
    test_explicit_purging(reporter, fullImg, subsetImg);
}
#endif

DEF_SERIAL_TEST(PurgeImageFilterCache, r) {
    auto cache = SkImageFilterCache::Get(SkImageFilterCache::CreateIfNecessary::kNo);
    if (cache) {
        // This test verifies that Get(false) does not create the cache, but
        // another test has already created it, so there is nothing to test.
        return;
    }

    // This method calls SkImageFilter_Base::PurgeCache(), which is private.
    SkGraphics::PurgeResourceCache();
    cache = SkImageFilterCache::Get(SkImageFilterCache::CreateIfNecessary::kNo);

    // PurgeCache should not have created it.
    REPORTER_ASSERT(r, !cache);

    {
        cache = SkImageFilterCache::Get(SkImageFilterCache::CreateIfNecessary::kYes);
        REPORTER_ASSERT(r, cache);
    }
}

DEF_TEST(ImageFilterCache_64BitUniqueID, reporter) {
    static const size_t kCacheSize = 1000000;
    sk_sp<SkImageFilterCache> cache(SkImageFilterCache::Create(kCacheSize));

    SkBitmap bm = create_bm();
    const SkIRect full = SkIRect::MakeWH(kFullSize, kFullSize);
    sk_sp<SkSpecialImage> img1(SkSpecialImages::MakeFromRaster(full, bm, SkSurfaceProps()));
    sk_sp<SkSpecialImage> img2(SkSpecialImages::MakeFromRaster(full, bm, SkSurfaceProps()));

    constexpr uint64_t kBaseId = 42;
    constexpr uint64_t kUpperBitDiffId = kBaseId + (1ULL << 32);

    SkIRect clip = SkIRect::MakeWH(100, 100);
    SkImageFilterCacheKey key1(kBaseId, SkMatrix::I(), clip, img1->uniqueID(), img1->subset());
    SkImageFilterCacheKey key2(
            kUpperBitDiffId, SkMatrix::I(), clip, img1->uniqueID(), img1->subset());

    REPORTER_ASSERT(reporter, key1 == key1);
    REPORTER_ASSERT(reporter, key2 == key2);
    REPORTER_ASSERT(reporter, !(key1 == key2));

    auto filter1 = make_filter();
    auto filter2 = make_filter();
    SkIPoint offset1 = SkIPoint::Make(1, 2);
    SkIPoint offset2 = SkIPoint::Make(5, 6);

    cache->set(key1, filter1.get(), skif::FilterResult(img1, skif::LayerSpace<SkIPoint>(offset1)));

    skif::FilterResult found;
    REPORTER_ASSERT(reporter, cache->get(key1, &found));
    REPORTER_ASSERT(reporter, found.image() == img1.get());
    REPORTER_ASSERT(reporter, !cache->get(key2, &found));

    cache->set(key2, filter2.get(), skif::FilterResult(img2, skif::LayerSpace<SkIPoint>(offset2)));
    SkDEBUGCODE(REPORTER_ASSERT(reporter, 2 == cache->count());)

    REPORTER_ASSERT(reporter, cache->get(key1, &found));
    REPORTER_ASSERT(reporter, found.image() == img1.get());
    REPORTER_ASSERT(reporter, cache->get(key2, &found));
    REPORTER_ASSERT(reporter, found.image() == img2.get());

    // Also verify that keys with identical filter uniqueIDs but srcGenIDs differing only in the
    // upper 32 bits do not collide.
    constexpr uint64_t kSrcGenId1 = 0x0000000100000200ULL;
    constexpr uint64_t kSrcGenId2 = 0x0000000200000200ULL;
    SkImageFilterCacheKey srcKey1(kBaseId, SkMatrix::I(), clip, kSrcGenId1, img1->subset());
    SkImageFilterCacheKey srcKey2(kBaseId, SkMatrix::I(), clip, kSrcGenId2, img1->subset());
    REPORTER_ASSERT(reporter, !(srcKey1 == srcKey2));

    cache->set(
            srcKey1, filter1.get(), skif::FilterResult(img1, skif::LayerSpace<SkIPoint>(offset1)));
    REPORTER_ASSERT(reporter, cache->get(srcKey1, &found));
    REPORTER_ASSERT(reporter, found.image() == img1.get());
    REPORTER_ASSERT(reporter, !cache->get(srcKey2, &found));
}

DEF_TEST(ImageFilterCache_BitwiseKeyEquality, reporter) {
    const SkIRect clip = SkIRect::MakeLTRB(0, 1, 4, 5);
    const SkIRect emptySubset = SkIRect::MakeWH(0, 0);
    auto makeTxMatrix = [](uint32_t txBits) {
        return SkMatrix::Translate(sk_bit_cast<float>(txBits), 1.0f);
    };

    SkImageFilterCacheKey sameA(2, SkMatrix::Translate(2.0f, 1.0f), clip, 0, emptySubset);
    SkImageFilterCacheKey sameB(2, SkMatrix::Translate(2.0f, 1.0f), clip, 0, emptySubset);
    REPORTER_ASSERT(reporter, sameA == sameB);
    REPORTER_ASSERT(reporter,
                    SkChecksum::Hash32(&sameA, sizeof(sameA)) ==
                    SkChecksum::Hash32(&sameB, sizeof(sameB)));

    // +0.0f and -0.0f are numerically equal in SkMatrix::operator==, but have different bit
    // representations and hashes, so cache key equality must distinguish them.
    SkImageFilterCacheKey posZero(2, makeTxMatrix(0x00000000u), clip, 0, emptySubset);
    SkImageFilterCacheKey negZero(2, makeTxMatrix(0x80000000u), clip, 0, emptySubset);
    REPORTER_ASSERT(reporter,
                    SkChecksum::Hash32(&posZero, sizeof(posZero)) !=
                    SkChecksum::Hash32(&negZero, sizeof(negZero)));
    REPORTER_ASSERT(reporter, !(posZero == negZero));

    // preScale(0, 0) on a skew matrix leaves kAffine_Mask | kScale_Mask set in fTypeMask,
    // whereas Scale(0, 0) only sets kScale_Mask. Even though all 9 floats are numerically equal,
    // their fTypeMask bytes and hashes differ, so operator== must return false.
    SkMatrix skewThenZero = SkMatrix::Skew(1.0f, 1.0f);
    skewThenZero.getType();
    skewThenZero.preScale(0.0f, 0.0f);
    SkImageFilterCacheKey skewZeroKey(2, skewThenZero, clip, 0, emptySubset);
    SkImageFilterCacheKey scaleZeroKey(2, SkMatrix::Scale(0.0f, 0.0f), clip, 0, emptySubset);
    REPORTER_ASSERT(reporter,
                    SkChecksum::Hash32(&skewZeroKey, sizeof(skewZeroKey)) !=
                    SkChecksum::Hash32(&scaleZeroKey, sizeof(scaleZeroKey)));
    REPORTER_ASSERT(reporter, !(skewZeroKey == scaleZeroKey));

    // Two distinct subnormal translations chosen to produce the exact same 32-bit wyhash.
    constexpr uint32_t kTxBitsA = 0x00017a63u;
    constexpr uint32_t kTxBitsB = 0x00023d50u;
    SkImageFilterCacheKey subA(2, makeTxMatrix(kTxBitsA), clip, 0, emptySubset);
    SkImageFilterCacheKey subB(2, makeTxMatrix(kTxBitsB), clip, 0, emptySubset);
    REPORTER_ASSERT(reporter,
                    SkChecksum::Hash32(&subA, sizeof(subA)) ==
                    SkChecksum::Hash32(&subB, sizeof(subB)));
    REPORTER_ASSERT(reporter, !(subA == subB));
    REPORTER_ASSERT(reporter, !(subA == posZero));

    // Verify colliding keys coexist and evict the exact LRU entry when probe order (subB then subA)
    // and LRU order (subA at tail) differ.
    SkBitmap bm = create_bm();
    const SkIRect full = SkIRect::MakeWH(kFullSize, kFullSize);
    sk_sp<SkSpecialImage> imgA(SkSpecialImages::MakeFromRaster(full, bm, SkSurfaceProps()));
    sk_sp<SkSpecialImage> imgB(SkSpecialImages::MakeFromRaster(full, bm, SkSurfaceProps()));
    sk_sp<SkSpecialImage> imgC(SkSpecialImages::MakeFromRaster(full, bm, SkSurfaceProps()));
    REPORTER_ASSERT(reporter, imgA && imgB && imgC);

    sk_sp<SkImageFilterCache> cache(SkImageFilterCache::Create(2 * imgA->getSize()));
    auto filter = make_filter();
    const SkIPoint offset = SkIPoint::Make(0, 0);

    cache->set(subB, filter.get(), skif::FilterResult(imgB, skif::LayerSpace<SkIPoint>(offset)));
    cache->set(subA, filter.get(), skif::FilterResult(imgA, skif::LayerSpace<SkIPoint>(offset)));

    skif::FilterResult found;
    REPORTER_ASSERT(reporter, cache->get(subB, &found));
    REPORTER_ASSERT(reporter, found.image() == imgB.get());

    cache->set(posZero, filter.get(), skif::FilterResult(imgC, skif::LayerSpace<SkIPoint>(offset)));
    SkDEBUGCODE(REPORTER_ASSERT(reporter, 2 == cache->count());)
    REPORTER_ASSERT(reporter, !cache->get(subA, &found));
    REPORTER_ASSERT(reporter, cache->get(subB, &found));
    REPORTER_ASSERT(reporter, found.image() == imgB.get());
    REPORTER_ASSERT(reporter, cache->get(posZero, &found));
    REPORTER_ASSERT(reporter, found.image() == imgC.get());

    cache->purgeByImageFilter(filter.get());
    SkDEBUGCODE(REPORTER_ASSERT(reporter, 0 == cache->count());)
}
