/*
 * Copyright 2024 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#ifndef SkTypeface_proxy_DEFINED
#define SkTypeface_proxy_DEFINED
#include "include/core/SkData.h"
#include "include/core/SkFontArguments.h"
#include "include/core/SkFontScanner.h"
#include "include/core/SkFourByteTag.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkStream.h"
#include "include/core/SkString.h"
#include "include/core/SkTypes.h"
#include "include/private/SkMutex.h"
#include "include/private/SkOnce.h"
#include "include/private/SkTArray.h"
#include "include/private/SkThreadAnnotations.h"
#include "src/core/SkScalerContext.h"

#include <string.h>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

class SkTypeface_proxy;
class SkScalerContext_proxy : public SkScalerContext {
public:
    SkScalerContext_proxy(std::unique_ptr<SkScalerContext> realScalerContext,
                          SkTypeface_proxy& proxyTypeface,
                          const SkScalerContextEffects& effects,
                          const SkDescriptor* desc);

    ~SkScalerContext_proxy() override = default;
protected:
    SkScalerContext::GlyphMetrics generateMetrics(const SkGlyph&, SkArenaAlloc* alloc) override;
    void generateImage(const SkGlyph& glyph, void* imageBuffer) override;
    std::optional<GeneratedPath> generatePath(const SkGlyph&) override;
    sk_sp<SkDrawable> generateDrawable(const SkGlyph& glyph) override;
    void generateFontMetrics(SkFontMetrics* metrics) override;
private:
    std::unique_ptr<SkScalerContext> fRealScalerContext;
};

class SkTypeface_proxy : public SkTypeface {
public:
    /**
     * Compact, thread-safe sorted set of covered Unicode scalar ranges cached
     * lazily per (path, collectionIndex) after a face's first fallback miss so
     * repeated lookups skip opening or re-parsing unrealized font files.
     */
    class UnicodeCoverage : public SkNVRefCnt<UnicodeCoverage> {
    public:
        static constexpr SkFourByteTag kFontationsFactoryId = SkSetFourByteTag('f', 'n', 't', 'a');
        static constexpr SkFourByteTag kFreeTypeFactoryId = SkSetFourByteTag('f', 'r', 'e', 'e');

        struct Range {
            uint32_t first;
            uint32_t last;
        };

        explicit UnicodeCoverage(std::vector<Range> ranges) : fRanges(std::move(ranges)) {}

        bool contains(SkUnichar character) const;

        static sk_sp<const UnicodeCoverage> ExtractFromTypeface(
                const SkTypeface& typeface,
                SkFourByteTag scannerFactoryId);

    private:
        std::vector<Range> fRanges;
    };

    /**
     * Shares a backing font file mapping and cached Unicode coverage by path
     * across sibling lazy SkTypeface_proxy instances (such as multiple faces
     * inside a .ttc collection or multiple variable instances of one file).
     * While unrealized, fallback probes use temporary mappings; once any
     * sibling face is realized, the shared SkData mapping is pinned here so
     * subsequent siblings reuse it without re-opening or re-mapping the file.
     * Thread-safe.
     */
    class SharedLazyStream : public SkNVRefCnt<SharedLazyStream> {
    public:
        explicit SharedLazyStream(SkString path) : fPath(std::move(path)) {
            SkASSERT(!fPath.isEmpty());
        }

        const SkString& path() const { return fPath; }

        sk_sp<SkData> findData();
        void pinData(sk_sp<SkData> data);
        sk_sp<const UnicodeCoverage> findCoverage(int collectionIndex);
        void cacheCoverage(int collectionIndex, sk_sp<const UnicodeCoverage> coverage);

    private:
        const SkString fPath;
        SkMutex fMutex;
        sk_sp<SkData> fData SK_GUARDED_BY(fMutex);
        std::vector<std::pair<int, sk_sp<const UnicodeCoverage>>> fCoverages SK_GUARDED_BY(fMutex);
    };

    struct LazyDescriptor {
        sk_sp<SharedLazyStream> stream;
        int collectionIndex = 0;
        skia_private::STArray<4, SkFontArguments::VariationPosition::Coordinate, true>
                variationPosition;
        std::shared_ptr<const SkFontScanner> scanner;
    };

    /**
     * Stack-local pin holding up to four recently probed font file mappings
     * during a single fallback sweep so sibling faces in a .ttc collection
     * share one transient mmap instead of reopening per collection index, while
     * releasing all unmatched mappings immediately on scope exit. Keys are raw
     * SharedLazyStream pointers, so this cache must stay stack-local within one
     * sweep and never outlive the proxies it was populated from.
     */
    class TransientStreamCache {
    public:
        sk_sp<SkData> find(const SharedLazyStream* key) const {
            for (const auto& slot : fSlots) {
                if (slot.first == key) {
                    return slot.second;
                }
            }
            return nullptr;
        }

        void insert(const SharedLazyStream* key, sk_sp<SkData> data) {
            if (!key || !data) {
                return;
            }
            for (const auto& slot : fSlots) {
                if (slot.first == key) {
                    return;
                }
            }
            fSlots[fNext] = {key, std::move(data)};
            fNext = (fNext + 1) % fSlots.size();
        }

    private:
        std::array<std::pair<const SharedLazyStream*, sk_sp<SkData>>, 4> fSlots;
        size_t fNext = 0;
    };

    SkTypeface_proxy(sk_sp<SkTypeface> realTypeface,
                     const SkFontStyle& style, bool isFixedPitch = false)
        : SkTypeface(style, isFixedPitch)
        , fRealTypeface(std::move(realTypeface))
        , fRealizedPtr(fRealTypeface.get()) { SkASSERT_RELEASE(fRealTypeface); }

    /**
     * Checks whether the typeface maps |character| to a non-zero glyph without
     * retaining a lazy typeface on a miss. If already realized (or on a match),
     * subsequent operations reuse the latched typeface. Optional |streamCache|
     * temporarily pins missed font file mappings across a lookup sweep.
     */
    bool hasCharacter(SkUnichar character,
                      TransientStreamCache* streamCache = nullptr) const;

protected:
    /**
     * Defers realizing the wrapped SkTypeface until getRealTypeface() or a
     * matching hasCharacter() call. Realization may run on any thread and after
     * the owning SkFontMgr is destroyed, so lazy.scanner must be thread-safe and
     * held via std::shared_ptr. Realization failures log in debug builds and
     * safely fall back to SkTypeface::MakeEmpty() / SkScalerContext::MakeEmpty().
     */
    SkTypeface_proxy(LazyDescriptor lazy, const SkFontStyle& style, bool isFixedPitch = false)
        : SkTypeface(style, isFixedPitch)
        , fLazy(std::move(lazy)) {
        SkASSERT(fLazy->stream && !fLazy->stream->path().isEmpty() && fLazy->scanner);
    }

    /**
     * Returns the wrapped SkTypeface, realizing it once via SkOnce on first
     * demand if constructed lazily. Thread-safe.
     */
    SkTypeface* getRealTypeface() const;

    int onGetUPEM() const override;
    std::unique_ptr<SkStreamAsset> onOpenStream(int* ttcIndex) const override;
    sk_sp<SkTypeface> onMakeClone(const SkFontArguments& args) const override;
    bool onGlyphMaskNeedsCurrentColor() const override;
    int onGetVariationDesignPosition(
                             SkSpan<SkFontArguments::VariationPosition::Coordinate>) const override;
    int onGetVariationDesignParameters(SkSpan<SkFontParameters::Variation::Axis>) const override;
    SkFontStyle onGetFontStyle() const override;
    bool onGetFixedPitch() const override;
    void onGetFamilyName(SkString* familyName) const override;
    bool onGetPostScriptName(SkString* postScriptName) const override;
    int onGetResourceName(SkString* resourceName) const override;
    SkTypeface::LocalizedStrings* onCreateFamilyNameIterator() const override;
    int onGetTableTags(SkSpan<SkFontTableTag>) const override;
    size_t onGetTableData(SkFontTableTag, size_t offset, size_t length, void* data) const override;
    sk_sp<SkData> onCopyTableData(SkFontTableTag) const override;
    std::unique_ptr<SkScalerContext> onCreateScalerContext(
            const SkScalerContextEffects& effects, const SkDescriptor* desc) const override;
    void onFilterRec(SkScalerContextRec* rec) const override;
    void onGetFontDescriptor(SkFontDescriptor* desc, bool* serialize) const override;
    void getGlyphToUnicodeMap(SkSpan<SkUnichar>) const override;
    void getPostScriptGlyphNames(SkString* glyphNames) const override;
    std::unique_ptr<SkAdvancedTypefaceMetrics> onGetAdvancedMetrics() const override;
    void onCharsToGlyphs(SkSpan<const SkUnichar>, SkSpan<SkGlyphID>) const override;
    int onCountGlyphs() const override;
    void* onGetCTFontRef() const override;
    bool onGetKerningPairAdjustments(SkSpan<const SkGlyphID>,
                                     SkSpan<int32_t> adjustments) const override;
private:
    sk_sp<SkTypeface> realize(bool pinOnSuccess,
                              TransientStreamCache* streamCache = nullptr,
                              sk_sp<SkData>* outData = nullptr) const;

    const std::optional<LazyDescriptor> fLazy;
    mutable SkOnce fRealTypefaceOnce;
    mutable sk_sp<SkTypeface> fRealTypeface;
    mutable std::atomic<SkTypeface*> fRealizedPtr{nullptr};
    mutable SkOnce fCoverageOnce;
    mutable sk_sp<const UnicodeCoverage> fCoverage;
    mutable std::atomic<const UnicodeCoverage*> fCoveragePtr{nullptr};
};

#endif // SkTypeface_proxy_DEFINED
