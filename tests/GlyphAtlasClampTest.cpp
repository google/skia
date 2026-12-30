/*
 * Copyright 2026 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkTypes.h"

#if defined(SK_GANESH) || defined(SK_GRAPHITE)

#include "include/core/SkBitmap.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkFont.h"
#include "include/core/SkFontMetrics.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkMatrix.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPoint.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkScalar.h"
#include "include/core/SkSpan.h"
#include "include/core/SkString.h"
#include "include/core/SkSurface.h"
#include "include/core/SkSurfaceProps.h"
#include "include/core/SkTextBlob.h"
#include "include/core/SkTypeface.h"
#include "include/gpu/GpuTypes.h"
#include "include/private/SkTo.h"
#include "include/private/chromium/Slug.h"
#include "src/core/SkColorPriv.h"
#include "src/core/SkDistanceFieldGen.h"
#include "src/core/SkGlyph.h"
#include "src/core/SkMask.h"
#include "src/core/SkScalerContext.h"
#include "src/gpu/MaskFormat.h"
#include "src/text/gpu/GlyphUtils.h"
#include "src/text/gpu/GlyphVector.h"
#include "src/text/gpu/SlugImpl.h"
#include "src/text/gpu/SubRunContainer.h"
#include "src/text/gpu/VertexFiller.h"
#include "tests/CtsEnforcement.h"
#include "tests/Test.h"
#include "tools/EncodeUtils.h"
#include "tools/fonts/TestEmptyTypeface.h"
#include "tools/text/gpu/TextBlobTools.h"

#if defined(SK_GANESH)
#include "include/gpu/ganesh/GrContextOptions.h"
#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/ganesh/GrTypes.h"
#include "include/gpu/ganesh/SkSurfaceGanesh.h"
#include "src/gpu/ganesh/GrDirectContextPriv.h"
#include "src/gpu/ganesh/GrProcessorAnalysis.h"
#include "src/gpu/ganesh/effects/GrPorterDuffXferProcessor.h"
#include "src/gpu/ganesh/text/GlyphData.h"
#include "src/gpu/ganesh/text/GrAtlasManager.h"
#endif

#if defined(SK_GRAPHITE)
#include "include/core/SkPath.h"
#include "include/core/SkPathBuilder.h"
#include "include/gpu/graphite/Context.h"
#include "include/gpu/graphite/ContextOptions.h"
#include "include/gpu/graphite/GraphiteTypes.h"
#include "include/gpu/graphite/Recorder.h"
#include "include/gpu/graphite/Recording.h"
#include "include/gpu/graphite/Surface.h"
#include "src/gpu/graphite/AtlasProvider.h"
#include "src/gpu/graphite/Caps.h"
#include "src/gpu/graphite/ContextPriv.h"
#include "src/gpu/graphite/ContextUtils.h"
#include "src/gpu/graphite/RecorderPriv.h"
#include "src/gpu/graphite/text/GlyphData.h"
#include "src/gpu/graphite/text/TextAtlasManager.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace {

// With fGlyphCacheTextureMaximumBytes = 0, every glyph atlas uses 256x256 plots
// (256x256 single-plot pages for ARGB/A565, 512x512 four-plot pages for A8).
constexpr int kPlotSize = 256;
constexpr int kVictimSlotOrigin = 64;
constexpr int kSurfaceSize = 256;
constexpr SkGlyphID kVictimGlyphID = 1;

struct GlyphSpec {
    int fWidth = 0;
    int fHeight = 0;
    SkMask::Format fFormat = SkMask::kA8_Format;
    uint32_t fFill = 0;
    // For kA8_Format: when non-empty, paints this inner rect with fCenterFill and fills the
    // remainder with fFill (used for SDF victims so the glyph has a non-zero core and 0 border).
    SkIRect fCenterRect = SkIRect::MakeEmpty();
    uint8_t fCenterFill = 0;
};

// Deterministic bitmap-only typeface (no outline path, no drawable) so callers can place glyphs of
// exact pixel dimensions, mask formats, and fill values (including non-empty-bounds all-zero clean
// sentinels and empty SDF victims) into DirectMaskSubRun, TransformedMaskSubRun, or SDFTSubRun.
// SkCustomTypefaceBuilder cannot cover these cases because its path/drawable glyphs always produce
// a path or drawable (preventing TransformedMaskSubRun), force ARGB32 for drawables, and derive
// tight non-zero bounds for paths.
class FixedMaskTypeface final : public TestEmptyTypeface {
public:
    explicit FixedMaskTypeface(std::vector<GlyphSpec> specs) : fSpecs(std::move(specs)) {}

protected:
    int onCountGlyphs() const override { return SkToInt(fSpecs.size()); }

    bool onComputeBounds(SkRect* bounds) const override {
        *bounds = SkRect::MakeWH(1, 1);
        return true;
    }

    std::unique_ptr<SkScalerContext> onCreateScalerContext(const SkScalerContextEffects& effects,
                                                           const SkDescriptor* desc) const override;

private:
    class ScalerContext final : public SkScalerContext {
    public:
        ScalerContext(FixedMaskTypeface& tf,
                      const SkScalerContextEffects& effects,
                      const SkDescriptor* desc)
                : SkScalerContext(tf, effects, desc), fSpecs(tf.fSpecs) {}

    protected:
        GlyphMetrics generateMetrics(const SkGlyph& glyph, SkArenaAlloc*) override {
            const SkGlyphID gid = glyph.getGlyphID();
            if (gid >= fSpecs.size() || fSpecs[gid].fWidth <= 0 || fSpecs[gid].fHeight <= 0) {
                GlyphMetrics mx(glyph.maskFormat());
                mx.neverRequestPath = true;
                return mx;
            }
            const GlyphSpec& spec = fSpecs[gid];
            GlyphMetrics mx(spec.fFormat);
            mx.advance = {SkIntToScalar(spec.fWidth), 0.f};
            mx.bounds = SkRect::MakeIWH(spec.fWidth, spec.fHeight);
            mx.neverRequestPath = true;
            return mx;
        }

        void generateImage(const SkGlyph& glyph, void* imageBuffer) override {
            const GlyphSpec& spec = fSpecs[glyph.getGlyphID()];
            const int w = glyph.width();
            const int h = glyph.height();
            const size_t rb = glyph.rowBytes();
            auto* dst = static_cast<uint8_t*>(imageBuffer);
            for (int y = 0; y < h; ++y) {
                uint8_t* row = dst + y * rb;
                switch (glyph.maskFormat()) {
                    case SkMask::kA8_Format:
                        std::memset(row, static_cast<uint8_t>(spec.fFill), w);
                        if (y >= spec.fCenterRect.fTop && y < spec.fCenterRect.fBottom) {
                            const int x0 = std::max(0, spec.fCenterRect.fLeft);
                            const int x1 = std::min(w, spec.fCenterRect.fRight);
                            if (x0 < x1) {
                                std::memset(row + x0, spec.fCenterFill, x1 - x0);
                            }
                        }
                        break;
                    case SkMask::kLCD16_Format:
                        std::fill_n(reinterpret_cast<uint16_t*>(row),
                                    w,
                                    static_cast<uint16_t>(spec.fFill));
                        break;
                    case SkMask::kARGB32_Format:
                        std::fill_n(reinterpret_cast<uint32_t*>(row), w, spec.fFill);
                        break;
                    default:
                        SkUNREACHABLE;
                }
            }
        }

        std::optional<GeneratedPath> generatePath(const SkGlyph&) override { return std::nullopt; }
        sk_sp<SkDrawable> generateDrawable(const SkGlyph&) override { return nullptr; }

        void generateFontMetrics(SkFontMetrics* metrics) override {
            sk_bzero(metrics, sizeof(*metrics));
            metrics->fTop = 0.f;
            metrics->fBottom = 16.f;
        }

    private:
        const std::vector<GlyphSpec>& fSpecs;
    };

    std::vector<GlyphSpec> fSpecs;
};

std::unique_ptr<SkScalerContext> FixedMaskTypeface::onCreateScalerContext(
        const SkScalerContextEffects& effects, const SkDescriptor* desc) const {
    return std::make_unique<ScalerContext>(*const_cast<FixedMaskTypeface*>(this), effects, desc);
}

SkFont make_mask_font(sk_sp<SkTypeface> tf, SkScalar size, bool useLCD) {
    SkFont font(std::move(tf), size);
    font.setEdging(useLCD ? SkFont::Edging::kSubpixelAntiAlias : SkFont::Edging::kAntiAlias);
    font.setSubpixel(false);
    return font;
}

sk_sp<SkTextBlob> make_glyph_blob(const SkFont& font, SkSpan<const SkGlyphID> glyphs) {
    SkTextBlobBuilder builder;
    const auto& run = builder.allocRunPos(font, SkToInt(glyphs.size()));
    std::copy(glyphs.begin(), glyphs.end(), run.glyphs);
    std::fill_n(run.points(), glyphs.size(), SkPoint{0.f, 0.f});
    return builder.make();
}

enum class SubRunKind {
    kDirectMask,
    kTransformedMask,
#if !defined(SK_DISABLE_SDF_TEXT)
    kSDFT,
#endif
};

struct CaseConfig {
    const char* fName;
    SubRunKind fKind;
    GlyphSpec fVictim;
    SkMask::Format fSentinelFormat;
    uint32_t fCleanSentinelFill;
    uint32_t fPoisonedSentinelFill;
    SkPixelGeometry fPixelGeometry = kUnknown_SkPixelGeometry;
    bool fUseLCDFont = false;
    bool fLinearColorSpace = false;
    bool fExpectBilerp = false;
};

enum class RasterExpectation {
    kAny,
    kSomeNonBlack,
    kSomeNonBlackSingleSampled,
    kAllBlack,
};

struct DrawCase {
    const char* fLabel;
    RasterExpectation fExpectation;
    std::function<void(SkCanvas*, const sktext::gpu::Slug*, const SkRect&)> fDraw;
};

struct AtlasSlot {
    uint32_t fPageIndex = 0;
    SkIPoint fTopLeft = {0, 0};
    skgpu::MaskFormat fResolvedFormat = skgpu::MaskFormat::kA8;
    unsigned int fNumProxies = 0;
    uint64_t fGeneration = 0;
};

template <typename GlyphT>
bool read_glyph_locator(const sktext::gpu::AtlasSubRun* subRun, AtlasSlot* out) {
    if (!subRun->glyphVector().hasBackendData()) {
        return false;
    }
    const auto glyphs = subRun->glyphVector().accessBackendGlyphs<GlyphT>();
    const auto& entry = glyphs[0].entry();
    out->fPageIndex = entry.fAtlasLocator.pageIndex();
    out->fTopLeft = entry.fAtlasLocator.topLeft();
    out->fResolvedFormat = entry.fKey.maskFormat();
    return true;
}

template <typename Options> void set_text_options(Options* options, bool supportBilerp) {
    options->fGlyphCacheTextureMaximumBytes = 0;
    options->fSupportBilerpFromGlyphAtlas = supportBilerp;
    options->fMinDistanceFieldFontSize = 18.f;
    options->fGlyphsAsPathsFontSize = 324.f;
}

class AtlasBackend {
public:
    virtual ~AtlasBackend() = default;

    // Whether or not LCD blending would trigger a texture copy, confounding atlas tracking.
    virtual bool supportsHWLCDSrcOver() const = 0;

    // Resets the backend glyph atlas so seeding starts from an empty page 0. Callers must release
    // any surfaces and slugs from the previous session beforehand.
    virtual bool resetAtlas() = 0;
    virtual sk_sp<SkSurface> makeSurface(const SkImageInfo&, const SkSurfaceProps&) = 0;
    // Returns a surface to draw onto for the MSAA pass, or nullptr if the backend cannot do MSAA
    // for this color type (which skips the MSAA sub-pass).
    virtual sk_sp<SkSurface> makeMSAASurface(const SkImageInfo&, const SkSurfaceProps&) = 0;
    virtual void prepareCanvas(SkCanvas*, bool /*useMSAA*/) {}
    // Separates queued seed draws when atlas uploads happen lazily at flush time and ops might
    // otherwise reorder or combine across them.
    virtual bool flushSeedBarrier() { return true; }
    virtual bool flush(bool syncToCpu) = 0;
    virtual std::optional<AtlasSlot> inspectSlot(const sktext::gpu::AtlasSubRun*) = 0;
    virtual uint64_t atlasGeneration(skgpu::MaskFormat resolvedFormat) = 0;

    bool flushAndRead(SkSurface* surface, SkBitmap* out) {
        if (!this->flush(/*syncToCpu=*/true)) {
            return false;
        }
        out->allocPixels(surface->imageInfo());
        return surface->readPixels(*out, 0, 0);
    }
};

#if defined(SK_GANESH)
template <bool SupportBilerp> void set_ganesh_options(GrContextOptions* options) {
    set_text_options(options, SupportBilerp);
    options->fInternalMultisampleCount = 4;
}

class GaneshAtlasBackend final : public AtlasBackend {
public:
    explicit GaneshAtlasBackend(GrDirectContext* context) : fContext(context) {}

    bool supportsHWLCDSrcOver() const override {
        // Provide a constant color to the analysis, since that is matches the SkPaints used by
        // the tests and lets Ganesh correctly report LCD+src-over optimizations.
        const GrCaps* caps = fContext->priv().caps();
        GrXPFactory::AnalysisProperties result = GrPorterDuffXPFactory::SrcOverAnalysisProperties(
                SK_PMColor4fWHITE, GrProcessorAnalysisCoverage::kLCD, *caps, GrClampType::kAuto);
        return !(result & GrXPFactory::AnalysisProperties::kReadsDstInShader) ||
               caps->shaderCaps()->fDstReadInShaderSupport;
    }

    bool resetAtlas() override {
        if (!fContext->flushAndSubmit(GrSyncCpu::kYes).fSuccess) {
            return false;
        }
        GrAtlasManager* atlasManager = fContext->priv().getAtlasManager();
        if (!atlasManager) {
            return false;
        }
        atlasManager->freeAll();
        return true;
    }

    sk_sp<SkSurface> makeSurface(const SkImageInfo& info, const SkSurfaceProps& props) override {
        return SkSurfaces::RenderTarget(fContext,
                                        skgpu::Budgeted::kNo,
                                        info,
                                        /*sampleCount=*/1,
                                        kTopLeft_GrSurfaceOrigin,
                                        &props);
    }

    sk_sp<SkSurface> makeMSAASurface(const SkImageInfo& info,
                                     const SkSurfaceProps& props) override {
        const int maxSamples = fContext->maxSurfaceSampleCountForColorType(info.colorType());
        if (maxSamples < 2) {
            return nullptr;
        }
        return SkSurfaces::RenderTarget(fContext,
                                        skgpu::Budgeted::kNo,
                                        info,
                                        std::min(4, maxSamples),
                                        kTopLeft_GrSurfaceOrigin,
                                        &props);
    }

    bool flushSeedBarrier() override { return fContext->flush(GrFlushInfo()).fSuccess; }

    bool flush(bool syncToCpu) override {
        return fContext->flushAndSubmit(syncToCpu ? GrSyncCpu::kYes : GrSyncCpu::kNo).fSuccess;
    }

    std::optional<AtlasSlot> inspectSlot(const sktext::gpu::AtlasSubRun* subRun) override {
        AtlasSlot slot;
        if (!read_glyph_locator<skgpu::ganesh::Glyph>(subRun, &slot)) {
            return std::nullopt;
        }
        GrAtlasManager* atlasManager = fContext->priv().getAtlasManager();
        if (!atlasManager || !atlasManager->getViews(slot.fResolvedFormat, &slot.fNumProxies)) {
            return std::nullopt;
        }
        slot.fGeneration = atlasManager->atlasGeneration(slot.fResolvedFormat);
        return slot;
    }

    uint64_t atlasGeneration(skgpu::MaskFormat resolvedFormat) override {
        return fContext->priv().getAtlasManager()->atlasGeneration(resolvedFormat);
    }

private:
    GrDirectContext* fContext;
};
#endif  // defined(SK_GANESH)

#if defined(SK_GRAPHITE)
template <bool SupportBilerp> void set_graphite_options(skgpu::graphite::ContextOptions* options) {
    set_text_options(options, SupportBilerp);
    options->fInternalMultisampleCount = skgpu::graphite::SampleCount::k4;
    options->fMinimumPathSizeForMSAA = 0.f;
    options->fAvoidDepthMode = false;
    options->fRequireOrderedRecordings = true;
}

class GraphiteAtlasBackend final : public AtlasBackend {
public:
    explicit GraphiteAtlasBackend(skgpu::graphite::Context* context) : fContext(context) {}

    bool supportsHWLCDSrcOver() const override {
        using namespace skgpu::graphite;
        const Caps* caps = fContext->priv().caps();
        const bool hwLCDBlend = CanUseHardwareBlending(
                caps, TextureFormat::kRGBA8, SkBlendMode::kSrcOver, Coverage::kLCD);
        return hwLCDBlend || caps->getDstReadStrategy() != DstReadStrategy::kTextureCopy;
    }

    bool resetAtlas() override {
        fRecorder = fContext->makeRecorder();
        return fRecorder != nullptr;
    }

    sk_sp<SkSurface> makeSurface(const SkImageInfo& info, const SkSurfaceProps& props) override {
        return SkSurfaces::RenderTarget(fRecorder.get(), info, skgpu::Mipmapped::kNo, &props);
    }

    sk_sp<SkSurface> makeMSAASurface(const SkImageInfo& info,
                                     const SkSurfaceProps& props) override {
        // Graphite selects internal MSAA per render pass; prepareCanvas() triggers it below.
        return this->makeSurface(info, props);
    }

    void prepareCanvas(SkCanvas* canvas, bool useMSAA) override {
        if (!useMSAA) {
            return;
        }
        // Clip out a small bottom-right corner with a non-rectangular path and draw an AA stroked
        // polyline touching it so the active DrawList requires MSAA even on path-atlas strategies.
        const SkPath clipPoly = SkPathBuilder()
                                        .moveTo(0.f, 0.f)
                                        .lineTo(kSurfaceSize, 0.f)
                                        .lineTo(kSurfaceSize, kSurfaceSize - 2.f)
                                        .lineTo(kSurfaceSize - 2.f, kSurfaceSize)
                                        .lineTo(0.f, kSurfaceSize)
                                        .close()
                                        .detach();
        canvas->clipPath(clipPoly, /*doAntiAlias=*/true);

        const SkPath stroke = SkPathBuilder()
                                      .moveTo(0.f, kSurfaceSize - 3.f)
                                      .lineTo(kSurfaceSize * 0.5f, kSurfaceSize - 1.f)
                                      .lineTo(kSurfaceSize, kSurfaceSize - 3.f)
                                      .detach();
        SkPaint p;
        p.setColor(SK_ColorBLACK);
        p.setStyle(SkPaint::kStroke_Style);
        p.setStrokeWidth(2.f);
        p.setAntiAlias(true);
        canvas->drawPath(stroke, p);
    }

    bool flush(bool syncToCpu) override {
        std::unique_ptr<skgpu::graphite::Recording> recording = fRecorder->snap();
        if (!recording) {
            return false;
        }
        skgpu::graphite::InsertRecordingInfo info;
        info.fRecording = recording.get();
        if (!fContext->insertRecording(info)) {
            return false;
        }
        fContext->submit(syncToCpu ? skgpu::graphite::SyncToCpu::kYes
                                   : skgpu::graphite::SyncToCpu::kNo);
        return true;
    }

    std::optional<AtlasSlot> inspectSlot(const sktext::gpu::AtlasSubRun* subRun) override {
        AtlasSlot slot;
        if (!read_glyph_locator<skgpu::graphite::Glyph>(subRun, &slot)) {
            return std::nullopt;
        }
        auto* atlasManager = fRecorder->priv().getOrCreateAtlasProvider()->textAtlasManager();
        if (!atlasManager->getProxies(slot.fResolvedFormat, &slot.fNumProxies)) {
            return std::nullopt;
        }
        slot.fGeneration = atlasManager->atlasGeneration(slot.fResolvedFormat);
        return slot;
    }

    uint64_t atlasGeneration(skgpu::MaskFormat resolvedFormat) override {
        return fRecorder->priv().getOrCreateAtlasProvider()->textAtlasManager()->atlasGeneration(
                resolvedFormat);
    }

private:
    skgpu::graphite::Context* fContext;
    std::unique_ptr<skgpu::graphite::Recorder> fRecorder;
};
#endif  // defined(SK_GRAPHITE)

struct SeededSession {
    sk_sp<SkSurface> fSeedSurface;
    sk_sp<SkSurface> fSurface;
    sk_sp<SkSurface> fMsaaSurface;
    sk_sp<sktext::gpu::Slug> fSlug;
    SkRect fQuadBounds = SkRect::MakeEmpty();
    skgpu::MaskFormat fResolvedFormat = skgpu::MaskFormat::kA8;
    uint64_t fAtlasGen = 0;
};

// Resets the backend glyph atlas and packs it deterministically around the victim glyph at
// [64, 64 + allocW) x [64, 64 + allocH) on page 0, with sentinel glyphs filling the rest of page 0.
std::optional<SeededSession> make_seeded_session(skiatest::Reporter* reporter,
                                                 AtlasBackend* backend,
                                                 const CaseConfig& cfg,
                                                 sk_sp<SkTypeface> victimTF,
                                                 uint32_t sentinelFill) {
    if (!backend->resetAtlas()) {
        ERRORF(reporter, "failed to reset glyph atlas");
        return std::nullopt;
    }

    // All of the text draws use kSrcOver blending, but with LCD coverage that may require a dst
    // copy. A dst copy triggers a flush, which confuses this tests atlas tracking so skip the test
    // on devices that don't support HW blending and have to then use the kTextureCopy strategy.
    // TextureFormat only applies for kPlus, so use kRGBA8 as a placeholder.
    if (cfg.fUseLCDFont && !backend->supportsHWLCDSrcOver()) {
        return std::nullopt; // skip
    }

    SeededSession session;
    const SkSurfaceProps seedProps(0, cfg.fPixelGeometry);
    session.fSeedSurface = backend->makeSurface(SkImageInfo::MakeN32Premul(16, 16), seedProps);
    REPORTER_ASSERT(reporter, session.fSeedSurface);

    uint32_t surfaceFlags = 0;
#if !defined(SK_DISABLE_SDF_TEXT)
    if (cfg.fKind == SubRunKind::kSDFT) {
        surfaceFlags |= SkSurfaceProps::kUseDeviceIndependentFonts_Flag;
    }
#endif
    const SkSurfaceProps testProps(surfaceFlags, cfg.fPixelGeometry);
    sk_sp<SkColorSpace> cs = cfg.fLinearColorSpace ? SkColorSpace::MakeSRGBLinear() : nullptr;
    const SkImageInfo testInfo = SkImageInfo::Make(
            kSurfaceSize, kSurfaceSize, kN32_SkColorType, kPremul_SkAlphaType, cs);
    session.fSurface = backend->makeSurface(testInfo, testProps);
    session.fMsaaSurface = backend->makeMSAASurface(testInfo, testProps);
    REPORTER_ASSERT(reporter, session.fSurface);
    if (!session.fSeedSurface || !session.fSurface) {
        return std::nullopt;
    }

    // Build the victim Slug on the target surface so it gets the intended SubRun kind.
    SkScalar victimFontSize = 16.f;
    int expectedSrcPadding = cfg.fExpectBilerp ? 1 : 0;
    int allocW = cfg.fVictim.fWidth + 2 * expectedSrcPadding;
    int allocH = cfg.fVictim.fHeight + 2 * expectedSrcPadding;
    if (cfg.fKind == SubRunKind::kTransformedMask) {
        // Exceed fGlyphsAsPathsFontSize so DirectMask and SDFT are skipped; because
        // FixedMaskTypeface has neither paths nor drawables, it lands in TransformedMaskSubRun.
        victimFontSize = 400.f;
        expectedSrcPadding = 1;
        allocW = cfg.fVictim.fWidth + 2;
        allocH = cfg.fVictim.fHeight + 2;
    }
#if !defined(SK_DISABLE_SDF_TEXT)
    else if (cfg.fKind == SubRunKind::kSDFT) {
        // Matches kSmallDFFontLimit (32) so strikeToSourceScale == 1.0 and creationMatrix == I.
        victimFontSize = 32.f;
        expectedSrcPadding = SK_DistanceFieldInset;
        allocW = cfg.fVictim.fWidth + 2 * SK_DistanceFieldPad;
        allocH = cfg.fVictim.fHeight + 2 * SK_DistanceFieldPad;
    }
#endif

    SkFont victimFont = make_mask_font(std::move(victimTF), victimFontSize, cfg.fUseLCDFont);
    const SkGlyphID victimIDs[] = {kVictimGlyphID};
    sk_sp<SkTextBlob> victimBlob = make_glyph_blob(victimFont, victimIDs);

    SkPaint paint;
    paint.setColor(SK_ColorWHITE);
    session.fSlug = sktext::gpu::Slug::ConvertBlob(
            session.fSurface->getCanvas(), *victimBlob, {0, 0}, paint);
    REPORTER_ASSERT(reporter, session.fSlug != nullptr);
    if (!session.fSlug) {
        return std::nullopt;
    }

    const auto* slugImpl = static_cast<const sktext::gpu::SlugImpl*>(session.fSlug.get());
    const sktext::gpu::AtlasSubRun* subRun =
            sktext::gpu::TextBlobTools::FirstSubRun(slugImpl->subRuns().get());
    REPORTER_ASSERT(reporter, subRun != nullptr && subRun->glyphCount() == 1);
    if (!subRun) {
        return std::nullopt;
    }
    const sktext::gpu::AtlasSubRun::GlyphParams params = subRun->glyphParams();
    if (cfg.fKind == SubRunKind::kDirectMask) {
        REPORTER_ASSERT(reporter, subRun->canDrawDirect());
    } else if (cfg.fKind == SubRunKind::kTransformedMask) {
        REPORTER_ASSERT(reporter, !subRun->canDrawDirect() && !params.isSDF);
    }
#if !defined(SK_DISABLE_SDF_TEXT)
    else if (cfg.fKind == SubRunKind::kSDFT) {
        REPORTER_ASSERT(reporter, params.isSDF && params.isLCD == cfg.fUseLCDFont);
    }
#endif
    REPORTER_ASSERT(reporter,
                    subRun->maskFormat() == sktext::gpu::FormatFromSkGlyph(cfg.fVictim.fFormat));

    auto [bounds, _] = subRun->vertexFiller().boundsAndDeviceMatrix(
            SkMatrix::I(), slugImpl->origin(), /*supportBilerpAtlas=*/true);
    session.fQuadBounds = bounds;
    REPORTER_ASSERT(reporter, !session.fQuadBounds.isEmpty());

    // Build direct-mask sentinel glyphs sized so their allocated atlas rects pack tightly around
    // the victim glyph in plot (0, 0) via RectanizerSkyline.
    const int sentinelPad = cfg.fExpectBilerp ? 1 : 0;
    std::vector<GlyphSpec> sentinelSpecs(1);  // index 0 reserved for missing glyph
    std::vector<SkGlyphID> beforeIDs;
    std::vector<SkGlyphID> afterIDs;
    auto addSentinel = [&](std::vector<SkGlyphID>* list, int slotW, int slotH) {
        SkASSERT(slotW > 2 * sentinelPad && slotH > 2 * sentinelPad);
        const SkGlyphID id = SkTo<SkGlyphID>(sentinelSpecs.size());
        sentinelSpecs.push_back(GlyphSpec{slotW - 2 * sentinelPad,
                                          slotH - 2 * sentinelPad,
                                          cfg.fSentinelFormat,
                                          sentinelFill});
        list->push_back(id);
    };

    // Top band: [0, 256) x [0, 64).
    for (int i = 0; i < 4; ++i) {
        addSentinel(&beforeIDs, 64, kVictimSlotOrigin);
    }
    // Left neighbor: [0, 64) x [64, 64 + allocH).
    addSentinel(&beforeIDs, kVictimSlotOrigin, allocH);
    // Right neighbor: [64 + allocW, 256) x [64, 64 + allocH).
    addSentinel(&afterIDs, kPlotSize - kVictimSlotOrigin - allocW, allocH);
    // Bottom band: [0, 256) x [64 + allocH, 256).
    const int bottomH = kPlotSize - kVictimSlotOrigin - allocH;
    addSentinel(&afterIDs, 128, bottomH);
    addSentinel(&afterIDs, 128, bottomH);
    // For A8, page 0 is 512x512 (4 plots); fill the remaining 3 plots so far overshoots also hit
    // sentinel texels.
    if (sktext::gpu::FormatFromSkGlyph(cfg.fSentinelFormat) == skgpu::MaskFormat::kA8) {
        for (int i = 0; i < 12; ++i) {
            addSentinel(&afterIDs, 128, 128);
        }
    }

    SkFont sentinelFont = make_mask_font(sk_make_sp<FixedMaskTypeface>(std::move(sentinelSpecs)),
                                         16.f,
                                         cfg.fSentinelFormat == SkMask::kLCD16_Format);

    SkCanvas* seedCanvas = session.fSeedSurface->getCanvas();
    seedCanvas->clear(SK_ColorBLACK);
    seedCanvas->drawTextBlob(make_glyph_blob(sentinelFont, beforeIDs), 0.f, 0.f, paint);
    REPORTER_ASSERT(reporter, backend->flushSeedBarrier());
    session.fSlug->draw(seedCanvas, paint);
    REPORTER_ASSERT(reporter, backend->flushSeedBarrier());
    seedCanvas->drawTextBlob(make_glyph_blob(sentinelFont, afterIDs), 0.f, 0.f, paint);

    // Flush and submit the seed draws so all atlas uploads are materialized (including in Ganesh,
    // which populates GlyphVector backend data at flush time).
    if (!backend->flush(/*syncToCpu=*/false)) {
        ERRORF(reporter, "failed to flush seed draws");
        return std::nullopt;
    }

    // Verify the victim glyph landed at the expected interior slot on page 0.
    std::optional<AtlasSlot> slot = backend->inspectSlot(subRun);
    REPORTER_ASSERT(reporter, slot.has_value());
    if (!slot) {
        return std::nullopt;
    }
    const SkIPoint expectedTopLeft = {kVictimSlotOrigin + expectedSrcPadding,
                                      kVictimSlotOrigin + expectedSrcPadding};
    REPORTER_ASSERT(reporter,
                    slot->fPageIndex == 0 && slot->fTopLeft == expectedTopLeft,
                    "victim atlas slot page=%u pos=(%d,%d), expected page=0 pos=(%d,%d)",
                    slot->fPageIndex,
                    slot->fTopLeft.x(),
                    slot->fTopLeft.y(),
                    expectedTopLeft.x(),
                    expectedTopLeft.y());
    REPORTER_ASSERT(reporter, slot->fNumProxies == 1, "numProxies=%u", slot->fNumProxies);
    session.fResolvedFormat = slot->fResolvedFormat;
    session.fAtlasGen = slot->fGeneration;
    return session;
}

SkMatrix make_centered_transform(const SkRect& quadBounds,
                                 const SkMatrix& linear,
                                 SkPoint dstCenter) {
    const SkPoint srcCenter = {quadBounds.centerX(), quadBounds.centerY()};
    SkMatrix m;
    m.setTranslate(-srcCenter.x(), -srcCenter.y());
    m.postConcat(linear);
    m.postTranslate(dstCenter.x(), dstCenter.y());
    return m;
}

// Places transformed quads onto the test surface without overlapping each other (with at least
// kPad pixels of separation so even 2x2 fragment helper quads stay disjoint) while preserving each
// quad's exact fractional center offset.
class QuadPacker {
public:
    static constexpr float kPad = 2.f;
    static constexpr float kMaxX = kSurfaceSize - kPad;
    // Leave the bottom rows clear of Graphite's MSAA-triggering clip/stroke in prepareCanvas().
    static constexpr float kMaxY = kSurfaceSize - 6.f;

    QuadPacker(skiatest::Reporter* reporter, const SkRect& quadBounds)
            : fReporter(reporter)
            , fLocalBounds(quadBounds.makeOffset(-quadBounds.centerX(), -quadBounds.centerY())) {}

    SkPoint place(const SkMatrix& linear, SkPoint fracOffset) {
        SkASSERT(!linear.hasPerspective());
        const SkRect mapped = linear.mapRect(fLocalBounds);
        float dstX = std::ceil(fCurX - mapped.fLeft - fracOffset.x()) + fracOffset.x();
        if (dstX + mapped.fRight > kMaxX) {
            fCurX = kPad;
            fCurY += fRowH + kPad;
            fRowH = 0.f;
            dstX = std::ceil(fCurX - mapped.fLeft - fracOffset.x()) + fracOffset.x();
        }
        const float dstY = std::ceil(fCurY - mapped.fTop - fracOffset.y()) + fracOffset.y();
        REPORTER_ASSERT(fReporter,
                        dstX + mapped.fRight <= kMaxX && dstY + mapped.fBottom <= kMaxY,
                        "quad overflowed %dx%d test surface",
                        kSurfaceSize,
                        kSurfaceSize);
        fCurX = std::ceil(dstX + mapped.fRight) + kPad;
        fRowH = std::max(fRowH, std::ceil(dstY + mapped.fBottom) - fCurY);
        return {dstX, dstY};
    }

private:
    skiatest::Reporter* fReporter;
    SkRect fLocalBounds;
    float fCurX = kPad;
    float fCurY = kPad;
    float fRowH = 0.f;
};

bool has_white_in_neighborhood(const SkBitmap& bm, int x, int y) {
    const int x0 = std::max(0, x - 1);
    const int x1 = std::min(bm.width() - 1, x + 1);
    const int y0 = std::max(0, y - 1);
    const int y1 = std::min(bm.height() - 1, y + 1);
    for (int ny = y0; ny <= y1; ++ny) {
        for (int nx = x0; nx <= x1; ++nx) {
            if (bm.getColor(nx, ny) == SK_ColorWHITE) {
                return true;
            }
        }
    }
    return false;
}

bool is_benign_interior_diff(
        const SkBitmap& cleanBM, int x, int y, SkColor clean, SkColor poisoned) {
    // Allow a per-channel tolerance (up to 20) for interior pixels above 0xA0 that have a solid
    // white pixel in their 8-pixel neighborhood (e.g. centered SDF glyphs), while remaining exact
    // when channels are expected to be 0 or outside the glyph interior (background, outer edges,
    // empty victims, and non-white mask glyphs).
    //
    // This prevents flakes from non-deterministic sampling of interior regions, but because the
    // glyphs are all structured to have a zero-filled padded boundary that is also covered by the
    // glyph's 2 triangles, so long as those remain zero (e.g. not sampling the poison), any
    // deviation on the interior of the glyph quad is benign.
    constexpr int kMinInteriorChannel = 0xA0;
    constexpr int kMaxInteriorChannelDiff = 20;
    const int cA = SkColorGetA(clean);
    const int cR = SkColorGetR(clean);
    const int cG = SkColorGetG(clean);
    const int cB = SkColorGetB(clean);
    if (cA != 0xFF ||
        cR <= kMinInteriorChannel ||
        cG <= kMinInteriorChannel ||
        cB <= kMinInteriorChannel) {
        // The pixel is too dark, so not likely to be on the edge of the center SDF region, so
        // keep it stricter.
        return false;
    }
    if (SkColorGetA(poisoned) != 0xFF ||
        std::abs(cR - static_cast<int>(SkColorGetR(poisoned))) > kMaxInteriorChannelDiff ||
        std::abs(cG - static_cast<int>(SkColorGetG(poisoned))) > kMaxInteriorChannelDiff ||
        std::abs(cB - static_cast<int>(SkColorGetB(poisoned))) > kMaxInteriorChannelDiff) {
        // Non-deterministic rendering shouldn't be changing it that much, so fail if it's exceeds
        // the max channel diff.
        return false;
    }
    // If there is solid white in the 1px neighborhood, then the pixel is assumed to be touching the
    // central region of the glyph. At the boundary of that region during minification, values
    // are not always consistent, even though the glyph sampling is not bleeding (since the further
    // out pixels remain exact-matched).
    return has_white_in_neighborhood(cleanBM, x, y);
}

void compare_bitmaps(skiatest::Reporter* reporter,
                     const SkBitmap& cleanBM,
                     const SkBitmap& poisonedBM,
                     RasterExpectation expectation) {
    constexpr int kMaxFuzzyPixels = 2;
    bool anyNonBlack = false;
    int fuzzyCount = 0;
    int mismatchCount = 0;
    for (int y = 0; y < cleanBM.height(); ++y) {
        for (int x = 0; x < cleanBM.width(); ++x) {
            const SkColor c = cleanBM.getColor(x, y);
            const SkColor p = poisonedBM.getColor(x, y);
            if (c != SK_ColorBLACK) {
                anyNonBlack = true;
            }
            if (c != p) {
                if (fuzzyCount < kMaxFuzzyPixels && is_benign_interior_diff(cleanBM, x, y, c, p)) {
                    ++fuzzyCount;
                } else {
                    if (mismatchCount < 4) {
                        ERRORF(reporter,
                               "atlas leak at (%d,%d): clean=0x%08X poisoned=0x%08X",
                               x,
                               y,
                               c,
                               p);
                    }
                    ++mismatchCount;
                }
            }
        }
    }
    if (mismatchCount > 0) {
        ERRORF(reporter,
               "total leaked pixels: %d (tolerated interior fuzzy pixels: %d)",
               mismatchCount,
               fuzzyCount);
        SkString uri;
        if (ToolUtils::BitmapToBase64DataURI(cleanBM, &uri)) {
            SkDebugf("clean: %s\n", uri.c_str());
        } else {
            SkDebugf("failed to encode clean image: %s\n", uri.c_str());
        }
        if (ToolUtils::BitmapToBase64DataURI(poisonedBM, &uri)) {
            SkDebugf("poisoned: %s\n", uri.c_str());
        } else {
            SkDebugf("failed to encode poisoned image: %s\n", uri.c_str());
        }
    }
    if (expectation == RasterExpectation::kSomeNonBlack) {
        REPORTER_ASSERT(reporter, anyNonBlack, "expected Slug to rasterize at least one pixel");
    } else if (expectation == RasterExpectation::kAllBlack) {
        REPORTER_ASSERT(reporter, !anyNonBlack, "expected Slug draw to be dropped");
    }
}

void run_case_draws(skiatest::Reporter* reporter,
                    AtlasBackend* backend,
                    const CaseConfig& cfg,
                    SkSpan<const DrawCase> draws) {
    skiatest::ReporterContext ctx(reporter, cfg.fName);
    static_assert(kVictimGlyphID == 1);
    auto victimTF = sk_make_sp<FixedMaskTypeface>(std::vector<GlyphSpec>{{}, cfg.fVictim});

    struct Rendered {
        SkBitmap fBitmap;
        bool fValid = false;
    };
    // Run clean and poisoned passes sequentially so a single GrAtlasManager (Ganesh) can be reset
    // between them; Graphite similarly spins up a fresh Recorder per pass.
    std::vector<Rendered> cleanResults(draws.size() * 2);

    auto renderPass = [&](uint32_t sentinelFill, bool isPoisoned) -> bool {
        auto session = make_seeded_session(reporter, backend, cfg, victimTF, sentinelFill);
        if (!session) {
            return false;
        }
        for (size_t di = 0; di < draws.size(); ++di) {
            for (int mi = 0; mi < 2; ++mi) {
                const bool useMSAA = (mi == 1);
                if (useMSAA && !session->fMsaaSurface) {
                    continue;
                }
                skiatest::ReporterContext sub(
                        reporter,
                        SkStringPrintf("%s_%s", draws[di].fLabel, useMSAA ? "msaa" : "single"));

                SkSurface* surface =
                        useMSAA ? session->fMsaaSurface.get() : session->fSurface.get();
                SkCanvas* canvas = surface->getCanvas();
                canvas->clear(SK_ColorBLACK);
                canvas->save();
                backend->prepareCanvas(canvas, useMSAA);
                draws[di].fDraw(canvas, session->fSlug.get(), session->fQuadBounds);
                canvas->restore();

                SkBitmap bm;
                const bool ok = backend->flushAndRead(surface, &bm);
                REPORTER_ASSERT(reporter, ok);
                REPORTER_ASSERT(
                        reporter,
                        backend->atlasGeneration(session->fResolvedFormat) == session->fAtlasGen,
                        "atlas was unexpectedly evicted during test");

                const size_t idx = di * 2 + mi;
                if (!isPoisoned) {
                    cleanResults[idx] = {std::move(bm), ok};
                } else if (ok && cleanResults[idx].fValid) {
                    RasterExpectation exp = draws[di].fExpectation;
                    if (exp == RasterExpectation::kSomeNonBlackSingleSampled) {
                        exp = useMSAA ? RasterExpectation::kAny : RasterExpectation::kSomeNonBlack;
                    }
                    compare_bitmaps(reporter, cleanResults[idx].fBitmap, bm, exp);
                }
            }
        }
        return true;
    };

    if (renderPass(cfg.fCleanSentinelFill, /*isPoisoned=*/false)) {
        renderPass(cfg.fPoisonedSentinelFill, /*isPoisoned=*/true);
    }
}

void run_transformed_case(skiatest::Reporter* reporter,
                          AtlasBackend* backend,
                          const CaseConfig& cfg) {
    const bool isEmptyVictim = cfg.fVictim.fFill == 0 && cfg.fVictim.fCenterRect.isEmpty();
    const RasterExpectation expectDrawn =
            isEmptyVictim ? RasterExpectation::kAny : RasterExpectation::kSomeNonBlack;
    // A 1x1 padded glyph scaled to <= 0.25 can cover a 4x MSAA sample without covering the pixel
    // center; extrapolating the UV to the pixel center lands >= 0.5 texels outside the glyph. On
    // backends that include the 1px transparent padding ring in their clamp bounds (Ganesh), every
    // such sample legitimately clamps to the zero-padded border and resolves to black.
    const bool isUnitGlyph = cfg.fVictim.fWidth == 1 && cfg.fVictim.fHeight == 1;
    const RasterExpectation expectTinyScale =
            (!isEmptyVictim && isUnitGlyph) ? RasterExpectation::kSomeNonBlackSingleSampled
                                            : expectDrawn;

    SkPaint paint;
    paint.setColor(SK_ColorWHITE);

    // Standard 1x, 2x, and 4x MSAA sample positions plus pixel corner.
    static constexpr SkPoint kSampleOffsets[] = {
            {0.5f, 0.5f},
            {0.375f, 0.125f},
            {0.875f, 0.375f},
            {0.125f, 0.625f},
            {0.625f, 0.875f},
            {0.25f, 0.25f},
            {0.75f, 0.75f},
            {0.0f, 0.0f},
    };

    const DrawCase kDraws[] = {
            // 1. Uniform tiny scales swept across subpixel positions and exact MSAA sample
            //    locations so subsamples trigger pixel-center extrapolation well past any glyph
            //    padding.
            {"tiny_scale",
             expectTinyScale,
             [&](SkCanvas* canvas, const sktext::gpu::Slug* slug, const SkRect& qb) {
                 QuadPacker packer(reporter, qb);
                 const float kGridScales[] = {0.25f, 0.05f, 0.02f};
                 for (float s : kGridScales) {
                     const SkMatrix linear = SkMatrix::Scale(s, s);
                     for (int iy = 0; iy < 8; ++iy) {
                         for (int ix = 0; ix < 8; ++ix) {
                             const SkPoint dst =
                                     packer.place(linear, {(ix + 0.5f) / 8.f, (iy + 0.5f) / 8.f});
                             canvas->save();
                             canvas->setMatrix(make_centered_transform(qb, linear, dst));
                             slug->draw(canvas, paint);
                             canvas->restore();
                         }
                     }
                 }

                 // Extreme scales and mirrored signs centered on exact sample offsets (both min and
                 // max clamp bounds are hit even when the quad is sub-texel).
                 const SkV2 kExtremeScales[] = {
                         {0.005f, 0.005f},
                         {1e-3f, 1e-3f},
                         {1e-4f, 1e-4f},
                         {1e-5f, 1e-5f},
                         {-0.02f, 0.02f},
                         {0.02f, -0.02f},
                         {-0.02f, -0.02f},
                 };
                 for (const SkV2& scale : kExtremeScales) {
                     const SkMatrix linear = SkMatrix::Scale(scale.x, scale.y);
                     for (const SkPoint& offset : kSampleOffsets) {
                         const SkPoint dst = packer.place(linear, offset);
                         canvas->save();
                         canvas->setMatrix(make_centered_transform(qb, linear, dst));
                         slug->draw(canvas, paint);
                         canvas->restore();
                     }
                 }
             }},

            // 2. Anisotropic tiny scales, extreme skew, and rotations. Even without MSAA,
            //    anisotropic downscales push SDF 2x2 helper-lane derivatives across neighboring atlas
            //    entries.
            {"anisotropic_and_skew",
             RasterExpectation::kAny,
             [&](SkCanvas* canvas, const sktext::gpu::Slug* slug, const SkRect& qb) {
                 QuadPacker packer(reporter, qb);
                 const SkV2 kAniso[] = {
                         {0.01f, 1.5f},
                         {1.5f, 0.01f},
                         {0.002f, 1.0f},
                         {1.0f, 0.002f},
                         {-0.01f, 1.5f},
                         {1.5f, -0.01f},
                         {0.25f, 1.0f},
                         {1.0f, 0.25f},
                 };
                 for (const SkV2& scale : kAniso) {
                     const SkMatrix linear = SkMatrix::Scale(scale.x, scale.y);
                     for (int k = 0; k < 4; ++k) {
                         const float frac = (k + 0.5f) / 4.f;
                         const SkPoint dst = packer.place(linear, {frac, 0.375f});
                         canvas->save();
                         canvas->setMatrix(make_centered_transform(qb, linear, dst));
                         slug->draw(canvas, paint);
                         canvas->restore();
                     }
                 }

                 // Skewed and rotated draws.
                 const SkMatrix kSkewRot[] = {
                         SkMatrix::Concat(SkMatrix::Scale(0.1f, 0.1f), SkMatrix::Skew(15.f, 0)),
                         SkMatrix::Concat(SkMatrix::Scale(0.1f, 0.1f), SkMatrix::Skew(0, 15.f)),
                         SkMatrix::Concat(SkMatrix::RotateDeg(30.f), SkMatrix::Scale(0.05f, 0.05f)),
                         SkMatrix::Concat(SkMatrix::RotateDeg(45.f), SkMatrix::Scale(0.25f, 0.25f)),
                         SkMatrix::Concat(SkMatrix::RotateDeg(135.f),
                                          SkMatrix::Scale(0.05f, 0.05f)),
                         SkMatrix::RotateDeg(37.f),
                 };
                 for (const SkMatrix& linear : kSkewRot) {
                     const SkPoint dst = packer.place(linear, {0.375f, 0.125f});
                     canvas->save();
                     canvas->setMatrix(make_centered_transform(qb, linear, dst));
                     slug->draw(canvas, paint);
                     canvas->restore();
                 }
             }},

            // 3. Perspective projections: strongly pinched trapezoids on all four sides (driving
            //    local scale arbitrarily small while keeping w > 0), moderate perspective (keeping
            //    SDF LCD pixelGeometryDelta enabled), near-zero w, and a quad crossing w = 0.
            {"perspective",
             expectDrawn,
             [&](SkCanvas* canvas, const sktext::gpu::Slug* slug, const SkRect& qb) {
                 const SkPoint src[4] = {
                         {qb.fLeft, qb.fTop},
                         {qb.fRight, qb.fTop},
                         {qb.fRight, qb.fBottom},
                         {qb.fLeft, qb.fBottom},
                 };
                 auto drawPoly = [&](SkPoint p0, SkPoint p1, SkPoint p2, SkPoint p3) {
                     const SkPoint dst[4] = {p0, p1, p2, p3};
                     SkMatrix m;
                     if (m.setPolyToPoly(src, dst)) {
                         canvas->save();
                         canvas->setMatrix(m);
                         slug->draw(canvas, paint);
                         canvas->restore();
                     }
                 };
                 // Pinched right, left, bottom, top, and an ultra-thin sliver hitting 0.375.
                 drawPoly({2, 2}, {26, 10.f}, {26, 10.2f}, {2, 18});
                 drawPoly({28, 10.f}, {52, 2}, {52, 18}, {28, 10.2f});
                 drawPoly({2, 22}, {18, 22}, {10.2f, 46}, {10.f, 46});
                 drawPoly({28.f, 22}, {28.2f, 22}, {36, 46}, {20, 46});
                 drawPoly({40, 22}, {58, 30.365f}, {58, 30.385f}, {40, 38});
                 // Moderate trapezoid so min scale stays above 1 / kLCDOffsetLimit for SDF LCD.
                 drawPoly({40, 40}, {56, 44.f}, {56, 52.f}, {40, 56});

                 // Explicit perspective matrices with small positive w and crossing w = 0.
                 // Clip the w = 0 crossing quad to its own disjoint tile since its w > 0 half
                 // projects arbitrarily far to the left; place the other two in separate non-
                 // overlapping regions below the trapezoids (y > 56).
                 const struct {
                     float fPerspX;
                     float fPerspY;
                     SkPoint fTranslate;
                     SkRect fClip;
                 } kPersp[] = {
                         {0.2f,
                          0.05f,
                          {54.375f, 100.125f},
                          SkRect::MakeLTRB(2.f, 62.f, 66.f, 150.f)},
                         {-0.95f / qb.width(), 0.f, {80.25f, 106.25f}, SkRect::MakeEmpty()},
                         {-1.5f / qb.width(), 0.f, {114.5f, 106.5f}, SkRect::MakeEmpty()},
                 };
                 for (const auto& pk : kPersp) {
                     SkMatrix p = SkMatrix::I();
                     p.setPerspX(pk.fPerspX);
                     p.setPerspY(pk.fPerspY);
                     canvas->save();
                     if (!pk.fClip.isEmpty()) {
                         canvas->clipRect(pk.fClip);
                     }
                     canvas->setMatrix(make_centered_transform(qb, p, pk.fTranslate));
                     slug->draw(canvas, paint);
                     canvas->restore();
                 }
             }},

            // 4. Fractional translations across moderate downscale and magnification, checking
            //    linear filtering inset (kLinearInset) and SDF LCD +/- subpixel offsets.
            {"fractional_and_magnified",
             expectDrawn,
             [&](SkCanvas* canvas, const sktext::gpu::Slug* slug, const SkRect& qb) {
                 QuadPacker packer(reporter, qb);
                 const float kScales[] = {0.25f, 0.5f, 1.0f, 3.0f};
                 for (float s : kScales) {
                     const SkMatrix linear = SkMatrix::Scale(s, s);
                     for (int fi = 0; fi < 4; ++fi) {
                         const float frac = 0.125f + 0.25f * fi;
                         const SkPoint dst = packer.place(linear, {frac, 1.f - frac});
                         canvas->save();
                         canvas->setMatrix(make_centered_transform(qb, linear, dst));
                         slug->draw(canvas, paint);
                         canvas->restore();
                     }
                 }
             }},
    };

    run_case_draws(reporter, backend, cfg, kDraws);
}

// DirectMaskSubRun glyphs with fSupportBilerpFromGlyphAtlas enabled have 1px atlas padding, and
// Slugs may be redrawn under arbitrary transforms. Confirm clamping prevents leaking neighboring
// atlas entries across A8 (including a 1x1 glyph), LCD16, and ARGB color masks.
void test_direct_mask_bilerp(skiatest::Reporter* reporter, AtlasBackend* backend) {
    const CaseConfig kCases[] = {
            {"a8_16x16",
             SubRunKind::kDirectMask,
             {16, 16, SkMask::kA8_Format, 0x20},
             SkMask::kA8_Format,
             0x00,
             0xFF,
             kUnknown_SkPixelGeometry,
             /*fUseLCDFont=*/false,
             /*fLinearColorSpace=*/false,
             /*fExpectBilerp=*/true},
            {"a8_1x1",
             SubRunKind::kDirectMask,
             {1, 1, SkMask::kA8_Format, 0x20},
             SkMask::kA8_Format,
             0x00,
             0xFF,
             kUnknown_SkPixelGeometry,
             /*fUseLCDFont=*/false,
             /*fLinearColorSpace=*/false,
             /*fExpectBilerp=*/true},
            {"lcd16_16x16",
             SubRunKind::kDirectMask,
             {16, 16, SkMask::kLCD16_Format, SkPack888ToRGB16(0, 64, 0)},
             SkMask::kLCD16_Format,
             0,
             SkPack888ToRGB16(255, 0, 255),
             kRGB_H_SkPixelGeometry,
             /*fUseLCDFont=*/true,
             /*fLinearColorSpace=*/false,
             /*fExpectBilerp=*/true},
            {"argb_16x16",
             SubRunKind::kDirectMask,
             {16, 16, SkMask::kARGB32_Format, SkPackARGB32(0xFF, 0, 0xFF, 0)},
             SkMask::kARGB32_Format,
             0,
             SkPackARGB32(0xFF, 0xFF, 0, 0),
             kUnknown_SkPixelGeometry,
             /*fUseLCDFont=*/false,
             /*fLinearColorSpace=*/false,
             /*fExpectBilerp=*/true},
            {"argb_1x1",
             SubRunKind::kDirectMask,
             {1, 1, SkMask::kARGB32_Format, SkPackARGB32(0xFF, 0, 0xFF, 0)},
             SkMask::kARGB32_Format,
             0,
             SkPackARGB32(0xFF, 0xFF, 0, 0),
             kUnknown_SkPixelGeometry,
             /*fUseLCDFont=*/false,
             /*fLinearColorSpace=*/false,
             /*fExpectBilerp=*/true},
    };
    for (const CaseConfig& cfg : kCases) {
        run_transformed_case(reporter, backend, cfg);
    }
}

// Even without fSupportBilerpFromGlyphAtlas, TransformedMaskSubRun Slugs can be redrawn under
// arbitrary transforms and must clamp to their own glyph rect. Unpadded DirectMaskSubRun Slugs
// must also remain leak-free at integer translations (including with MSAA) and be dropped for
// non-integer/scaled/perspective draws.
void test_transformed_mask(skiatest::Reporter* reporter, AtlasBackend* backend) {
    const CaseConfig kCases[] = {
            {"a8_16x16",
             SubRunKind::kTransformedMask,
             {16, 16, SkMask::kA8_Format, 0x20},
             SkMask::kA8_Format,
             0x00,
             0xFF},
            {"a8_1x1",
             SubRunKind::kTransformedMask,
             {1, 1, SkMask::kA8_Format, 0x20},
             SkMask::kA8_Format,
             0x00,
             0xFF},
            {"argb_16x16",
             SubRunKind::kTransformedMask,
             {16, 16, SkMask::kARGB32_Format, SkPackARGB32(0xFF, 0, 0xFF, 0)},
             SkMask::kARGB32_Format,
             0,
             SkPackARGB32(0xFF, 0xFF, 0, 0)},
    };
    for (const CaseConfig& cfg : kCases) {
        run_transformed_case(reporter, backend, cfg);
    }

    // Unpadded DirectMaskSubRun (srcPadding = 0) with fSupportBilerpFromGlyphAtlas = false.
    const CaseConfig kDirectCfg = {"direct_no_bilerp",
                                   SubRunKind::kDirectMask,
                                   {16, 16, SkMask::kA8_Format, 0x20},
                                   SkMask::kA8_Format,
                                   0x00,
                                   0xFF};
    SkPaint paint;
    paint.setColor(SK_ColorWHITE);
    const DrawCase kDirectDraws[] = {
            {"int_translate",
             RasterExpectation::kSomeNonBlack,
             [&](SkCanvas* canvas, const sktext::gpu::Slug* slug, const SkRect&) {
                 canvas->translate(12.f, 16.f);
                 slug->draw(canvas, paint);
             }},
            {"non_direct_dropped",
             RasterExpectation::kAllBlack,
             [&](SkCanvas* canvas, const sktext::gpu::Slug* slug, const SkRect&) {
                 canvas->save();
                 canvas->translate(12.5f, 16.f);
                 slug->draw(canvas, paint);
                 canvas->restore();
                 canvas->save();
                 canvas->scale(0.02f, 0.02f);
                 slug->draw(canvas, paint);
                 canvas->restore();
                 canvas->save();
                 SkMatrix p = SkMatrix::I();
                 p.setPerspX(0.1f);
                 canvas->setMatrix(p);
                 slug->draw(canvas, paint);
                 canvas->restore();
             }},
    };
    run_case_draws(reporter, backend, kDirectCfg, kDirectDraws);
}

#if !defined(SK_DISABLE_SDF_TEXT)
// SDFTSubRun glyphs share the A8 atlas with unpadded direct-mask glyphs and sample with linear
// filtering (plus +/- subpixel offsets for LCD and screen-space derivatives across 2x2 quads).
// Confirm clamping keeps both grayscale and LCD SDF text within the glyph's own padded rect.
void test_sdf(skiatest::Reporter* reporter, AtlasBackend* backend) {
    const GlyphSpec kCenteredVictim = {16,
                                       16,
                                       SkMask::kA8_Format,
                                       /*fFill=*/0x00,
                                       SkIRect::MakeLTRB(4, 4, 12, 12),
                                       /*fCenterFill=*/0xFF};
    const GlyphSpec kEmptyVictim = {16, 16, SkMask::kA8_Format, /*fFill=*/0x00};

    const CaseConfig kCases[] = {
            {"sdf_centered", SubRunKind::kSDFT, kCenteredVictim, SkMask::kA8_Format, 0x00, 0xFF},
            {"sdf_empty", SubRunKind::kSDFT, kEmptyVictim, SkMask::kA8_Format, 0x00, 0xFF},
            {"sdf_linear_cs",
             SubRunKind::kSDFT,
             kCenteredVictim,
             SkMask::kA8_Format,
             0x00,
             0xFF,
             kUnknown_SkPixelGeometry,
             /*fUseLCDFont=*/false,
             /*fLinearColorSpace=*/true},
            {"sdf_lcd_rgb_h",
             SubRunKind::kSDFT,
             kCenteredVictim,
             SkMask::kA8_Format,
             0x00,
             0xFF,
             kRGB_H_SkPixelGeometry,
             /*fUseLCDFont=*/true},
            {"sdf_lcd_bgr_h",
             SubRunKind::kSDFT,
             kCenteredVictim,
             SkMask::kA8_Format,
             0x00,
             0xFF,
             kBGR_H_SkPixelGeometry,
             /*fUseLCDFont=*/true},
            {"sdf_lcd_rgb_v",
             SubRunKind::kSDFT,
             kCenteredVictim,
             SkMask::kA8_Format,
             0x00,
             0xFF,
             kRGB_V_SkPixelGeometry,
             /*fUseLCDFont=*/true},
            {"sdf_lcd_linear_cs",
             SubRunKind::kSDFT,
             kCenteredVictim,
             SkMask::kA8_Format,
             0x00,
             0xFF,
             kRGB_H_SkPixelGeometry,
             /*fUseLCDFont=*/true,
             /*fLinearColorSpace=*/true},
    };
    for (const CaseConfig& cfg : kCases) {
        run_transformed_case(reporter, backend, cfg);
    }
}
#endif  // !defined(SK_DISABLE_SDF_TEXT)

}  // namespace

#if defined(SK_GANESH)
DEF_GANESH_TEST_FOR_CONTEXTS(GlyphAtlasClamp_DirectMask_Bilerp_Ganesh,
                             skgpu::IsRenderingContext,
                             reporter,
                             ctxInfo,
                             set_ganesh_options<true>,
                             CtsEnforcement::kNever) {
    GrDirectContext* dContext = ctxInfo.directContext();
    if (dContext->supportsProtectedContent()) {
        return;
    }
    GaneshAtlasBackend backend(dContext);
    test_direct_mask_bilerp(reporter, &backend);
}

DEF_GANESH_TEST_FOR_CONTEXTS(GlyphAtlasClamp_TransformedMask_Ganesh,
                             skgpu::IsRenderingContext,
                             reporter,
                             ctxInfo,
                             set_ganesh_options<false>,
                             CtsEnforcement::kNever) {
    GrDirectContext* dContext = ctxInfo.directContext();
    if (dContext->supportsProtectedContent()) {
        return;
    }
    GaneshAtlasBackend backend(dContext);
    test_transformed_mask(reporter, &backend);
}

#if !defined(SK_DISABLE_SDF_TEXT)
DEF_GANESH_TEST_FOR_CONTEXTS(GlyphAtlasClamp_SDF_Ganesh,
                             skgpu::IsRenderingContext,
                             reporter,
                             ctxInfo,
                             set_ganesh_options<false>,
                             CtsEnforcement::kNever) {
    GrDirectContext* dContext = ctxInfo.directContext();
    if (dContext->supportsProtectedContent() || !dContext->supportsDistanceFieldText()) {
        return;
    }
    GaneshAtlasBackend backend(dContext);
    test_sdf(reporter, &backend);
}
#endif  // !defined(SK_DISABLE_SDF_TEXT)
#endif  // defined(SK_GANESH)

#if defined(SK_GRAPHITE)
DEF_CONDITIONAL_GRAPHITE_TEST_FOR_CONTEXTS(GlyphAtlasClamp_DirectMask_Bilerp_Graphite,
                                           skgpu::IsRenderingContext,
                                           reporter,
                                           context,
                                           /*testContext*/,
                                           /*options*/,
                                           set_graphite_options<true>,
                                           /*condition=*/true,
                                           CtsEnforcement::kNever) {
    if (context->supportsProtectedContent()) {
        return;
    }
    GraphiteAtlasBackend backend(context);
    test_direct_mask_bilerp(reporter, &backend);
}

DEF_CONDITIONAL_GRAPHITE_TEST_FOR_CONTEXTS(GlyphAtlasClamp_TransformedMask_Graphite,
                                           skgpu::IsRenderingContext,
                                           reporter,
                                           context,
                                           /*testContext*/,
                                           /*options*/,
                                           set_graphite_options<false>,
                                           /*condition=*/true,
                                           CtsEnforcement::kNever) {
    if (context->supportsProtectedContent()) {
        return;
    }
    GraphiteAtlasBackend backend(context);
    test_transformed_mask(reporter, &backend);
}

#if !defined(SK_DISABLE_SDF_TEXT)
DEF_CONDITIONAL_GRAPHITE_TEST_FOR_CONTEXTS(GlyphAtlasClamp_SDF_Graphite,
                                           skgpu::IsRenderingContext,
                                           reporter,
                                           context,
                                           /*testContext*/,
                                           /*options*/,
                                           set_graphite_options<false>,
                                           /*condition=*/true,
                                           CtsEnforcement::kNever) {
    if (context->supportsProtectedContent() ||
        !context->priv().caps()->shaderCaps()->supportsDistanceFieldText()) {
        return;
    }
    GraphiteAtlasBackend backend(context);
    test_sdf(reporter, &backend);
}
#endif  // !defined(SK_DISABLE_SDF_TEXT)
#endif  // defined(SK_GRAPHITE)

#endif  // defined(SK_GANESH) || defined(SK_GRAPHITE)
