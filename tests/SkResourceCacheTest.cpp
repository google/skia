/*
 * Copyright 2014 Google Inc.
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkBitmap.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkFourByteTag.h"
#include "include/core/SkImage.h"
#include "include/core/SkImageGenerator.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkMatrix.h"
#include "include/core/SkPicture.h"  // IWYU pragma: keep
#include "include/core/SkPictureRecorder.h"
#include "include/core/SkPixmap.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkSamplingOptions.h"
#include "include/core/SkSize.h"
#include "include/core/SkSpan.h"
#include "include/core/SkSurface.h"
#include "include/core/SkTiledImageUtils.h"
#include "include/core/SkTypes.h"
#include "include/core/SkYUVAInfo.h"
#include "include/core/SkYUVAPixmaps.h"
#include "include/private/SkSemaphore.h"
#include "include/private/chromium/SkDiscardableMemory.h"
#include "src/core/SkBitmapCache.h"
#include "src/core/SkCachedData.h"
#include "src/core/SkMipmap.h"
#include "src/core/SkPicturePriv.h"
#include "src/core/SkResourceCache.h"
#include "src/core/SkSynchronizedResourceCache.h"
#include "src/core/SkYUVPlanesCache.h"
#include "src/image/SkImage_Base.h"
#include "src/lazy/SkDiscardableMemoryPool.h"
#include "tests/Test.h"

#if defined(SK_GANESH)
#include "src/gpu/ResourceKey.h"
#include "src/gpu/ganesh/SkGr.h"
#endif

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <thread>
#include <utility>

////////////////////////////////////////////////////////////////////////////////////////

enum LockedState {
    kNotLocked,
    kLocked,
};

enum CachedState {
    kNotInCache,
    kInCache,
};

static void check_data(skiatest::Reporter* reporter, const SkCachedData* data,
                       int refcnt, CachedState cacheState, LockedState lockedState) {
    REPORTER_ASSERT(reporter, data->testing_only_getRefCnt() == refcnt);
    REPORTER_ASSERT(reporter, data->testing_only_isInCache() == (kInCache == cacheState));
    bool isLocked = (data->data() != nullptr);
    REPORTER_ASSERT(reporter, isLocked == (lockedState == kLocked));
}

static void test_mipmapcache(skiatest::Reporter* reporter, SkResourceCache* cache) {
    cache->purgeAll();

    SkBitmap src;
    src.allocN32Pixels(5, 5);
    src.setImmutable();
    sk_sp<SkImage> img = src.asImage();
    const auto desc = SkBitmapCacheDesc::Make(img.get());

    const SkMipmap* mipmap = SkMipmapCache::FindAndRef(desc, cache);
    REPORTER_ASSERT(reporter, nullptr == mipmap);

    mipmap = SkMipmapCache::AddAndRef(as_IB(img.get()), cache);
    REPORTER_ASSERT(reporter, mipmap);

    {
        const SkMipmap* mm = SkMipmapCache::FindAndRef(desc, cache);
        REPORTER_ASSERT(reporter, mm);
        REPORTER_ASSERT(reporter, mm == mipmap);
        mm->unref();
    }

    check_data(reporter, mipmap, 2, kInCache, kLocked);

    mipmap->unref();
    // tricky, since technically after this I'm no longer an owner, but since the cache is
    // local, I know it won't get purged behind my back
    check_data(reporter, mipmap, 1, kInCache, kNotLocked);

    // find us again
    mipmap = SkMipmapCache::FindAndRef(desc, cache);
    check_data(reporter, mipmap, 2, kInCache, kLocked);

    cache->purgeAll();
    check_data(reporter, mipmap, 1, kNotInCache, kLocked);

    mipmap->unref();
}

static void test_mipmap_notify(skiatest::Reporter* reporter, SkResourceCache* cache) {
    const int N = 3;

    std::array<SkBitmap, N> src;
    std::array<sk_sp<SkImage>, N> img;
    std::array<SkBitmapCacheDesc, N> desc;
    for (int i = 0; i < N; ++i) {
        src[i].allocN32Pixels(5, 5);
        src[i].setImmutable();
        img[i] = src[i].asImage();
        SkMipmapCache::AddAndRef(as_IB(img[i].get()), cache)->unref();
        desc[i] = SkBitmapCacheDesc::Make(img[i].get());
    }

    for (int i = 0; i < N; ++i) {
        const SkMipmap* mipmap = SkMipmapCache::FindAndRef(desc[i], cache);
        // We're always using a local cache, so we know we won't be purged by other threads
        REPORTER_ASSERT(reporter, mipmap);
        SkSafeUnref(mipmap);

        img[i].reset(); // delete the image, which *should not* remove us from the cache
        mipmap = SkMipmapCache::FindAndRef(desc[i], cache);
        REPORTER_ASSERT(reporter, mipmap);
        SkSafeUnref(mipmap);

        src[i].reset(); // delete the underlying pixelref, which *should* remove us from the cache
        mipmap = SkMipmapCache::FindAndRef(desc[i], cache);
        REPORTER_ASSERT(reporter, !mipmap);
    }
}

static SkDiscardableMemoryPool* gPool = nullptr;
static int gFactoryCalls = 0;

static SkDiscardableMemory* pool_factory(size_t bytes) {
    SkASSERT(gPool);
    gFactoryCalls++;
    return gPool->create(bytes);
}

static void testBitmapCache_discarded_bitmap(skiatest::Reporter* reporter, SkResourceCache* cache,
                                             SkResourceCache::DiscardableFactory factory) {
    test_mipmapcache(reporter, cache);
    test_mipmap_notify(reporter, cache);
}

DEF_TEST(BitmapCache_discarded_bitmap, reporter) {
    const size_t byteLimit = 100 * 1024;
    {
        SkResourceCache cache(byteLimit);
        testBitmapCache_discarded_bitmap(reporter, &cache, nullptr);
    }
    {
        sk_sp<SkDiscardableMemoryPool> pool(SkDiscardableMemoryPool::Make(byteLimit));
        gPool = pool.get();
        SkResourceCache::DiscardableFactory factory = pool_factory;
        SkResourceCache cache(factory);
        testBitmapCache_discarded_bitmap(reporter, &cache, factory);
    }
    REPORTER_ASSERT(reporter, gFactoryCalls > 0);
}

static void test_discarded_image(skiatest::Reporter* reporter, const SkMatrix& transform,
                                 sk_sp<SkImage> (*buildImage)()) {
    auto surface(SkSurfaces::Raster(SkImageInfo::MakeN32Premul(10, 10)));
    SkCanvas* canvas = surface->getCanvas();

    // SkBitmapCache is global, so other threads could be evicting our bitmaps.  Loop a few times
    // to mitigate this risk.
    const unsigned kRepeatCount = 42;
    for (unsigned i = 0; i < kRepeatCount; ++i) {
        SkAutoCanvasRestore acr(canvas, true);

        sk_sp<SkImage> image(buildImage());

        // draw the image (with a transform, to tickle different code paths) to ensure
        // any associated resources get cached
        canvas->concat(transform);
        // always use high quality to ensure caching when scaled
        canvas->drawImage(image, 0, 0, SkSamplingOptions({1.0f/3, 1.0f/3}));

        const auto desc = SkBitmapCacheDesc::Make(image.get());

        // delete the image
        image.reset(nullptr);

        // all resources should have been purged
        SkBitmap result;
        REPORTER_ASSERT(reporter, !SkBitmapCache::Find(desc, &result));
    }
}


// Verify that associated bitmap cache entries are purged on SkImage destruction.
DEF_TEST(BitmapCache_discarded_image, reporter) {
    // Cache entries associated with SkImages fall into two categories:
    //
    // 1) generated image bitmaps (managed by the image cacherator)
    // 2) scaled/resampled bitmaps (cached when HQ filters are used)
    //
    // To exercise the first cache type, we use generated/picture-backed SkImages.
    // To exercise the latter, we draw scaled bitmap images using HQ filters.

    const auto xforms = std::to_array<SkMatrix>({
            SkMatrix::Scale(1, 1),
            SkMatrix::Scale(1.7f, 0.5f),
    });

    for (size_t i = 0; i < std::size(xforms); ++i) {
        test_discarded_image(reporter, xforms[i], []() {
            auto surface(SkSurfaces::Raster(SkImageInfo::MakeN32Premul(10, 10)));
            surface->getCanvas()->clear(SK_ColorCYAN);
            return surface->makeImageSnapshot();
        });

        test_discarded_image(reporter, xforms[i], []() {
            SkPictureRecorder recorder;
            SkCanvas* canvas = recorder.beginRecording(10, 10);
            canvas->clear(SK_ColorCYAN);
            return SkImages::DeferredFromPicture(recorder.finishRecordingAsPicture(),
                                                 SkISize::Make(10, 10),
                                                 nullptr,
                                                 nullptr,
                                                 SkImages::BitDepth::kU8,
                                                 SkColorSpace::MakeSRGB());
        });
    }
}

///////////////////////////////////////////////////////////////////////////////////////////////////

static void* gTestNamespace;
static constexpr uint32_t kTestSharedIDTag = SkSetFourByteTag('t', 'e', 's', 't');

struct TestKey : SkResourceCache::Key {
    int32_t fData;

    TestKey(uint64_t sharedID, int32_t data, uint32_t sharedIDTag = kTestSharedIDTag)
            : fData(data) {
        this->init(&gTestNamespace, sharedID, sizeof(fData), sharedID ? sharedIDTag : 0);
    }
};

struct TestRec : SkResourceCache::Rec {
    enum {
        kDidInstall = 1 << 0,
    };

    TestKey fKey;
    int*    fFlags;
    bool    fCanBePurged;

    TestRec(uint64_t sharedID,
            int32_t data,
            int* flagPtr,
            uint32_t sharedIDTag = kTestSharedIDTag)
            : fKey(sharedID, data, sharedIDTag), fFlags(flagPtr) {
        fCanBePurged = false;
    }

    const Key& getKey() const override { return fKey; }
    size_t bytesUsed() const override { return 1024; /* just need a value */ }
    bool canBePurged() override { return fCanBePurged; }
    void postAddInstall(void*) override {
        *fFlags |= kDidInstall;
    }
    const char* getCategory() const override { return "test-category"; }
};

static void test_duplicate_add(SkResourceCache* cache, skiatest::Reporter* reporter,
                               bool purgable) {
    int sharedID = 1;
    int data = 0;

    int flags0 = 0, flags1 = 0;

    auto rec0 = std::make_unique<TestRec>(sharedID, data, &flags0);
    auto rec1 = std::make_unique<TestRec>(sharedID, data, &flags1);
    SkASSERT(rec0->getKey() == rec1->getKey());

    TestRec* r0 = rec0.get();   // save the bare-pointer since we will release rec0
    r0->fCanBePurged = purgable;

    REPORTER_ASSERT(reporter, !(flags0 & TestRec::kDidInstall));
    REPORTER_ASSERT(reporter, !(flags1 & TestRec::kDidInstall));

    cache->add(rec0.release(), nullptr);
    REPORTER_ASSERT(reporter, flags0 & TestRec::kDidInstall);
    REPORTER_ASSERT(reporter, !(flags1 & TestRec::kDidInstall));
    flags0 = 0; // reset the flag

    cache->add(rec1.release(), nullptr);
    if (purgable) {
        // we purged rec0, and did install rec1
        REPORTER_ASSERT(reporter, !(flags0 & TestRec::kDidInstall));
        REPORTER_ASSERT(reporter, flags1 & TestRec::kDidInstall);
    } else {
        // we re-used rec0 and did not install rec1
        REPORTER_ASSERT(reporter, flags0 & TestRec::kDidInstall);
        REPORTER_ASSERT(reporter, !(flags1 & TestRec::kDidInstall));
        r0->fCanBePurged = true;  // so we can cleanup the cache
    }
}

/*
 *  Test behavior when the same key is added more than once.
 */
DEF_TEST(ResourceCache_purge, reporter) {
    for (bool purgable : { false, true }) {
        {
            SkResourceCache cache(1024 * 1024);
            test_duplicate_add(&cache, reporter, purgable);
        }
        {
            SkResourceCache cache(SkDiscardableMemory::Create);
            test_duplicate_add(&cache, reporter, purgable);
        }
    }
}

namespace {

struct ValueRec : SkResourceCache::Rec {
    TestKey fKey;
    int fValue;

    ValueRec(const TestKey& key, int value) : fKey(key), fValue(value) {}

    const Key& getKey() const override { return fKey; }
    size_t bytesUsed() const override { return 1024; }
    const char* getCategory() const override { return "test-value"; }

    static bool Visitor(const SkResourceCache::Rec& baseRec, void* ctx) {
        *static_cast<int*>(ctx) = static_cast<const ValueRec&>(baseRec).fValue;
        return true;
    }
};

}  // namespace

DEF_TEST(SynchronizedResourceCache_findOrAdd, reporter) {
    // 1. Concurrent misses for the same key invoke createRec once and share the result.
    {
        SkSynchronizedResourceCache cache(1024 * 1024);
        TestKey key(10, 1);
        std::atomic<int> createCalls{0};
        SkSemaphore leaderStarted;
        SkSemaphore releaseLeader;

        struct Ctx {
            const TestKey& fKey;
            std::atomic<int>& fCreateCalls;
            SkSemaphore& fLeaderStarted;
            SkSemaphore& fReleaseLeader;
        } ctx{
                .fKey = key,
                .fCreateCalls = createCalls,
                .fLeaderStarted = leaderStarted,
                .fReleaseLeader = releaseLeader,
        };

        auto createRec = [](void* rawCtx) -> SkResourceCache::Rec* {
            auto* c = static_cast<Ctx*>(rawCtx);
            if (c->fCreateCalls.fetch_add(1, std::memory_order_acq_rel) == 0) {
                c->fLeaderStarted.signal();
                c->fReleaseLeader.wait();
            }
            return new ValueRec(c->fKey, 42);
        };

        constexpr int kNumThreads = 8;
        std::array<bool, kNumThreads> found{};
        std::array<int, kNumThreads> values{};
        std::atomic<int> workersReady{0};
        std::array<std::thread, kNumThreads> threads;

        threads[0] = std::thread([&]() {
            found[0] = cache.findOrAdd(key, ValueRec::Visitor, &values[0], createRec, &ctx);
        });
        leaderStarted.wait();

        for (int i = 1; i < kNumThreads; ++i) {
            threads[i] = std::thread([&, i]() {
                workersReady.fetch_add(1, std::memory_order_release);
                found[i] = cache.findOrAdd(key, ValueRec::Visitor, &values[i], createRec, &ctx);
            });
        }
        while (workersReady.load(std::memory_order_acquire) < kNumThreads - 1) {
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        releaseLeader.signal();

        for (std::thread& t : threads) {
            t.join();
        }
        REPORTER_ASSERT(reporter, createCalls.load(std::memory_order_acquire) == 1);
        for (int i = 0; i < kNumThreads; ++i) {
            REPORTER_ASSERT(reporter, found[i]);
            REPORTER_ASSERT(reporter, values[i] == 42);
        }
    }

    // 2. Concurrent misses for different keys run in parallel without blocking each other.
    {
        SkSynchronizedResourceCache cache(1024 * 1024);
        TestKey key1(20, 1);
        TestKey key2(20, 2);
        SkSemaphore key1Entered;
        SkSemaphore key2Entered;

        struct Ctx {
            const TestKey& fKey;
            int fValue;
            SkSemaphore& fMine;
            SkSemaphore& fTheirs;
        };
        Ctx ctx1{.fKey = key1, .fValue = 101, .fMine = key1Entered, .fTheirs = key2Entered};
        Ctx ctx2{.fKey = key2, .fValue = 202, .fMine = key2Entered, .fTheirs = key1Entered};

        auto createRec = [](void* rawCtx) -> SkResourceCache::Rec* {
            auto* c = static_cast<Ctx*>(rawCtx);
            c->fMine.signal();
            c->fTheirs.wait();
            return new ValueRec(c->fKey, c->fValue);
        };

        int val1 = 0, val2 = 0;
        bool ok1 = false, ok2 = false;
        std::thread t1(
                [&]() { ok1 = cache.findOrAdd(key1, ValueRec::Visitor, &val1, createRec, &ctx1); });
        std::thread t2(
                [&]() { ok2 = cache.findOrAdd(key2, ValueRec::Visitor, &val2, createRec, &ctx2); });
        t1.join();
        t2.join();
        REPORTER_ASSERT(reporter, ok1 && val1 == 101);
        REPORTER_ASSERT(reporter, ok2 && val2 == 202);
    }

    // 3. Re-entrant findOrAdd (different key and same key on the same thread) does not deadlock.
    {
        SkSynchronizedResourceCache cache(1024 * 1024);
        TestKey outerKey(30, 1);
        TestKey innerKey(30, 2);

        struct NestedCtx {
            SkSynchronizedResourceCache& fCache;
            const TestKey& fOuterKey;
            const TestKey& fInnerKey;
            int fInnerVal = 0;
        } nestedCtx{.fCache = cache, .fOuterKey = outerKey, .fInnerKey = innerKey};

        auto createOuter = [](void* rawCtx) -> SkResourceCache::Rec* {
            auto* c = static_cast<NestedCtx*>(rawCtx);
            auto createInner = [](void* keyPtr) -> SkResourceCache::Rec* {
                return new ValueRec(*static_cast<const TestKey*>(keyPtr), 7);
            };
            c->fCache.findOrAdd(c->fInnerKey,
                                ValueRec::Visitor,
                                &c->fInnerVal,
                                createInner,
                                const_cast<TestKey*>(&c->fInnerKey));
            return new ValueRec(c->fOuterKey, c->fInnerVal + 1);
        };

        int outerVal = 0;
        bool ok = cache.findOrAdd(outerKey, ValueRec::Visitor, &outerVal, createOuter, &nestedCtx);
        REPORTER_ASSERT(reporter, ok && nestedCtx.fInnerVal == 7 && outerVal == 8);

        TestKey sameKey(31, 1);
        struct SameKeyCtx {
            SkSynchronizedResourceCache& fCache;
            const TestKey& fKey;
            bool fReentered = false;
        } sameCtx{.fCache = cache, .fKey = sameKey};

        auto createSame = [](void* rawCtx) -> SkResourceCache::Rec* {
            auto* c = static_cast<SameKeyCtx*>(rawCtx);
            if (!c->fReentered) {
                c->fReentered = true;
                int nested = 0;
                auto leaf = [](void* k) -> SkResourceCache::Rec* {
                    return new ValueRec(*static_cast<const TestKey*>(k), 55);
                };
                c->fCache.findOrAdd(
                        c->fKey, ValueRec::Visitor, &nested, leaf, const_cast<TestKey*>(&c->fKey));
                return new ValueRec(c->fKey, nested);
            }
            return new ValueRec(c->fKey, 55);
        };

        int sameVal = 0;
        bool sameOk = cache.findOrAdd(sameKey, ValueRec::Visitor, &sameVal, createSame, &sameCtx);
        REPORTER_ASSERT(reporter, sameOk && sameVal == 55);
    }

    // 4. Null return from createRec propagates failure to concurrent waiters without retrying.
    {
        SkSynchronizedResourceCache cache(1024 * 1024);
        TestKey key(40, 1);
        std::atomic<int> createCalls{0};
        SkSemaphore leaderStarted;
        SkSemaphore releaseLeader;

        struct Ctx {
            std::atomic<int>& fCreateCalls;
            SkSemaphore& fLeaderStarted;
            SkSemaphore& fReleaseLeader;
        } ctx{
                .fCreateCalls = createCalls,
                .fLeaderStarted = leaderStarted,
                .fReleaseLeader = releaseLeader,
        };

        auto createRec = [](void* rawCtx) -> SkResourceCache::Rec* {
            auto* c = static_cast<Ctx*>(rawCtx);
            if (c->fCreateCalls.fetch_add(1, std::memory_order_acq_rel) == 0) {
                c->fLeaderStarted.signal();
                c->fReleaseLeader.wait();
            }
            return nullptr;
        };

        constexpr int kNumThreads = 4;
        std::array<bool, kNumThreads> found{};
        std::array<int, kNumThreads> values{};
        std::atomic<int> workersReady{0};
        std::array<std::thread, kNumThreads> threads;

        threads[0] = std::thread([&]() {
            found[0] = cache.findOrAdd(key, ValueRec::Visitor, &values[0], createRec, &ctx);
        });
        leaderStarted.wait();

        for (int i = 1; i < kNumThreads; ++i) {
            threads[i] = std::thread([&, i]() {
                workersReady.fetch_add(1, std::memory_order_release);
                found[i] = cache.findOrAdd(key, ValueRec::Visitor, &values[i], createRec, &ctx);
            });
        }
        while (workersReady.load(std::memory_order_acquire) < kNumThreads - 1) {
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        releaseLeader.signal();

        for (std::thread& t : threads) {
            t.join();
        }
        REPORTER_ASSERT(reporter, createCalls.load(std::memory_order_acquire) == 1);
        for (int i = 0; i < kNumThreads; ++i) {
            REPORTER_ASSERT(reporter, !found[i]);
        }
    }

    // 5. Even with a 0-byte cache limit, concurrent misses share the single creation safely.
    {
        SkSynchronizedResourceCache cache(size_t{0});
        TestKey key(50, 1);
        std::atomic<int> createCalls{0};
        SkSemaphore leaderStarted;
        SkSemaphore releaseLeader;

        struct Ctx {
            const TestKey& fKey;
            std::atomic<int>& fCreateCalls;
            SkSemaphore& fLeaderStarted;
            SkSemaphore& fReleaseLeader;
        } ctx{
                .fKey = key,
                .fCreateCalls = createCalls,
                .fLeaderStarted = leaderStarted,
                .fReleaseLeader = releaseLeader,
        };

        auto createRec = [](void* rawCtx) -> SkResourceCache::Rec* {
            auto* c = static_cast<Ctx*>(rawCtx);
            if (c->fCreateCalls.fetch_add(1, std::memory_order_acq_rel) == 0) {
                c->fLeaderStarted.signal();
                c->fReleaseLeader.wait();
            }
            return new ValueRec(c->fKey, 99);
        };

        constexpr int kNumThreads = 4;
        std::array<bool, kNumThreads> found{};
        std::array<int, kNumThreads> values{};
        std::atomic<int> workersReady{0};
        std::array<std::thread, kNumThreads> threads;

        threads[0] = std::thread([&]() {
            found[0] = cache.findOrAdd(key, ValueRec::Visitor, &values[0], createRec, &ctx);
        });
        leaderStarted.wait();

        for (int i = 1; i < kNumThreads; ++i) {
            threads[i] = std::thread([&, i]() {
                workersReady.fetch_add(1, std::memory_order_release);
                found[i] = cache.findOrAdd(key, ValueRec::Visitor, &values[i], createRec, &ctx);
            });
        }
        while (workersReady.load(std::memory_order_acquire) < kNumThreads - 1) {
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        releaseLeader.signal();

        for (std::thread& t : threads) {
            t.join();
        }
        REPORTER_ASSERT(reporter, createCalls.load(std::memory_order_acquire) == 1);
        for (int i = 0; i < kNumThreads; ++i) {
            REPORTER_ASSERT(reporter, found[i]);
            REPORTER_ASSERT(reporter, values[i] == 99);
        }
    }
}

namespace {
class SolidColorImageGenerator final : public SkImageGenerator {
public:
    SolidColorImageGenerator(const SkImageInfo& info, SkColor color, uint64_t uniqueID)
            : SkImageGenerator(info, uniqueID), fColor(color) {}

protected:
    bool onGetPixels(const SkImageInfo& info,
                     void* pixels,
                     size_t rowBytes,
                     const Options&) override {
        SkPixmap pm(info, pixels, rowBytes);
        pm.erase(fColor);
        return true;
    }

private:
    SkColor fColor;
};
}  // namespace

// Verify that caches and key builders distinguish 64-bit IDs that share the same lower 32 bits
// and differ only in the upper 32 bits.
DEF_TEST(ResourceCache_64BitImageIDDisambiguation, reporter) {
    constexpr uint64_t kID1 = 0x0000000100000100ULL;
    constexpr uint64_t kID2 = 0x0000000200000100ULL;
    static_assert((kID1 & 0xFFFFFFFFULL) == (kID2 & 0xFFFFFFFFULL));

    const SkImageInfo info = SkImageInfo::MakeN32Premul(8, 8);
    sk_sp<SkImage> img1 = SkImages::DeferredFromGenerator(
            std::make_unique<SolidColorImageGenerator>(info, SK_ColorRED, kID1));
    sk_sp<SkImage> img2 = SkImages::DeferredFromGenerator(
            std::make_unique<SolidColorImageGenerator>(info, SK_ColorBLUE, kID2));
    REPORTER_ASSERT(reporter, img1 && img2);
    REPORTER_ASSERT(reporter, img1->uniqueID() == kID1);
    REPORTER_ASSERT(reporter, img2->uniqueID() == kID2);

    // 1. SkBitmapCache disambiguation
    const SkBitmapCacheDesc desc1 = SkBitmapCacheDesc::Make(img1.get());
    const SkBitmapCacheDesc desc2 = SkBitmapCacheDesc::Make(img2.get());
    {
        SkBitmap bm1, bm2;
        REPORTER_ASSERT(reporter, as_IB(img1.get())->getROPixels(nullptr, &bm1));
        REPORTER_ASSERT(reporter, bm1.getColor(0, 0) == SK_ColorRED);

        // Looking up desc2 before img2 is decoded must not hit img1's cached bitmap.
        SkBitmap found;
        REPORTER_ASSERT(reporter, !SkBitmapCache::Find(desc2, &found));

        REPORTER_ASSERT(reporter, as_IB(img2.get())->getROPixels(nullptr, &bm2));
        REPORTER_ASSERT(reporter, bm2.getColor(0, 0) == SK_ColorBLUE);
        REPORTER_ASSERT(reporter, SkBitmapCache::Find(desc1, &found));
        REPORTER_ASSERT(reporter, found.getColor(0, 0) == SK_ColorRED);
        REPORTER_ASSERT(reporter, SkBitmapCache::Find(desc2, &found));
        REPORTER_ASSERT(reporter, found.getColor(0, 0) == SK_ColorBLUE);
    }

    // 2. SkMipmapCache disambiguation
    {
        SkResourceCache localCache(1024 * 1024);
        const SkMipmap* mm1 = SkMipmapCache::AddAndRef(as_IB(img1.get()), &localCache);
        REPORTER_ASSERT(reporter, mm1);
        REPORTER_ASSERT(reporter, SkMipmapCache::FindAndRef(desc2, &localCache) == nullptr);

        const SkMipmap* mm2 = SkMipmapCache::AddAndRef(as_IB(img2.get()), &localCache);
        REPORTER_ASSERT(reporter, mm2);
        REPORTER_ASSERT(reporter, mm1 != mm2);

        const SkMipmap* found1 = SkMipmapCache::FindAndRef(desc1, &localCache);
        const SkMipmap* found2 = SkMipmapCache::FindAndRef(desc2, &localCache);
        REPORTER_ASSERT(reporter, found1 == mm1);
        REPORTER_ASSERT(reporter, found2 == mm2);
        SkSafeUnref(found1);
        SkSafeUnref(found2);
        mm1->unref();
        mm2->unref();
    }

    // 3. SkYUVPlanesCache disambiguation
    {
        SkResourceCache localCache(1024 * 1024);
        SkYUVAInfo yuvaInfo({8, 8},
                            SkYUVAInfo::PlaneConfig::kY_U_V,
                            SkYUVAInfo::Subsampling::k444,
                            kJPEG_Full_SkYUVColorSpace);
        SkYUVAPixmapInfo pmInfo(yuvaInfo,
                                SkYUVAPixmapInfo::DataType::kUnorm8,
                                /*rowBytes=*/nullptr);
        sk_sp<SkCachedData> data1(SkResourceCache::NewCachedData(pmInfo.computeTotalBytes()));
        SkYUVAPixmaps pixmaps1 = SkYUVAPixmaps::FromExternalMemory(pmInfo, data1->writable_data());
        SkYUVPlanesCache::Add(kID1, data1.get(), pixmaps1, &localCache);

        SkYUVAPixmaps foundPixmaps;
        REPORTER_ASSERT(reporter,
                        SkYUVPlanesCache::FindAndRef(kID2, &foundPixmaps, &localCache) == nullptr);
        SkCachedData* found1 = SkYUVPlanesCache::FindAndRef(kID1, &foundPixmaps, &localCache);
        REPORTER_ASSERT(reporter, found1 == data1.get());
        SkSafeUnref(found1);
    }

    // 4. SkTiledImageUtils::GetImageKeyValues disambiguation
    {
        std::array<uint32_t, SkTiledImageUtils::kNumImageKeyValues> kv1{};
        std::array<uint32_t, SkTiledImageUtils::kNumImageKeyValues> kv2{};
        SkTiledImageUtils::GetImageKeyValues(img1.get(), SkSpan(kv1));
        SkTiledImageUtils::GetImageKeyValues(img2.get(), SkSpan(kv2));
        REPORTER_ASSERT(reporter, kv1 != kv2);
    }

#if defined(SK_GANESH)
    // 5. GrMakeKeyFromImageID disambiguation
    {
        skgpu::UniqueKey key1, key2;
        const SkIRect bounds = SkIRect::MakeWH(8, 8);
        GrMakeKeyFromImageID(&key1, kID1, bounds);
        GrMakeKeyFromImageID(&key2, kID2, bounds);
        REPORTER_ASSERT(reporter, !(key1 == key2));
    }
#endif
}

// Verify that 64-bit bitmap shared IDs (> UINT32_MAX) differing only in their upper 32 bits and
// picture shared IDs sharing the same numeric 64-bit ID purge independently.
DEF_TEST(ResourceCache_64BitSharedIDPurgeIsolation, reporter) {
    constexpr uint64_t kBitmapGenID1 = 0x0000000100000200ULL;
    constexpr uint64_t kBitmapGenID2 = 0x0000000200000200ULL;
    static_assert((kBitmapGenID1 & 0xFFFFFFFFULL) == (kBitmapGenID2 & 0xFFFFFFFFULL));

    int flagsBitmap1 = 0, flagsBitmap2 = 0, flagsPic = 0;
    auto recBitmap1 = std::make_unique<TestRec>(
            kBitmapGenID1, 10, &flagsBitmap1, SkBitmapCache::kResourceCacheTag);
    auto recBitmap2 = std::make_unique<TestRec>(
            kBitmapGenID2, 20, &flagsBitmap2, SkBitmapCache::kResourceCacheTag);
    auto recPic = std::make_unique<TestRec>(
            kBitmapGenID1, 30, &flagsPic, SkPicturePriv::kResourceCacheTag);
    recBitmap1->fCanBePurged = true;
    recBitmap2->fCanBePurged = true;
    recPic->fCanBePurged = true;

    const TestKey keyBitmap1 = recBitmap1->fKey;
    const TestKey keyBitmap2 = recBitmap2->fKey;
    const TestKey keyPic = recPic->fKey;

    SkResourceCache::Add(recBitmap1.release(), nullptr);
    SkResourceCache::Add(recBitmap2.release(), nullptr);
    SkResourceCache::Add(recPic.release(), nullptr);

    auto isPresent = [](const TestKey& key) {
        return SkResourceCache::Find(
                key, [](const SkResourceCache::Rec&, void*) { return true; }, nullptr);
    };

    REPORTER_ASSERT(reporter, isPresent(keyBitmap1));
    REPORTER_ASSERT(reporter, isPresent(keyBitmap2));
    REPORTER_ASSERT(reporter, isPresent(keyPic));

    // Purging kBitmapGenID1 must purge only its bitmap entry, leaving both kBitmapGenID2 (which
    // shares the lower 32 bits) and the same-ID picture entry intact.
    SkNotifyBitmapGenIDIsStale(kBitmapGenID1);
    SkResourceCache::CheckMessages();

    REPORTER_ASSERT(reporter, !isPresent(keyBitmap1));
    REPORTER_ASSERT(reporter, isPresent(keyBitmap2));
    REPORTER_ASSERT(reporter, isPresent(keyPic));

    // Purging the picture entry must leave the remaining bitmap entry intact.
    SkResourceCache::PostPurgeSharedID(kBitmapGenID1, SkPicturePriv::kResourceCacheTag);
    SkResourceCache::CheckMessages();

    REPORTER_ASSERT(reporter, !isPresent(keyPic));
    REPORTER_ASSERT(reporter, isPresent(keyBitmap2));

    SkNotifyBitmapGenIDIsStale(kBitmapGenID2);
    SkResourceCache::CheckMessages();
    REPORTER_ASSERT(reporter, !isPresent(keyBitmap2));
}
