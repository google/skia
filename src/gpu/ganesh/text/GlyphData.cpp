/*
 * Copyright 2025 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "src/gpu/ganesh/text/GlyphData.h"

#include "include/private/SkAssert.h"
#include "src/core/SkGlyph.h"
#include "src/core/SkStrike.h"
#include "src/core/SkZip.h"
#include "src/gpu/ganesh/GrAtlasTypes.h"
#include "src/gpu/ganesh/GrColor.h"
#include "src/gpu/ganesh/GrMeshDrawTarget.h"
#include "src/gpu/ganesh/text/GrAtlasManager.h"
#include "src/gpu/ganesh/text/TextStrike.h"
#include "src/text/gpu/GlyphVector.h"
#include "src/text/gpu/StrikeCache.h"
#include "src/text/gpu/VertexFiller.h"

namespace {
using Glyph = skgpu::ganesh::Glyph;

struct AtlasPt {
    uint16_t u;
    uint16_t v;
};

// Normal text mask, SDFT, or color.
struct Mask2DVertex {
    SkPoint devicePos;
    GrColor color;
    AtlasPt atlasPos;
    GrIRect16 atlasBounds;
};

struct ARGB2DVertex {
    ARGB2DVertex(SkPoint d, GrColor, AtlasPt a, GrIRect16 b)
            : devicePos{d}, atlasPos{a}, atlasBounds{b} {}

    SkPoint devicePos;
    AtlasPt atlasPos;
    GrIRect16 atlasBounds;
};

// Perspective SDFT or SDFT forced to 3D or perspective color.
struct Mask3DVertex {
    SkPoint3 devicePos;
    GrColor color;
    AtlasPt atlasPos;
    GrIRect16 atlasBounds;
};

struct ARGB3DVertex {
    ARGB3DVertex(SkPoint3 d, GrColor, AtlasPt a, GrIRect16 b)
            : devicePos{d}, atlasPos{a}, atlasBounds{b} {}

    SkPoint3 devicePos;
    AtlasPt atlasPos;
    GrIRect16 atlasBounds;
};

// The 99% case. Direct Mask, No clip, No RGB.
void fillDirectNoClipping(SkZip<Mask2DVertex[4], const Glyph, const SkPoint> quadData,
                          GrColor color,
                          SkPoint originOffset,
                          int srcPadding) {
    for (auto [quad, glyph, leftTop] : quadData) {
        const GrAtlasLocator& locator = glyph.entry().fAtlasLocator;
        auto [al, at, ar, ab] = locator.getUVs();
        GrIRect16 bounds = locator.getPaddedBounds(srcPadding);
        SkScalar dl = leftTop.x() + originOffset.x(),
                 dt = leftTop.y() + originOffset.y(),
                 dr = dl + (ar - al),
                 db = dt + (ab - at);

        quad[0] = {{dl, dt}, color, {al, at}, bounds};  // L,T
        quad[1] = {{dl, db}, color, {al, ab}, bounds};  // L,B
        quad[2] = {{dr, dt}, color, {ar, at}, bounds};  // R,T
        quad[3] = {{dr, db}, color, {ar, ab}, bounds};  // R,B
    }
}

template <typename Rect>
auto LTBR(const Rect& r) {
    return std::make_tuple(r.left(), r.top(), r.right(), r.bottom());
}

// Handle any combination of BW or color and clip or no clip.
template <typename Quad, typename VertexData>
void fillDirectClipped(SkZip<Quad, const Glyph, const VertexData> quadData,
                       GrColor color,
                       SkPoint originOffset,
                       int srcPadding,
                       SkIRect* clip = nullptr) {
    for (auto [quad, glyph, leftTop] : quadData) {
        const GrAtlasLocator& locator = glyph.entry().fAtlasLocator;
        auto [al, at, ar, ab] = locator.getUVs();
        GrIRect16 bounds = locator.getPaddedBounds(srcPadding);
        uint16_t w = ar - al,
                 h = ab - at;
        SkScalar l = leftTop.x() + originOffset.x(),
                 t = leftTop.y() + originOffset.y();
        if (clip == nullptr) {
            auto [dl, dt, dr, db] = SkRect::MakeLTRB(l, t, l + w, t + h);
            quad[0] = {{dl, dt}, color, {al, at}, bounds};  // L,T
            quad[1] = {{dl, db}, color, {al, ab}, bounds};  // L,B
            quad[2] = {{dr, dt}, color, {ar, at}, bounds};  // R,T
            quad[3] = {{dr, db}, color, {ar, ab}, bounds};  // R,B
        } else {
            SkIRect devIRect = SkIRect::MakeLTRB(l, t, l + w, t + h);
            SkScalar dl, dt, dr, db;
            if (!clip->containsNoEmptyCheck(devIRect)) {
                if (SkIRect clipped; clipped.intersect(devIRect, *clip)) {
                    al += clipped.left()   - devIRect.left();
                    at += clipped.top()    - devIRect.top();
                    ar += clipped.right()  - devIRect.right();
                    ab += clipped.bottom() - devIRect.bottom();
                    std::tie(dl, dt, dr, db) = LTBR(clipped);
                } else {
                    // TODO: omit generating any vertex data for fully clipped glyphs ?
                    std::tie(dl, dt, dr, db) = std::make_tuple(0, 0, 0, 0);
                    std::tie(al, at, ar, ab) = std::make_tuple(0, 0, 0, 0);
                    bounds = GrIRect16::MakeEmpty();
                }
            } else {
                std::tie(dl, dt, dr, db) = LTBR(devIRect);
            }
            quad[0] = {{dl, dt}, color, {al, at}, bounds};  // L,T
            quad[1] = {{dl, db}, color, {al, ab}, bounds};  // L,B
            quad[2] = {{dr, dt}, color, {ar, at}, bounds};  // R,T
            quad[3] = {{dr, db}, color, {ar, ab}, bounds};  // R,B
        }
    }
}

template <typename Quad, typename VertexData>
void fill2D(SkZip<Quad, const Glyph, const VertexData> quadData,
            GrColor color,
            const SkMatrix& viewDifference,
            int srcPadding) {
    for (auto [quad, glyph, leftTop] : quadData) {
        const GrAtlasLocator& locator = glyph.entry().fAtlasLocator;
        auto [l, t] = leftTop;
        auto [r, b] = leftTop + locator.widthHeight();
        SkPoint lt = viewDifference.mapPoint({l, t}),
                lb = viewDifference.mapPoint({l, b}),
                rt = viewDifference.mapPoint({r, t}),
                rb = viewDifference.mapPoint({r, b});
        auto [al, at, ar, ab] = locator.getUVs();
        GrIRect16 bounds = locator.getPaddedBounds(srcPadding);
        quad[0] = {lt, color, {al, at}, bounds};  // L,T
        quad[1] = {lb, color, {al, ab}, bounds};  // L,B
        quad[2] = {rt, color, {ar, at}, bounds};  // R,T
        quad[3] = {rb, color, {ar, ab}, bounds};  // R,B
    }
}

template <typename Quad, typename VertexData>
void fill3D(SkZip<Quad, const Glyph, const VertexData> quadData,
            GrColor color,
            const SkMatrix& viewDifference,
            int srcPadding) {
    auto mapXYZ = [&](SkScalar x, SkScalar y) {
        return viewDifference.mapPointToHomogeneous({x, y});
    };
    for (auto [quad, glyph, leftTop] : quadData) {
        const GrAtlasLocator& locator = glyph.entry().fAtlasLocator;
        auto [l, t] = leftTop;
        auto [r, b] = leftTop + locator.widthHeight();
        SkPoint3 lt = mapXYZ(l, t),
                lb = mapXYZ(l, b),
                rt = mapXYZ(r, t),
                rb = mapXYZ(r, b);
        auto [al, at, ar, ab] = locator.getUVs();
        GrIRect16 bounds = locator.getPaddedBounds(srcPadding);
        quad[0] = {lt, color, {al, at}, bounds};  // L,T
        quad[1] = {lb, color, {al, ab}, bounds};  // L,B
        quad[2] = {rt, color, {ar, at}, bounds};  // R,T
        quad[3] = {rb, color, {ar, ab}, bounds};  // R,B
    }
}
}  // anonymous namespace

namespace skgpu::ganesh {

GlyphData::GlyphData(sk_sp<TextStrike> strike,
                     GrAtlasManager* atlasMgr,
                     MaskFormat maskFormat,
                     int srcPadding,
                     bool isSDF)
        : fTextStrike{std::move(strike)}
        , fIsSDF(isSDF) {
    std::tie(fResolvedMaskFormat, fSrcPadding) =
            atlasMgr->resolveFormatAndPadding(maskFormat, srcPadding);
}

GlyphData::~GlyphData() = default;

Glyph GlyphData::makeGlyphFromID(SkPackedGlyphID id) {
    sktext::gpu::PackedGPUGlyphID gpuID{id, fResolvedMaskFormat, fSrcPadding, fIsSDF};
    return Glyph{fTextStrike->getGlyph(gpuID)};
}

std::tuple<bool, int> GlyphData::regenerateAtlas(int begin,
                                                 int end,
                                                 sktext::gpu::GlyphVector& glyphVector,
                                                 GrMeshDrawTarget* target) {
    SkASSERT(glyphVector.hasBackendData());
    SkASSERT(0 <= begin && begin < end && end <= glyphVector.glyphCount());
    GrAtlasManager* atlasManager = target->atlasManager();
    GrDeferredUploadTarget* uploadTarget = target->deferredUploadTarget();

    uint64_t currentAtlasGen = atlasManager->atlasGeneration(fResolvedMaskFormat);

    if (fAtlasGeneration != currentAtlasGen) {
        SkSpan<const Glyph> glyphSpan = glyphVector.accessBackendGlyphs<Glyph>();
        // Calculate the texture coordinates for the vertexes during first use (fAtlasGeneration
        // is set to kInvalidAtlasGeneration) or the atlas has changed in subsequent calls. Always
        // reset the update, even when begin > 0. When begin > 0, this subrun was split across
        // flushes and previously used glyphs in [0, begin) have an older token. If those glyphs are
        // not used in [begin, end], they shouldn't be part of the next bulk update (and because
        // we won't have updated the whole subrun in one go, we won't set `fAtlasGeneration` to take
        // the fast path on reuse). If we do reuse the glyphs, we need the bulk update to have been
        // reset so that the call to addGlyphToBulkAndSetUseToken() sees the first use with the new
        // token and updates the atlas locator.
        fBulkUseUpdater.reset();

        SkBulkGlyphMetricsAndImages metricsAndImages{fTextStrike->strikeSpec()};

        // Update the atlas information in the GrStrike.
        auto tokenTracker = uploadTarget->tokenTracker();
        int glyphsPlacedInAtlas = 0;
        bool success = true;
        for (int i = begin; i < end; i++) {
            const Glyph& glyph = glyphSpan[i];
            SkASSERT(glyph.entry().fKey.maskFormat() == fResolvedMaskFormat);
            SkASSERT(glyph.entry().fKey.padding() == fSrcPadding);
            SkASSERT(glyph.entry().fKey.isSDF() == fIsSDF);
            if (!atlasManager->hasGlyph(glyph.entry())) {
                const SkGlyph& skGlyph = *metricsAndImages.glyph(glyph.packedID());
                auto code = atlasManager->addGlyphToAtlas(skGlyph,
                                                          &glyph.entry(),
                                                          target->resourceProvider(),
                                                          uploadTarget);
                if (code != GrDrawOpAtlas::ErrorCode::kSucceeded) {
                    success = code != GrDrawOpAtlas::ErrorCode::kError;
                    break;
                }
            }
            atlasManager->addGlyphToBulkAndSetUseToken(
                    &fBulkUseUpdater, glyph.entry(), tokenTracker->nextDrawToken());
            glyphsPlacedInAtlas++;
        }

        // Update atlas generation if there are no more glyphs to put in the atlas. We can only do
        // this if we successfully checked/added the entire glyph vector in one pass. Otherwise, on
        // a partial update, some of the previous glyphs of the subrun that were already drawn could
        // have been evicted to make room for these remaining glyphs.
        if (success && begin == 0 && glyphsPlacedInAtlas == glyphVector.glyphCount()) {
            // Need to get the freshest value of the atlas' generation because
            // updateTextureCoordinates may have changed it.
            fAtlasGeneration = atlasManager->atlasGeneration(fResolvedMaskFormat);
        }

        return {success, glyphsPlacedInAtlas};
    } else {
        // The atlas hasn't changed, so our texture coordinates are still valid.
        // Stamp all plots on every slice: AtlasTextOp queues this slice's draw before preparing
        // the next one, and the final slice may never run (resetVertexBuffer() can fail and abort
        // onPrepareDraws), which would leave plots read by the queued draw evictable by later ops
        atlasManager->setUseTokenBulk(fBulkUseUpdater,
                                      uploadTarget->tokenTracker()->nextDrawToken(),
                                      fResolvedMaskFormat);
        return {true, end - begin};
    }
}

size_t GlyphData::vertexStride(MaskFormat mf, const SkMatrix& matrix) const {
    if (mf != skgpu::MaskFormat::kARGB) {
        // For formats MaskFormat::kA565 and MaskFormat::kA8 where A8 include SDF.
        return matrix.hasPerspective() ? sizeof(Mask3DVertex) : sizeof(Mask2DVertex);
    }
    // For format MaskFormat::kARGB
    return matrix.hasPerspective() ? sizeof(ARGB3DVertex) : sizeof(ARGB2DVertex);
}

void GlyphData::fillVertexData(const sktext::gpu::VertexFiller& vf,
                               SkSpan<const Glyph> glyphs,
                               int offset,
                               int count,
                               const SkPMColor4f& pmColor,
                               const SkMatrix& positionMatrix,
                               SkIRect clip,
                               void* vertexBuffer) {
    GrColor color = pmColor.toBytes_RGBA();
    auto quadData = [&](auto dst) {
        return SkMakeZip(dst, glyphs.subspan(offset, count), vf.topLefts().subspan(offset, count));
    };

    // Handle direct mask drawing specifically.
    if (vf.canDrawDirect()) {
        auto [noTransformNeeded, originOffset] = vf.canUseDirect(positionMatrix);

        if (noTransformNeeded) {
            if (clip.isEmpty()) {
                if (vf.maskFormat() != MaskFormat::kARGB) {
                    using Quad = Mask2DVertex[4];
                    SkASSERT(sizeof(Mask2DVertex) ==
                             this->vertexStride(vf.maskFormat(), SkMatrix::I()));
                    fillDirectNoClipping(
                            quadData((Quad*)vertexBuffer), color, originOffset, fSrcPadding);
                } else {
                    using Quad = ARGB2DVertex[4];
                    SkASSERT(sizeof(ARGB2DVertex) ==
                             this->vertexStride(vf.maskFormat(), SkMatrix::I()));
                    fillDirectClipped(
                            quadData((Quad*)vertexBuffer), color, originOffset, fSrcPadding);
                }
            } else {
                if (vf.maskFormat() != MaskFormat::kARGB) {
                    using Quad = Mask2DVertex[4];
                    SkASSERT(sizeof(Mask2DVertex) ==
                             this->vertexStride(vf.maskFormat(), SkMatrix::I()));
                    fillDirectClipped(
                            quadData((Quad*)vertexBuffer), color, originOffset, fSrcPadding, &clip);
                } else {
                    using Quad = ARGB2DVertex[4];
                    SkASSERT(sizeof(ARGB2DVertex) ==
                             this->vertexStride(vf.maskFormat(), SkMatrix::I()));
                    fillDirectClipped(
                            quadData((Quad*)vertexBuffer), color, originOffset, fSrcPadding, &clip);
                }
            }
            return;
        }
    }

    // Handle the general transformed case.
    SkMatrix viewDifference = vf.viewDifference(positionMatrix);
    if (!positionMatrix.hasPerspective()) {
        if (vf.maskFormat() == MaskFormat::kARGB) {
            using Quad = ARGB2DVertex[4];
            SkASSERT(sizeof(ARGB2DVertex) == this->vertexStride(vf.maskFormat(), positionMatrix));
            fill2D(quadData((Quad*)vertexBuffer), color, viewDifference, fSrcPadding);
        } else {
            using Quad = Mask2DVertex[4];
            SkASSERT(sizeof(Mask2DVertex) == this->vertexStride(vf.maskFormat(), positionMatrix));
            fill2D(quadData((Quad*)vertexBuffer), color, viewDifference, fSrcPadding);
        }
    } else {
        if (vf.maskFormat() == MaskFormat::kARGB) {
            using Quad = ARGB3DVertex[4];
            SkASSERT(sizeof(ARGB3DVertex) == this->vertexStride(vf.maskFormat(), positionMatrix));
            fill3D(quadData((Quad*)vertexBuffer), color, viewDifference, fSrcPadding);
        } else {
            using Quad = Mask3DVertex[4];
            SkASSERT(sizeof(Mask3DVertex) == this->vertexStride(vf.maskFormat(), positionMatrix));
            fill3D(quadData((Quad*)vertexBuffer), color, viewDifference, fSrcPadding);
        }
    }
}

}  // namespace skgpu::ganesh
