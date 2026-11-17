/*
 * Copyright 2024 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkData.h"
#include "include/private/SkDebug.h"
#include "src/core/SkAdvancedTypefaceMetrics.h"
#include "src/ports/SkTypeface_proxy.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

namespace {

// TODO(b/594818570): Move range-based OpenType cmap extraction into src/sfnt/ (or a
// private range-based hook on SkTypeface) instead of parsing cmap tables here.
using CoverageRange = SkTypeface_proxy::UnicodeCoverage::Range;

bool read_u16(SkSpan<const uint8_t> data, size_t offset, uint16_t* out) {
    if (offset > data.size() || data.size() - offset < 2) {
        return false;
    }
    *out = static_cast<uint16_t>((static_cast<uint16_t>(data[offset]) << 8) | data[offset + 1]);
    return true;
}

bool read_u32(SkSpan<const uint8_t> data, size_t offset, uint32_t* out) {
    if (offset > data.size() || data.size() - offset < 4) {
        return false;
    }
    *out = (static_cast<uint32_t>(data[offset]) << 24) |
           (static_cast<uint32_t>(data[offset + 1]) << 16) |
           (static_cast<uint32_t>(data[offset + 2]) << 8) |
           static_cast<uint32_t>(data[offset + 3]);
    return true;
}

void push_coalesced(std::vector<CoverageRange>& out, uint32_t first, uint32_t last) {
    if (first > last) {
        return;
    }
    if (!out.empty() && first >= out.back().first &&
        (first <= out.back().last ||
         (out.back().last < std::numeric_limits<uint32_t>::max() &&
          first <= out.back().last + 1))) {
        out.back().last = std::max(out.back().last, last);
    } else {
        out.push_back({first, last});
    }
}

bool extract_cmap_format4(SkSpan<const uint8_t> sub, std::vector<CoverageRange>& out) {
    uint16_t segCountX2 = 0;
    if (!read_u16(sub, 6, &segCountX2) || segCountX2 < 2 || (segCountX2 & 1u) != 0) {
        return false;
    }
    const size_t segCount = static_cast<size_t>(segCountX2) / 2;
    const size_t endCodesOff = 14;
    const size_t startCodesOff = endCodesOff + segCount * 2 + 2;
    const size_t idDeltasOff = startCodesOff + segCount * 2;
    const size_t idRangeOffsOff = idDeltasOff + segCount * 2;
    if (sub.size() < idRangeOffsOff + segCount * 2) {
        return false;
    }

    for (size_t i = 0; i < segCount; ++i) {
        uint16_t endCode = 0;
        uint16_t startCode = 0;
        uint16_t idDelta = 0;
        uint16_t idRangeOff = 0;
        if (!read_u16(sub, endCodesOff + i * 2, &endCode) ||
            !read_u16(sub, startCodesOff + i * 2, &startCode) ||
            !read_u16(sub, idDeltasOff + i * 2, &idDelta) ||
            !read_u16(sub, idRangeOffsOff + i * 2, &idRangeOff)) {
            return false;
        }
        if (startCode > endCode) {
            continue;
        }
        if (idRangeOff == 0) {
            const uint16_t unmapped = static_cast<uint16_t>(0u - static_cast<uint32_t>(idDelta));
            if (unmapped >= startCode && unmapped <= endCode) {
                if (startCode < unmapped) {
                    push_coalesced(out, startCode, static_cast<uint32_t>(unmapped) - 1);
                }
                if (unmapped < endCode) {
                    push_coalesced(out, static_cast<uint32_t>(unmapped) + 1, endCode);
                }
            } else {
                push_coalesced(out, startCode, endCode);
            }
            continue;
        }

        if ((idRangeOff & 1u) != 0 || idRangeOff < (segCount - i) * 2) {
            return false;
        }
        const size_t roffPos = idRangeOffsOff + i * 2;
        uint32_t runStart = 0;
        bool inRun = false;
        for (uint32_t c = startCode; c <= endCode; ++c) {
            const size_t glyphPos = roffPos + idRangeOff + static_cast<size_t>(c - startCode) * 2;
            uint16_t gid = 0;
            if (!read_u16(sub, glyphPos, &gid)) {
                return false;
            }
            const bool mapped =
                    gid != 0 && static_cast<uint16_t>(static_cast<uint32_t>(gid) + idDelta) != 0;
            if (mapped) {
                if (!inRun) {
                    runStart = c;
                    inRun = true;
                }
            } else if (inRun) {
                push_coalesced(out, runStart, c - 1);
                inRun = false;
            }
        }
        if (inRun) {
            push_coalesced(out, runStart, endCode);
        }
    }
    return true;
}

bool extract_cmap_format12_or_13(SkSpan<const uint8_t> sub,
                                 bool isFormat13,
                                 std::vector<CoverageRange>& out) {
    uint32_t numGroups = 0;
    if (!read_u32(sub, 12, &numGroups)) {
        return false;
    }
    if (numGroups > (sub.size() - 16) / 12) {
        return false;
    }
    for (uint32_t i = 0; i < numGroups; ++i) {
        const size_t grpOff = 16 + static_cast<size_t>(i) * 12;
        uint32_t startChar = 0;
        uint32_t endChar = 0;
        uint32_t glyphId = 0;
        if (!read_u32(sub, grpOff, &startChar) ||
            !read_u32(sub, grpOff + 4, &endChar) ||
            !read_u32(sub, grpOff + 8, &glyphId)) {
            return false;
        }
        if (startChar > endChar) {
            continue;
        }
        if (glyphId == 0) {
            if (!isFormat13 && startChar < endChar) {
                push_coalesced(out, startChar + 1, endChar);
            }
        } else {
            push_coalesced(out, startChar, endChar);
        }
    }
    return true;
}

bool extract_cmap_subtable(SkSpan<const uint8_t> cmap,
                           uint32_t subOffset,
                           uint16_t format,
                           std::vector<CoverageRange>& out) {
    if (subOffset >= cmap.size()) {
        return false;
    }
    SkSpan<const uint8_t> sub = cmap.subspan(subOffset);
    if (format == 4) {
        return extract_cmap_format4(sub, out);
    }
    if (format == 12 || format == 13) {
        return extract_cmap_format12_or_13(sub, format == 13, out);
    }
    return false;
}

struct SubtableRank {
    int priority = 0;
    bool isSymbol = false;
    bool preferFirst = false;
};

SubtableRank rank_fontations(uint16_t platformId, uint16_t encodingId, uint16_t format) {
    if ((platformId == 0 && encodingId == 5) ||
        (format != 4 && format != 12 && format != 13)) {
        return {};
    }
    if (platformId == 3 && encodingId == 0) {
        return {3, /*isSymbol=*/true, /*preferFirst=*/false};
    }
    if ((platformId == 3 && encodingId == 10) ||
        (platformId == 0 && encodingId == 4) ||
        (platformId == 0 && encodingId == 6)) {
        return {2, /*isSymbol=*/false, /*preferFirst=*/false};
    }
    if (platformId == 2 || platformId == 0 || (platformId == 3 && encodingId == 1)) {
        return {1, /*isSymbol=*/false, /*preferFirst=*/false};
    }
    return {};
}

SubtableRank rank_freetype(uint16_t platformId, uint16_t encodingId, uint16_t format) {
    if (platformId == 0 && encodingId == 5) {
        // Unicode variation sequences (typically format 14), never a codepoint subtable
        return {};
    }
    // FreeType selects from formats 0/2/4/6/8/10/12/13 (excluding 14 and unknown
    // formats); rank all candidates first so a non-4/12/13 winner falls back to
    // realize()/unicharToGlyph() instead of caching a lower-priority subset
    const bool isCodepointFormat =
            format == 0 || format == 2 || format == 4 || format == 6 ||
            format == 8 || format == 10 || format == 12 || format == 13;
    if (!isCodepointFormat) {
        return {};
    }
    if ((platformId == 3 && encodingId == 10) ||
        (platformId == 0 && encodingId == 4) ||
        (platformId == 0 && encodingId == 6 && format == 13)) {
        return {3, /*isSymbol=*/false, /*preferFirst=*/false};
    }
    if (platformId == 2 || platformId == 0 || (platformId == 3 && encodingId == 1)) {
        return {2, /*isSymbol=*/false, /*preferFirst=*/false};
    }
    if (platformId == 3 && encodingId == 0) {
        // FT_Select_Charmap(..., FT_ENCODING_MS_SYMBOL) picks the first (3, 0)
        return {1, /*isSymbol=*/true, /*preferFirst=*/true};
    }
    return {};
}

}  // namespace

bool SkTypeface_proxy::UnicodeCoverage::contains(SkUnichar character) const {
    if (character < 0 || fRanges.empty()) {
        return false;
    }
    const uint32_t cp = static_cast<uint32_t>(character);
    auto it = std::upper_bound(
            fRanges.begin(), fRanges.end(), cp,
            [](uint32_t target, const Range& r) { return target < r.first; });
    if (it == fRanges.begin()) {
        return false;
    }
    --it;
    return cp <= it->last;
}

sk_sp<const SkTypeface_proxy::UnicodeCoverage>
SkTypeface_proxy::UnicodeCoverage::ExtractFromTypeface(
        const SkTypeface& typeface,
        SkFourByteTag scannerFactoryId) {
    const bool isFontations = (scannerFactoryId == kFontationsFactoryId);
    const bool isFreeType = (scannerFactoryId == kFreeTypeFactoryId);
    if (!isFontations && !isFreeType) {
        return nullptr;
    }

    sk_sp<SkData> cmapData = typeface.copyTableData(SkSetFourByteTag('c', 'm', 'a', 'p'));
    if (!cmapData || cmapData->size() < 4) {
        return nullptr;
    }
    SkSpan<const uint8_t> cmap(cmapData->bytes(), cmapData->size());
    uint16_t numSubtables = 0;
    if (!read_u16(cmap, 2, &numSubtables)) {
        return nullptr;
    }

    struct SubtableChoice {
        SubtableRank rank;
        uint32_t offset = 0;
        uint16_t format = 0;
    };
    SubtableChoice best;
    const auto rankFn = isFontations ? rank_fontations : rank_freetype;

    const size_t recordCount = std::min<size_t>(numSubtables, (cmap.size() - 4) / 8);
    for (size_t rev = recordCount; rev-- > 0;) {
        const size_t recOff = 4 + rev * 8;
        uint16_t platformId = 0;
        uint16_t encodingId = 0;
        uint32_t offset = 0;
        uint16_t format = 0;
        if (!read_u16(cmap, recOff, &platformId) ||
            !read_u16(cmap, recOff + 2, &encodingId) ||
            !read_u32(cmap, recOff + 4, &offset) ||
            !read_u16(cmap, offset, &format)) {
            continue;
        }
        const SubtableRank rank = rankFn(platformId, encodingId, format);
        if (rank.priority > best.rank.priority ||
            (rank.priority > 0 && rank.priority == best.rank.priority && rank.preferFirst)) {
            best = {rank, offset, format};
        }
    }

    if (best.rank.priority == 0 ||
        (best.format != 4 && best.format != 12 && best.format != 13)) {
        return nullptr;
    }

    std::vector<Range> rawRanges;
    if (!extract_cmap_subtable(cmap, best.offset, best.format, rawRanges)) {
        return nullptr;
    }
    if (best.rank.isSymbol && isFontations) {
        const size_t symEnd = rawRanges.size();
        for (size_t i = 0; i < symEnd; ++i) {
            const Range r = rawRanges[i];
            if (r.last < 0xF000u || r.first > 0xF0FFu) {
                continue;
            }
            rawRanges.push_back({std::max<uint32_t>(r.first, 0xF000u) - 0xF000u,
                                 std::min<uint32_t>(r.last, 0xF0FFu) - 0xF000u});
        }
    }

    std::sort(rawRanges.begin(), rawRanges.end(), [](const Range& a, const Range& b) {
        return a.first < b.first || (a.first == b.first && a.last < b.last);
    });
    std::vector<Range> merged;
    merged.reserve(rawRanges.size());
    for (const Range& r : rawRanges) {
        push_coalesced(merged, r.first, r.last);
    }
    merged.shrink_to_fit();
    return sk_make_sp<UnicodeCoverage>(std::move(merged));
}

sk_sp<SkData> SkTypeface_proxy::SharedLazyStream::findData() {
    SkAutoMutexExclusive lock(fMutex);
    return fData;
}

void SkTypeface_proxy::SharedLazyStream::pinData(sk_sp<SkData> data) {
    if (!data) {
        return;
    }
    SkAutoMutexExclusive lock(fMutex);
    if (!fData) {
        fData = std::move(data);
    }
}

sk_sp<const SkTypeface_proxy::UnicodeCoverage>
SkTypeface_proxy::SharedLazyStream::findCoverage(int collectionIndex) {
    SkAutoMutexExclusive lock(fMutex);
    for (const auto& entry : fCoverages) {
        if (entry.first == collectionIndex) {
            return entry.second;
        }
    }
    return nullptr;
}

void SkTypeface_proxy::SharedLazyStream::cacheCoverage(
        int collectionIndex,
        sk_sp<const UnicodeCoverage> coverage) {
    if (!coverage) {
        return;
    }
    SkAutoMutexExclusive lock(fMutex);
    for (const auto& entry : fCoverages) {
        if (entry.first == collectionIndex) {
            return;
        }
    }
    fCoverages.emplace_back(collectionIndex, std::move(coverage));
}

sk_sp<SkTypeface> SkTypeface_proxy::realize(bool pinOnSuccess,
                                            TransientStreamCache* streamCache,
                                            sk_sp<SkData>* outData) const {
    SkASSERT(fLazy && fLazy->stream && !fLazy->stream->path().isEmpty() && fLazy->scanner);
    sk_sp<SkData> data = fLazy->stream->findData();
    if (!data && streamCache) {
        data = streamCache->find(fLazy->stream.get());
    }
    if (!data) {
        data = SkData::MakeFromFileName(fLazy->stream->path().c_str());
    }
    std::unique_ptr<SkStreamAsset> stream;
    if (data) {
        stream = SkMemoryStream::Make(data);
    } else {
        stream = SkFILEStream::Make(fLazy->stream->path().c_str());
        if (!stream) {
            SkDEBUGF("Requested font file %s cannot be opened.\n", fLazy->stream->path().c_str());
            return nullptr;
        }
    }
    SkFontArguments args;
    args.setCollectionIndex(fLazy->collectionIndex);
    if (!fLazy->variationPosition.empty()) {
        args.setVariationDesignPosition(
                {fLazy->variationPosition.begin(), fLazy->variationPosition.size()});
    }
    sk_sp<SkTypeface> realized = fLazy->scanner->MakeFromStream(std::move(stream), args);
    if (!realized) {
        SkDEBUGF("Failed to realize font file %s#%d.\n",
                 fLazy->stream->path().c_str(),
                 fLazy->collectionIndex);
        return nullptr;
    }
    if (pinOnSuccess) {
        fLazy->stream->pinData(std::move(data));
    } else if (outData) {
        *outData = std::move(data);
    }
    return realized;
}

SkTypeface* SkTypeface_proxy::getRealTypeface() const {
    if (SkTypeface* realized = fRealizedPtr.load(std::memory_order_acquire)) {
        return realized;
    }
    fRealTypefaceOnce([this] {
        sk_sp<SkTypeface> typeface = this->realize(/*pinOnSuccess=*/true);
        if (!typeface) {
            // Intentionally latch MakeEmpty() so lock-free getRealTypeface() callers always
            // observe a stable non-null pointer and deleted/unreadable files are not retried.
            typeface = SkTypeface::MakeEmpty();
        }
        fRealTypeface = std::move(typeface);
        fRealizedPtr.store(fRealTypeface.get(), std::memory_order_release);
    });
    return fRealTypeface.get();
}

bool SkTypeface_proxy::hasCharacter(
        SkUnichar character,
        TransientStreamCache* streamCache) const {
    if (SkTypeface* realized = fRealizedPtr.load(std::memory_order_acquire)) {
        return realized->unicharToGlyph(character) != 0;
    }
    if (character < 0) {
        return false;
    }
    const UnicodeCoverage* cov = fCoveragePtr.load(std::memory_order_acquire);
    sk_sp<const UnicodeCoverage> heldCov;
    if (!cov) {
        SkASSERT(fLazy && fLazy->stream && fLazy->scanner);
        heldCov = fLazy->stream->findCoverage(fLazy->collectionIndex);
        if (heldCov) {
            fCoverageOnce([&] {
                fCoverage = heldCov;
                fCoveragePtr.store(fCoverage.get(), std::memory_order_release);
            });
            cov = heldCov.get();
        }
    }
    if (cov) {
        if (!cov->contains(character)) {
            return false;
        }
        return this->getRealTypeface()->unicharToGlyph(character) != 0;
    }
    sk_sp<SkData> data;
    sk_sp<SkTypeface> typeface = this->realize(/*pinOnSuccess=*/false, streamCache, &data);
    if (!typeface) {
        // Latch MakeEmpty() intentionally (matching getRealTypeface()) so failed files are
        // not repeatedly reopened on subsequent fallback probes.
        fRealTypefaceOnce([this] {
            fRealTypeface = SkTypeface::MakeEmpty();
            fRealizedPtr.store(fRealTypeface.get(), std::memory_order_release);
        });
        return false;
    }
    if (typeface->unicharToGlyph(character) == 0) {
        if (sk_sp<const UnicodeCoverage> extracted =
                    UnicodeCoverage::ExtractFromTypeface(*typeface,
                                                           fLazy->scanner->getFactoryId())) {
            fLazy->stream->cacheCoverage(fLazy->collectionIndex, extracted);
            fCoverageOnce([&] {
                fCoverage = std::move(extracted);
                fCoveragePtr.store(fCoverage.get(), std::memory_order_release);
            });
        }
        if (streamCache) {
            streamCache->insert(fLazy->stream.get(), std::move(data));
        }
        return false;
    }
    bool latchedHere = false;
    fRealTypefaceOnce([&] {
        fLazy->stream->pinData(std::move(data));
        fRealTypeface = std::move(typeface);
        fRealizedPtr.store(fRealTypeface.get(), std::memory_order_release);
        latchedHere = true;
    });
    if (latchedHere) {
        return true;
    }
    return this->getRealTypeface()->unicharToGlyph(character) != 0;
}

int SkTypeface_proxy::onGetUPEM() const { return this->getRealTypeface()->getUnitsPerEm(); }

std::unique_ptr<SkStreamAsset> SkTypeface_proxy::onOpenStream(int* ttcIndex) const {
    return this->getRealTypeface()->onOpenStream(ttcIndex);
}

sk_sp<SkTypeface> SkTypeface_proxy::onMakeClone(const SkFontArguments& args) const {
    return this->getRealTypeface()->onMakeClone(args);
}

bool SkTypeface_proxy::onGlyphMaskNeedsCurrentColor() const {
    return this->getRealTypeface()->glyphMaskNeedsCurrentColor();
}

int SkTypeface_proxy::onGetVariationDesignPosition(
                       SkSpan<SkFontArguments::VariationPosition::Coordinate> coordinates) const {
    return this->getRealTypeface()->onGetVariationDesignPosition(coordinates);
}

int SkTypeface_proxy::onGetVariationDesignParameters(
                                     SkSpan<SkFontParameters::Variation::Axis> parameters) const {
    return this->getRealTypeface()->onGetVariationDesignParameters(parameters);
}

SkFontStyle SkTypeface_proxy::onGetFontStyle() const {
    return this->getRealTypeface()->onGetFontStyle();
}

bool SkTypeface_proxy::onGetFixedPitch() const {
    return this->getRealTypeface()->onGetFixedPitch();
}

void SkTypeface_proxy::onGetFamilyName(SkString* familyName) const {
    this->getRealTypeface()->onGetFamilyName(familyName);
}

bool SkTypeface_proxy::onGetPostScriptName(SkString* postScriptName) const {
    return this->getRealTypeface()->getPostScriptName(postScriptName);
}

int SkTypeface_proxy::onGetResourceName(SkString* resourceName) const {
    return this->getRealTypeface()->getResourceName(resourceName);
}

SkTypeface::LocalizedStrings* SkTypeface_proxy::onCreateFamilyNameIterator() const {
    return this->getRealTypeface()->createFamilyNameIterator();
}

int SkTypeface_proxy::onGetTableTags(SkSpan<SkFontTableTag> tags) const {
    return this->getRealTypeface()->readTableTags(tags);
}

size_t SkTypeface_proxy::onGetTableData(SkFontTableTag tag, size_t offset, size_t length, void* data) const {
    return this->getRealTypeface()->getTableData(tag, offset, length, data);
}

sk_sp<SkData> SkTypeface_proxy::onCopyTableData(SkFontTableTag tag) const {
    return this->getRealTypeface()->copyTableData(tag);
}

std::unique_ptr<SkScalerContext> SkTypeface_proxy::onCreateScalerContext(
        const SkScalerContextEffects& effects, const SkDescriptor* desc) const {
    SkTypeface* real = this->getRealTypeface();
    if (real == SkTypeface::MakeEmpty().get()) {
        return SkScalerContext::MakeEmpty(*const_cast<SkTypeface_proxy*>(this), effects, desc);
    }
    return std::make_unique<SkScalerContext_proxy>(
            real->onCreateScalerContextAsProxyTypeface(
                    effects, desc, const_cast<SkTypeface_proxy*>(this)),
            *const_cast<SkTypeface_proxy*>(this),
            effects,
            desc);
}

void SkTypeface_proxy::onFilterRec(SkScalerContextRec* rec) const {
    this->getRealTypeface()->onFilterRec(rec);
}

void SkTypeface_proxy::onGetFontDescriptor(SkFontDescriptor* desc, bool* serialize) const {
    this->getRealTypeface()->onGetFontDescriptor(desc, serialize);
}

void SkTypeface_proxy::getGlyphToUnicodeMap(SkSpan<SkUnichar> glyphToUnicode) const {
    this->getRealTypeface()->getGlyphToUnicodeMap(glyphToUnicode);
}

void SkTypeface_proxy::getPostScriptGlyphNames(SkString* names) const {
    return this->getRealTypeface()->getPostScriptGlyphNames(names);
}

std::unique_ptr<SkAdvancedTypefaceMetrics> SkTypeface_proxy::onGetAdvancedMetrics() const {
    return this->getRealTypeface()->onGetAdvancedMetrics();
}

void SkTypeface_proxy::onCharsToGlyphs(SkSpan<const SkUnichar> chars,
                                       SkSpan<SkGlyphID> glyphs) const {
    this->getRealTypeface()->unicharsToGlyphs(chars, glyphs);
}

int SkTypeface_proxy::onCountGlyphs() const { return this->getRealTypeface()->countGlyphs(); }

void* SkTypeface_proxy::onGetCTFontRef() const { return this->getRealTypeface()->onGetCTFontRef(); }

bool SkTypeface_proxy::onGetKerningPairAdjustments(SkSpan<const SkGlyphID> glyphs,
                                                   SkSpan<int32_t> adjustments) const  {
    return this->getRealTypeface()->onGetKerningPairAdjustments(glyphs, adjustments);
}

SkScalerContext_proxy::SkScalerContext_proxy(std::unique_ptr<SkScalerContext> realScalerContext,
                                             SkTypeface_proxy& proxyTypeface,
                                             const SkScalerContextEffects& effects,
                                             const SkDescriptor* desc)
        : SkScalerContext(proxyTypeface, effects, desc)
        , fRealScalerContext(std::move(realScalerContext))
{ }

SkScalerContext::GlyphMetrics SkScalerContext_proxy::generateMetrics(const SkGlyph& glyph, SkArenaAlloc* alloc) {
    return fRealScalerContext->generateMetrics(glyph, alloc);
}

void SkScalerContext_proxy::generateImage(const SkGlyph& glyph, void* imageBuffer) {
    fRealScalerContext->generateImage(glyph, imageBuffer);
}

std::optional<SkScalerContext::GeneratedPath>
SkScalerContext_proxy::generatePath(const SkGlyph& glyph) {
    return fRealScalerContext->generatePath(glyph);
}

sk_sp<SkDrawable> SkScalerContext_proxy::generateDrawable(const SkGlyph& glyph) {
    return fRealScalerContext->generateDrawable(glyph);
}

void SkScalerContext_proxy::generateFontMetrics(SkFontMetrics* metrics) {
    fRealScalerContext->generateFontMetrics(metrics);
}
