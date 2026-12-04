/*
 * Copyright 2018 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "src/pdf/SkClusterator.h"

#include "include/core/SkSpan.h"
#include "include/private/SkAssert.h"
#include "include/private/SkTo.h"
#include "src/text/GlyphRun.h"

#include <algorithm>
#include <utility>

SkClusterator::Analysis SkClusterator::Analyze(const uint32_t* clusters, uint32_t glyphCount) {
    Analysis analysis;
    if (!clusters) {
        return analysis;
    }
    bool nonDecreasing = true;
    bool nonIncreasing = true;
    for (uint32_t i = 0; i + 1 < glyphCount; ++i) {
        if (clusters[i + 1] < clusters[i]) {
            nonDecreasing = false;
        } else if (clusters[i + 1] > clusters[i]) {
            nonIncreasing = false;
        }
        if (!nonDecreasing && !nonIncreasing) {
            break;
        }
    }
    // "ReversedChars" is how PDF deals with RTL text:
    // true if more than one cluster and monotonically decreasing to zero.
    analysis.fReversedChars = glyphCount >= 2 &&
                              clusters[0] != 0 &&
                              clusters[glyphCount - 1] == 0 &&
                              nonIncreasing;
    if (nonDecreasing) {
        analysis.fOrder = Order::kNonDecreasing;
    } else if (nonIncreasing) {
        analysis.fOrder = Order::kNonIncreasing;
    } else {
        analysis.fOrder = Order::kUnordered;
        analysis.fSortedClusters = skia_private::TArray<uint32_t>(clusters, SkToInt(glyphCount));
        std::sort(analysis.fSortedClusters.begin(), analysis.fSortedClusters.end());
        uint32_t* newEnd =
                std::unique(analysis.fSortedClusters.begin(), analysis.fSortedClusters.end());
        analysis.fSortedClusters.resize_back(SkToInt(newEnd - analysis.fSortedClusters.begin()));
    }
    return analysis;
}

SkClusterator::SkClusterator(const sktext::GlyphRun& run)
    : SkClusterator(run, Analyze(run.clusters().data(), SkToU32(run.glyphsIDs().size()))) {}

SkClusterator::SkClusterator(const sktext::GlyphRun& run, Analysis analysis)
    : fClusters(run.clusters().data())
    , fUtf8Text(run.text().data())
    , fSortedClusters(std::move(analysis.fSortedClusters))
    , fGlyphCount(SkToU32(run.glyphsIDs().size()))
    , fTextByteLength(SkToU32(run.text().size()))
    , fReversedChars(analysis.fReversedChars)
    , fOrder(analysis.fOrder)
{
    if (fClusters) {
        SkASSERT(fUtf8Text && fTextByteLength > 0 && fGlyphCount > 0);
    } else {
        SkASSERT(!fUtf8Text && fTextByteLength == 0);
    }
}

SkClusterator::Cluster SkClusterator::next() {
    if (fCurrentGlyphIndex >= fGlyphCount) {
        return Cluster{nullptr, 0, 0, 0};
    }
    if (!fClusters || !fUtf8Text) {
        return Cluster{nullptr, 0, fCurrentGlyphIndex++, 1};
    }
    uint32_t clusterGlyphIndex = fCurrentGlyphIndex;
    uint32_t cluster = fClusters[clusterGlyphIndex];
    do {
        ++fCurrentGlyphIndex;
    } while (fCurrentGlyphIndex < fGlyphCount && cluster == fClusters[fCurrentGlyphIndex]);
    uint32_t clusterGlyphCount = fCurrentGlyphIndex - clusterGlyphIndex;
    uint32_t clusterEnd = fTextByteLength;
    switch (fOrder) {
        case Order::kNonDecreasing:
            if (fCurrentGlyphIndex < fGlyphCount) {
                clusterEnd = std::min(fClusters[fCurrentGlyphIndex], fTextByteLength);
            }
            break;
        case Order::kNonIncreasing:
            if (clusterGlyphIndex > 0) {
                clusterEnd = std::min(fClusters[clusterGlyphIndex - 1], fTextByteLength);
            }
            break;
        case Order::kUnordered: {
            const uint32_t* it =
                    std::upper_bound(fSortedClusters.begin(), fSortedClusters.end(), cluster);
            if (it != fSortedClusters.end()) {
                clusterEnd = std::min(*it, fTextByteLength);
            }
            break;
        }
    }
    uint32_t clusterStart = std::min(cluster, fTextByteLength);
    uint32_t clusterLen = clusterEnd - clusterStart;
    return Cluster{fUtf8Text + clusterStart, clusterLen, clusterGlyphIndex, clusterGlyphCount};
}
