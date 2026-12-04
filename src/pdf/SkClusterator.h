/*
 * Copyright 2018 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */
#ifndef SkClusterator_DEFINED
#define SkClusterator_DEFINED

#include "include/private/SkOnlyStackAllocatable.h"
#include "include/private/SkTArray.h"

#include <cstdint>

namespace sktext {
class GlyphRun;
}

/** Given the m-to-n glyph-to-character mapping data (as returned by
    harfbuzz), iterate over the clusters. */
class SkClusterator {
    SK_ONLY_STACK_ALLOCATABLE;

public:
    explicit SkClusterator(const sktext::GlyphRun& run);
    uint32_t glyphCount() const { return fGlyphCount; }
    bool reversedChars() const { return fReversedChars; }
    struct Cluster {
        const char* fUtf8Text;
        uint32_t fTextByteLength;
        uint32_t fGlyphIndex;
        uint32_t fGlyphCount;
        explicit operator bool() const { return fGlyphCount != 0; }
        bool operator==(const SkClusterator::Cluster& o) const {
            return fUtf8Text       == o.fUtf8Text
                && fTextByteLength == o.fTextByteLength
                && fGlyphIndex     == o.fGlyphIndex
                && fGlyphCount     == o.fGlyphCount;
        }
    };
    Cluster next();

private:
    enum class Order : uint8_t {
        kNonDecreasing,
        kNonIncreasing,
        kUnordered,
    };

    struct Analysis {
        skia_private::TArray<uint32_t> fSortedClusters;
        bool fReversedChars = false;
        Order fOrder = Order::kNonDecreasing;
    };

    SkClusterator(const sktext::GlyphRun& run, Analysis analysis);
    static Analysis Analyze(const uint32_t* clusters, uint32_t glyphCount);

    uint32_t const* const fClusters;
    char const* const fUtf8Text;
    // Populated only when fOrder == Order::kUnordered (sorted, deduplicated).
    skia_private::TArray<uint32_t> const fSortedClusters;
    uint32_t const fGlyphCount;
    uint32_t const fTextByteLength;
    uint32_t fCurrentGlyphIndex = 0;
    bool const fReversedChars;
    Order const fOrder;
};
#endif  // SkClusterator_DEFINED
