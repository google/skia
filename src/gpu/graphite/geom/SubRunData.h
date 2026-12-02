/*
 * Copyright 2022 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#ifndef skgpu_graphite_geom_SubRunData_DEFINED
#define skgpu_graphite_geom_SubRunData_DEFINED

#include "include/core/SkColor.h"
#include "include/core/SkM44.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkSurfaceProps.h"
#include "src/gpu/graphite/geom/Rect.h"
#include "src/gpu/graphite/text/GlyphData.h"
#include "src/partition_alloc/raw_ptr_exclusion.h"
#include "src/text/gpu/SubRunContainer.h"

#include <utility>

namespace skgpu::graphite {

class Recorder;

/**
 * SubRunData represents an AtlasSubRun subspan for which per-pixel coverage data comes from a
 * persistent glyph atlas texture.
 *
 * Like CoverageMaskShape, this is defined relative to an intermediate mask space that is specified
 * by a matrix stored on each SubRunData.
 */
class SubRunData {
public:
    SubRunData() = delete;
    SubRunData(const SubRunData& subRun) = default;
    SubRunData(SubRunData&&) = delete;

    SubRunData(const sktext::gpu::AtlasSubRun* subRun,
               sk_sp<SkRefCnt> supportDataKeepAlive,
               Rect maskBounds,
               const SkM44& maskToDevice,
               int startGlyphIndex,
               int glyphCount,
               SkColor luminanceColor,
               bool useGammaCorrectDistanceTable,
               SkPixelGeometry pixelGeometry,
               Recorder* recorder)
        : fSupportDataKeepAlive(std::move(supportDataKeepAlive))
        , fSubRun(subRun)
        , fBounds(maskBounds)
        , fMaskToDevice(maskToDevice)
        , fStartGlyphIndex(startGlyphIndex)
        , fGlyphCount(glyphCount)
        , fLuminanceColor(luminanceColor)
        , fUseGammaCorrectDistanceTable(useGammaCorrectDistanceTable)
        , fPixelGeometry(pixelGeometry)
        , fRecorder(recorder) {}

    ~SubRunData() = default;

    // NOTE: None of the geometry types benefit from move semantics, so we don't bother
    // defining a move assignment operator for SubRunData.
    SubRunData& operator=(SubRunData&&) = delete;
    SubRunData& operator=(const SubRunData& that) = default;

    // The bounding box of the originating AtlasSubRun in mask (texture) space
    Rect bounds() const { return fBounds; }

    // The transform from the mask texture to device coordinates.
    const SkM44& maskToDevice() const { return fMaskToDevice; }

    // Access the individual elements of the subrun data.
    const sktext::gpu::AtlasSubRun* subRun() const { return fSubRun; }
    int startGlyphIndex() const { return fStartGlyphIndex; }
    int glyphCount() const { return fGlyphCount; }
    // Set the number of glyphs placed in the atlas after paint key extraction
    void setGlyphCount(int glyphCount) { fGlyphCount = glyphCount; }
    SkColor luminanceColor() const { return fLuminanceColor; }
    bool useGammaCorrectDistanceTable() const { return fUseGammaCorrectDistanceTable; }
    SkPixelGeometry pixelGeometry() const { return fPixelGeometry; }
    Recorder* recorder() const { return fRecorder; }

    // After creating backend data, this should be used over subRun()->maskFormat() since that
    // has not been resolved to what's supported on the device.
    skgpu::MaskFormat resolvedMaskFormat() const { return this->rendererData().maskFormat; }
    const sktext::gpu::RendererData& rendererData() const {
        SkASSERT(fSubRun->glyphVector().hasBackendData());
        return fSubRun->glyphVector().accessBackendData<GlyphData>().rendererData();
    }

private:
    // Keep the TextBlob or Slug alive until we're done with the Geometry (declared before fSubRun
    // so it outlives fSubRun on destruction).
    sk_sp<SkRefCnt>                 fSupportDataKeepAlive;
    // RAW_PTR_EXCLUSION: Performance: +10-21% on text-heavy SKPs on NUC9 Vulkan.
    RAW_PTR_EXCLUSION const sktext::gpu::AtlasSubRun* fSubRun;

    Rect fBounds;  // bounds of the data stored in the SubRun
    SkM44 fMaskToDevice;
    int fStartGlyphIndex;
    int fGlyphCount;
    SkColor fLuminanceColor;            // only used by SDFTextRenderStep
    bool fUseGammaCorrectDistanceTable; // only used by SDFTextRenderStep
    SkPixelGeometry fPixelGeometry;     // only used by SDFTextLCDRenderStep
    // This SubRun can only be associated with this Recorder's atlas.
    // RAW_PTR_EXCLUSION: Performance: +10-21% on text-heavy SKPs on NUC9 Vulkan.
    RAW_PTR_EXCLUSION Recorder* fRecorder;
};

} // namespace skgpu::graphite

#endif // skgpu_graphite_geom_SubRunData_DEFINED
