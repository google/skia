/*
 * Copyright 2026 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkBitmap.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkFont.h"
#include "include/core/SkFontMetrics.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkMatrix.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPath.h"
#include "include/core/SkPathBuilder.h"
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
#include "include/core/SkTypes.h"
#include "include/gpu/graphite/Context.h"
#include "include/gpu/graphite/ContextOptions.h"
#include "include/gpu/graphite/GraphiteTypes.h"
#include "include/gpu/graphite/Recorder.h"
#include "include/gpu/graphite/Recording.h"
#include "include/gpu/graphite/Surface.h"
#include "include/private/SkTo.h"
#include "include/private/chromium/Slug.h"
#include "src/core/SkColorPriv.h"
#include "src/core/SkDistanceFieldGen.h"
#include "src/core/SkGlyph.h"
#include "src/core/SkMask.h"
#include "src/core/SkScalerContext.h"
#include "src/gpu/MaskFormat.h"
#include "src/gpu/graphite/AtlasProvider.h"
#include "src/gpu/graphite/Caps.h"
#include "src/gpu/graphite/ContextPriv.h"
#include "src/gpu/graphite/ContextUtils.h"
#include "src/gpu/graphite/DrawAtlas.h"
#include "src/gpu/graphite/RecorderPriv.h"
#include "src/gpu/graphite/TextureProxy.h"
#include "src/gpu/graphite/text/GlyphData.h"
#include "src/gpu/graphite/text/TextAtlasManager.h"
#include "src/text/gpu/GlyphVector.h"
#include "src/text/gpu/SlugImpl.h"
#include "src/text/gpu/SubRunContainer.h"
#include "src/text/gpu/VertexFiller.h"
#include "tests/CtsEnforcement.h"
#include "tests/Test.h"
#include "tools/fonts/TestEmptyTypeface.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

using namespace skgpu::graphite;

namespace {

// With fGlyphCacheTextureMaximumBytes = 0, every glyph atlas uses 256x256 plots
// (256x256 single-plot pages for ARGB/A565, 512x512 four-plot pages for A8).
constexpr int kPlotSize = 256;
constexpr int kVictimSlotOrigin = 64;
constexpr int kSurfaceSize = 64;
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
// exact pixel dimensions and mask formats into DirectMaskSubRun, TransformedMaskSubRun, or
// SDFTSubRun (via SDFMaskFilter on kA8_Format).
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
                        memset(row, static_cast<uint8_t>(spec.fFill), w);
                        if (!spec.fCenterRect.isEmpty() && y >= spec.fCenterRect.fTop &&
                            y < spec.fCenterRect.fBottom) {
                            const int x0 = std::max(0, spec.fCenterRect.fLeft);
                            const int x1 = std::min(w, spec.fCenterRect.fRight);
                            if (x0 < x1) {
                                memset(row + x0, spec.fCenterFill, x1 - x0);
                            }
                        }
                        break;
                    case SkMask::kLCD16_Format: {
                        const uint16_t val = static_cast<uint16_t>(spec.fFill);
                        auto* row16 = reinterpret_cast<uint16_t*>(row);
                        for (int x = 0; x < w; ++x) {
                            row16[x] = val;
                        }
                        break;
                    }
                    case SkMask::kARGB32_Format: {
                        auto* row32 = reinterpret_cast<uint32_t*>(row);
                        for (int x = 0; x < w; ++x) {
                            row32[x] = spec.fFill;
                        }
                        break;
                    }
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

sk_sp<SkTextBlob> make_glyph_blob(const SkFont& font, SkSpan<const SkGlyphID> glyphs) {
    SkTextBlobBuilder builder;
    const auto& run = builder.allocRunPos(font, SkToInt(glyphs.size()));
    for (size_t i = 0; i < glyphs.size(); ++i) {
        run.glyphs[i] = glyphs[i];
        run.points()[i] = {0.f, 0.f};
    }
    return builder.make();
}

struct SubRunInfo {
    const sktext::gpu::AtlasSubRun* fSubRun = nullptr;
    sktext::gpu::RendererData fRendererData = {};
    int fCount = 0;
};

SubRunInfo inspect_slug(const sktext::gpu::Slug* slug) {
    SubRunInfo info;
    auto* impl = static_cast<const sktext::gpu::SlugImpl*>(slug);
    SkCanvas dummyCanvas(1, 1);
    impl->subRuns()->draw(&dummyCanvas,
                          impl->origin(),
                          SkPaint(),
                          nullptr,
                          [&](const sktext::gpu::AtlasSubRun* subRun,
                              SkPoint,
                              const SkPaint&,
                              sk_sp<SkRefCnt>,
                              sktext::gpu::RendererData rd) {
                              if (!info.fSubRun) {
                                  info.fSubRun = subRun;
                                  info.fRendererData = rd;
                              }
                              ++info.fCount;
                          });
    return info;
}

skgpu::MaskFormat to_mask_format(SkMask::Format fmt) {
    switch (fmt) {
        case SkMask::kA8_Format:
        case SkMask::kSDF_Format:
            return skgpu::MaskFormat::kA8;
        case SkMask::kLCD16_Format:
            return skgpu::MaskFormat::kA565;
        case SkMask::kARGB32_Format:
            return skgpu::MaskFormat::kARGB;
        default:
            SkUNREACHABLE;
    }
}

void set_common_options(ContextOptions* options, bool supportBilerp) {
    options->fGlyphCacheTextureMaximumBytes = 0;
    options->fSupportBilerpFromGlyphAtlas = supportBilerp;
    options->fMinDistanceFieldFontSize = 18.f;
    options->fGlyphsAsPathsFontSize = 324.f;
    options->fInternalMultisampleCount = SampleCount::k4;
    options->fMinimumPathSizeForMSAA = 0.f;
    options->fAvoidDepthMode = false;
    options->fRequireOrderedRecordings = true;
}

void set_bilerp_options(ContextOptions* options) { set_common_options(options, true); }
void set_no_bilerp_options(ContextOptions* options) { set_common_options(options, false); }

struct SeededRecorder {
    std::unique_ptr<Recorder> fRecorder;
    sk_sp<SkSurface> fSeedSurface;
    sk_sp<SkSurface> fSurface;
    sk_sp<sktext::gpu::Slug> fSlug;
    SkRect fQuadBounds = SkRect::MakeEmpty();
    skgpu::MaskFormat fResolvedFormat = skgpu::MaskFormat::kA8;
    uint64_t fAtlasGen = 0;

    bool flushAndRead(Context* context, SkBitmap* out) const {
        std::unique_ptr<Recording> recording = fRecorder->snap();
        if (!recording) {
            return false;
        }
        InsertRecordingInfo info;
        info.fRecording = recording.get();
        if (!context->insertRecording(info)) {
            return false;
        }
        context->submit(SyncToCpu::kYes);
        out->allocPixels(fSurface->imageInfo());
        return fSurface->readPixels(*out, 0, 0);
    }
};

// Creates a Recorder whose glyph atlas is packed deterministically around the victim glyph at
// [64, 64 + allocW) x [64, 64 + allocH) on page 0, with sentinel glyphs filling the rest of page 0.
std::optional<SeededRecorder> make_seeded_recorder(skiatest::Reporter* reporter,
                                                   Context* context,
                                                   const CaseConfig& cfg,
                                                   sk_sp<SkTypeface> victimTF,
                                                   uint32_t sentinelFill) {
    SeededRecorder sr;
    sr.fRecorder = context->makeRecorder();
    REPORTER_ASSERT(reporter, sr.fRecorder);
    if (!sr.fRecorder) {
        return std::nullopt;
    }

    // All of the text draws use kSrcOver blending, but with LCD coverage that may require a dst
    // copy. A dst copy triggers a flush, which confuses this tests atlas tracking so skip the test
    // on devices that don't support HW blending and have to then use the kTextureCopy strategy.
    // TextureFormat only applies for kPlus, so use kRGBA8 as a placeholder.
    const Caps* caps = context->priv().caps();
    const bool hwLCDBlend = CanUseHardwareBlending(
            caps, TextureFormat::kRGBA8, SkBlendMode::kSrcOver, Coverage::kLCD);
    if (cfg.fUseLCDFont &&
        !hwLCDBlend &&
        caps->getDstReadStrategy() == DstReadStrategy::kTextureCopy) {
        return std::nullopt; // skip
    }

    const SkSurfaceProps seedProps(0, cfg.fPixelGeometry);
    const SkImageInfo seedInfo = SkImageInfo::MakeN32Premul(16, 16);
    sr.fSeedSurface = SkSurfaces::RenderTarget(
            sr.fRecorder.get(), seedInfo, skgpu::Mipmapped::kNo, &seedProps);
    REPORTER_ASSERT(reporter, sr.fSeedSurface);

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
    sr.fSurface = SkSurfaces::RenderTarget(
            sr.fRecorder.get(), testInfo, skgpu::Mipmapped::kNo, &testProps);
    REPORTER_ASSERT(reporter, sr.fSurface);
    if (!sr.fSeedSurface || !sr.fSurface) {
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

    SkFont victimFont(std::move(victimTF), victimFontSize);
    victimFont.setEdging(cfg.fUseLCDFont ? SkFont::Edging::kSubpixelAntiAlias
                                         : SkFont::Edging::kAntiAlias);
    victimFont.setSubpixel(false);
    const SkGlyphID victimIDs[] = {kVictimGlyphID};
    sk_sp<SkTextBlob> victimBlob = make_glyph_blob(victimFont, victimIDs);

    SkPaint paint;
    paint.setColor(SK_ColorWHITE);
    sr.fSlug = sktext::gpu::Slug::ConvertBlob(sr.fSurface->getCanvas(), *victimBlob, {0, 0}, paint);
    REPORTER_ASSERT(reporter, sr.fSlug != nullptr);
    if (!sr.fSlug) {
        return std::nullopt;
    }

    const SubRunInfo info = inspect_slug(sr.fSlug.get());
    REPORTER_ASSERT(reporter, info.fCount == 1 && info.fSubRun != nullptr);
    if (!info.fSubRun) {
        return std::nullopt;
    }
    const auto* slugImpl = static_cast<const sktext::gpu::SlugImpl*>(sr.fSlug.get());
    if (cfg.fKind == SubRunKind::kDirectMask) {
        REPORTER_ASSERT(reporter, slugImpl->subRuns()->hasDirectMaskSubRuns());
    } else if (cfg.fKind == SubRunKind::kTransformedMask) {
        REPORTER_ASSERT(reporter, !slugImpl->subRuns()->hasDirectMaskSubRuns());
        REPORTER_ASSERT(reporter, !info.fRendererData.isSDF);
    }
#if !defined(SK_DISABLE_SDF_TEXT)
    else if (cfg.fKind == SubRunKind::kSDFT) {
        REPORTER_ASSERT(reporter, info.fRendererData.isSDF);
        REPORTER_ASSERT(reporter, info.fRendererData.isLCD == cfg.fUseLCDFont);
    }
#endif
    REPORTER_ASSERT(reporter, info.fSubRun->maskFormat() == to_mask_format(cfg.fVictim.fFormat));

    auto [bounds, _] = info.fSubRun->vertexFiller().boundsAndDeviceMatrix(
            SkMatrix::I(), slugImpl->origin(), /*supportBilerpAtlas=*/true);
    sr.fQuadBounds = bounds;
    REPORTER_ASSERT(reporter, !sr.fQuadBounds.isEmpty());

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
    if (to_mask_format(cfg.fSentinelFormat) == skgpu::MaskFormat::kA8) {
        for (int i = 0; i < 12; ++i) {
            addSentinel(&afterIDs, 128, 128);
        }
    }

    auto sentinelTF = sk_make_sp<FixedMaskTypeface>(std::move(sentinelSpecs));
    SkFont sentinelFont(std::move(sentinelTF), 16.f);
    sentinelFont.setEdging(cfg.fSentinelFormat == SkMask::kLCD16_Format
                                   ? SkFont::Edging::kSubpixelAntiAlias
                                   : SkFont::Edging::kAntiAlias);
    sentinelFont.setSubpixel(false);

    SkCanvas* seedCanvas = sr.fSeedSurface->getCanvas();
    seedCanvas->clear(SK_ColorBLACK);
    seedCanvas->drawTextBlob(make_glyph_blob(sentinelFont, beforeIDs), 0.f, 0.f, paint);
    sr.fSlug->draw(seedCanvas, paint);
    seedCanvas->drawTextBlob(make_glyph_blob(sentinelFont, afterIDs), 0.f, 0.f, paint);

    // Verify the victim glyph landed at the expected interior slot on page 0.
    REPORTER_ASSERT(reporter, info.fSubRun->glyphVector().hasBackendData());
    if (!info.fSubRun->glyphVector().hasBackendData()) {
        return std::nullopt;
    }
    const auto& glyphData = info.fSubRun->glyphVector().accessBackendData<GlyphData>();
    sr.fResolvedFormat = glyphData.rendererData().maskFormat;
    const auto glyphs = info.fSubRun->glyphVector().accessBackendGlyphs<Glyph>();
    const DrawAtlas::AtlasLocator& loc = glyphs[0].entry().fAtlasLocator;
    const SkIPoint expectedTopLeft = {kVictimSlotOrigin + expectedSrcPadding,
                                      kVictimSlotOrigin + expectedSrcPadding};
    REPORTER_ASSERT(reporter,
                    loc.pageIndex() == 0 && loc.topLeft() == expectedTopLeft,
                    "victim atlas slot page=%u pos=(%d,%d), expected page=0 pos=(%d,%d)",
                    loc.pageIndex(),
                    loc.topLeft().x(),
                    loc.topLeft().y(),
                    expectedTopLeft.x(),
                    expectedTopLeft.y());

    // Submit the seed recording so all atlas uploads are materialized.
    std::unique_ptr<Recording> seedRec = sr.fRecorder->snap();
    REPORTER_ASSERT(reporter, seedRec != nullptr);
    if (!seedRec) {
        return std::nullopt;
    }
    InsertRecordingInfo insertInfo;
    insertInfo.fRecording = seedRec.get();
    REPORTER_ASSERT(reporter, context->insertRecording(insertInfo));
    context->submit(SyncToCpu::kNo);

    TextAtlasManager* atlasManager =
            sr.fRecorder->priv().getOrCreateAtlasProvider()->textAtlasManager();
    unsigned int numProxies = 0;
    const sk_sp<TextureProxy>* proxies = atlasManager->getProxies(sr.fResolvedFormat, &numProxies);
    REPORTER_ASSERT(reporter, proxies && numProxies == 1);
    sr.fAtlasGen = atlasManager->atlasGeneration(sr.fResolvedFormat);
    return sr;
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

void trigger_msaa(SkCanvas* canvas) {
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

enum class RasterExpectation {
    kAny,
    kSomeNonBlack,
    kAllBlack,
};

template <typename DrawFn>
void compare_render(skiatest::Reporter* reporter,
                    Context* context,
                    const SeededRecorder& clean,
                    const SeededRecorder& poisoned,
                    const char* label,
                    bool useMSAA,
                    RasterExpectation expectation,
                    DrawFn&& drawFn) {
    skiatest::ReporterContext sub(reporter,
                                  SkStringPrintf("%s_%s", label, useMSAA ? "msaa" : "single"));

    auto renderOne = [&](const SeededRecorder& sr, SkBitmap* bm) {
        SkCanvas* canvas = sr.fSurface->getCanvas();
        canvas->clear(SK_ColorBLACK);
        canvas->save();
        if (useMSAA) {
            trigger_msaa(canvas);
        }
        drawFn(canvas, sr.fSlug.get());
        canvas->restore();
        REPORTER_ASSERT(reporter, sr.flushAndRead(context, bm));

        TextAtlasManager* atlasManager =
                sr.fRecorder->priv().getOrCreateAtlasProvider()->textAtlasManager();
        REPORTER_ASSERT(reporter,
                        atlasManager->atlasGeneration(sr.fResolvedFormat) == sr.fAtlasGen,
                        "atlas was unexpectedly evicted during test");
    };

    SkBitmap cleanBM;
    SkBitmap poisonedBM;
    renderOne(clean, &cleanBM);
    renderOne(poisoned, &poisonedBM);

    bool anyNonBlack = false;
    int mismatchCount = 0;
    for (int y = 0; y < cleanBM.height(); ++y) {
        for (int x = 0; x < cleanBM.width(); ++x) {
            const SkColor c = cleanBM.getColor(x, y);
            const SkColor p = poisonedBM.getColor(x, y);
            if (c != SK_ColorBLACK) {
                anyNonBlack = true;
            }
            if (c != p) {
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
    if (mismatchCount > 0) {
        ERRORF(reporter, "total leaked pixels: %d", mismatchCount);
    }
    if (expectation == RasterExpectation::kSomeNonBlack) {
        REPORTER_ASSERT(reporter, anyNonBlack, "expected Slug to rasterize at least one pixel");
    } else if (expectation == RasterExpectation::kAllBlack) {
        REPORTER_ASSERT(reporter, !anyNonBlack, "expected Slug draw to be dropped");
    }
}

void run_transformed_case(skiatest::Reporter* reporter, Context* context, const CaseConfig& cfg) {
    skiatest::ReporterContext ctx(reporter, cfg.fName);

    std::vector<GlyphSpec> victimSpecs(kVictimGlyphID + 1);
    victimSpecs[kVictimGlyphID] = cfg.fVictim;
    auto victimTF = sk_make_sp<FixedMaskTypeface>(std::move(victimSpecs));

    auto cleanOpt = make_seeded_recorder(reporter, context, cfg, victimTF, cfg.fCleanSentinelFill);
    auto poisonedOpt =
            make_seeded_recorder(reporter, context, cfg, victimTF, cfg.fPoisonedSentinelFill);
    if (!cleanOpt || !poisonedOpt) {
        return;
    }
    const SeededRecorder& clean = *cleanOpt;
    const SeededRecorder& poisoned = *poisonedOpt;
    const SkRect qb = clean.fQuadBounds;

    const bool isEmptyVictim = cfg.fVictim.fFill == 0 && cfg.fVictim.fCenterRect.isEmpty();
    const RasterExpectation expectDrawn =
            isEmptyVictim ? RasterExpectation::kAny : RasterExpectation::kSomeNonBlack;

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

    for (bool useMSAA : {false, true}) {
        // 1. Uniform tiny scales swept across subpixel positions and exact MSAA sample locations
        //    so subsamples trigger pixel-center extrapolation well past any glyph padding.
        compare_render(reporter,
                       context,
                       clean,
                       poisoned,
                       "tiny_scale",
                       useMSAA,
                       expectDrawn,
                       [&](SkCanvas* canvas, const sktext::gpu::Slug* slug) {
                           const float kGridScales[] = {0.25f, 0.05f, 0.02f};
                           int blockX = 0;
                           for (float s : kGridScales) {
                               const SkMatrix linear = SkMatrix::Scale(s, s);
                               for (int iy = 0; iy < 8; ++iy) {
                                   for (int ix = 0; ix < 8; ++ix) {
                                       const SkPoint dst = {blockX + 2.f * ix + (ix + 0.5f) / 8.f,
                                                            2.f + 2.f * iy + (iy + 0.5f) / 8.f};
                                       canvas->save();
                                       canvas->setMatrix(make_centered_transform(qb, linear, dst));
                                       slug->draw(canvas, paint);
                                       canvas->restore();
                                   }
                               }
                               blockX += 18;
                           }

                           // Extreme scales and mirrored signs centered on exact sample offsets (both
                           // min and max clamp bounds are hit even when the quad is sub-texel).
                           const SkV2 kExtremeScales[] = {
                                   {0.005f, 0.005f},
                                   {1e-3f, 1e-3f},
                                   {1e-4f, 1e-4f},
                                   {1e-5f, 1e-5f},
                                   {-0.02f, 0.02f},
                                   {0.02f, -0.02f},
                                   {-0.02f, -0.02f},
                           };
                           for (size_t si = 0; si < std::size(kExtremeScales); ++si) {
                               const SkMatrix linear =
                                       SkMatrix::Scale(kExtremeScales[si].x, kExtremeScales[si].y);
                               for (size_t oi = 0; oi < std::size(kSampleOffsets); ++oi) {
                                   const SkPoint dst = {2.f + 4.f * oi + kSampleOffsets[oi].x(),
                                                        22.f + 4.f * si + kSampleOffsets[oi].y()};
                                   canvas->save();
                                   canvas->setMatrix(make_centered_transform(qb, linear, dst));
                                   slug->draw(canvas, paint);
                                   canvas->restore();
                               }
                           }
                       });

        // 2. Anisotropic tiny scales, extreme skew, and rotations. Even without MSAA, anisotropic
        //    downscales push SDF 2x2 helper-lane derivatives across neighboring atlas entries.
        compare_render(
                reporter,
                context,
                clean,
                poisoned,
                "anisotropic_and_skew",
                useMSAA,
                RasterExpectation::kAny,
                [&](SkCanvas* canvas, const sktext::gpu::Slug* slug) {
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
                    for (size_t i = 0; i < std::size(kAniso); ++i) {
                        const SkMatrix linear = SkMatrix::Scale(kAniso[i].x, kAniso[i].y);
                        for (int k = 0; k < 4; ++k) {
                            const float frac = (k + 0.5f) / 4.f;
                            const SkPoint dst = {
                                    10.f + 12.f * (i % 4) + frac,
                                    10.f + 22.f * (i / 4) + 0.375f,
                            };
                            canvas->save();
                            canvas->setMatrix(make_centered_transform(qb, linear, dst));
                            slug->draw(canvas, paint);
                            canvas->restore();
                        }
                    }

                    // Skewed and rotated draws in the lower rows.
                    const SkMatrix kSkewRot[] = {
                            SkMatrix::Concat(SkMatrix::Scale(0.1f, 0.1f), SkMatrix::Skew(15.f, 0)),
                            SkMatrix::Concat(SkMatrix::Scale(0.1f, 0.1f), SkMatrix::Skew(0, 15.f)),
                            SkMatrix::Concat(SkMatrix::RotateDeg(30.f),
                                             SkMatrix::Scale(0.05f, 0.05f)),
                            SkMatrix::Concat(SkMatrix::RotateDeg(45.f),
                                             SkMatrix::Scale(0.25f, 0.25f)),
                            SkMatrix::Concat(SkMatrix::RotateDeg(135.f),
                                             SkMatrix::Scale(0.05f, 0.05f)),
                            SkMatrix::RotateDeg(37.f),
                    };
                    for (size_t i = 0; i < std::size(kSkewRot); ++i) {
                        const SkPoint dst = {6.f + 9.f * i + 0.375f, 48.f + 0.125f};
                        canvas->save();
                        canvas->setMatrix(make_centered_transform(qb, kSkewRot[i], dst));
                        slug->draw(canvas, paint);
                        canvas->restore();
                    }
                });

        // 3. Perspective projections: strongly pinched trapezoids on all four sides (driving
        //    local scale arbitrarily small while keeping w > 0), moderate perspective (keeping
        //    SDF LCD pixelGeometryDelta enabled), near-zero w, and a quad crossing w = 0.
        compare_render(reporter,
                       context,
                       clean,
                       poisoned,
                       "perspective",
                       useMSAA,
                       expectDrawn,
                       [&](SkCanvas* canvas, const sktext::gpu::Slug* slug) {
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
                           const struct {
                               float fPerspX;
                               float fPerspY;
                               SkPoint fTranslate;
                           } kPersp[] = {
                                   {0.2f, 0.05f, {2.375f, 48.125f}},
                                   {-0.95f / qb.width(), 0.f, {16.25f, 48.25f}},
                                   {-1.5f / qb.width(), 0.f, {30.5f, 48.5f}},
                           };
                           for (const auto& pk : kPersp) {
                               SkMatrix p = SkMatrix::I();
                               p.setPerspX(pk.fPerspX);
                               p.setPerspY(pk.fPerspY);
                               canvas->save();
                               canvas->setMatrix(make_centered_transform(qb, p, pk.fTranslate));
                               slug->draw(canvas, paint);
                               canvas->restore();
                           }
                       });

        // 4. Fractional translations across moderate downscale and magnification, checking linear
        //    filtering inset ($kLinearInset) and SDF LCD +/- subpixel offsets.
        compare_render(reporter,
                       context,
                       clean,
                       poisoned,
                       "fractional_and_magnified",
                       useMSAA,
                       expectDrawn,
                       [&](SkCanvas* canvas, const sktext::gpu::Slug* slug) {
                           const float kScales[] = {0.25f, 0.5f, 1.0f, 3.0f};
                           for (size_t si = 0; si < std::size(kScales); ++si) {
                               const SkMatrix linear = SkMatrix::Scale(kScales[si], kScales[si]);
                               for (int fi = 0; fi < 4; ++fi) {
                                   const float frac = 0.125f + 0.25f * fi;
                                   const SkPoint dst = {8.f + 14.f * fi + frac,
                                                        6.f + 14.f * si + (1.f - frac)};
                                   canvas->save();
                                   canvas->setMatrix(make_centered_transform(qb, linear, dst));
                                   slug->draw(canvas, paint);
                                   canvas->restore();
                               }
                           }
                       });
    }
}

}  // namespace

// DirectMaskSubRun glyphs with fSupportBilerpFromGlyphAtlas enabled have 1px atlas padding, and
// Slugs may be redrawn under arbitrary transforms. Confirm clamping prevents leaking neighboring
// atlas entries across A8 (including a 1x1 glyph), LCD16, and ARGB color masks.
DEF_CONDITIONAL_GRAPHITE_TEST_FOR_CONTEXTS(GlyphAtlasClamp_DirectMask_Bilerp,
                                           skgpu::IsRenderingContext,
                                           reporter,
                                           context,
                                           /*testContext*/,
                                           /*options*/,
                                           set_bilerp_options,
                                           /*condition=*/true,
                                           CtsEnforcement::kNever) {
    if (context->supportsProtectedContent()) {
        return;
    }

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
        run_transformed_case(reporter, context, cfg);
    }
}

// Even without fSupportBilerpFromGlyphAtlas, TransformedMaskSubRun Slugs can be redrawn under
// arbitrary transforms and must clamp to their own glyph rect. Unpadded DirectMaskSubRun Slugs
// must also remain leak-free at integer translations (including with MSAA) and be dropped for
// non-integer/scaled/perspective draws.
DEF_CONDITIONAL_GRAPHITE_TEST_FOR_CONTEXTS(GlyphAtlasClamp_TransformedMask,
                                           skgpu::IsRenderingContext,
                                           reporter,
                                           context,
                                           /*testContext*/,
                                           /*options*/,
                                           set_no_bilerp_options,
                                           /*condition=*/true,
                                           CtsEnforcement::kNever) {
    if (context->supportsProtectedContent()) {
        return;
    }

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
        run_transformed_case(reporter, context, cfg);
    }

    // Unpadded DirectMaskSubRun (srcPadding = 0) with fSupportBilerpFromGlyphAtlas = false.
    {
        skiatest::ReporterContext ctx(reporter, "direct_no_bilerp");
        const CaseConfig directCfg = {"direct_a8",
                                      SubRunKind::kDirectMask,
                                      {16, 16, SkMask::kA8_Format, 0x20},
                                      SkMask::kA8_Format,
                                      0x00,
                                      0xFF};
        std::vector<GlyphSpec> specs(kVictimGlyphID + 1);
        specs[kVictimGlyphID] = directCfg.fVictim;
        auto tf = sk_make_sp<FixedMaskTypeface>(std::move(specs));
        auto clean = make_seeded_recorder(reporter, context, directCfg, tf, 0x00);
        auto poisoned = make_seeded_recorder(reporter, context, directCfg, tf, 0xFF);
        if (!clean || !poisoned) {
            return;
        }
        SkPaint paint;
        paint.setColor(SK_ColorWHITE);
        for (bool useMSAA : {false, true}) {
            compare_render(reporter,
                           context,
                           *clean,
                           *poisoned,
                           "int_translate",
                           useMSAA,
                           RasterExpectation::kSomeNonBlack,
                           [&](SkCanvas* canvas, const sktext::gpu::Slug* slug) {
                               canvas->translate(12.f, 16.f);
                               slug->draw(canvas, paint);
                           });
            compare_render(reporter,
                           context,
                           *clean,
                           *poisoned,
                           "non_direct_dropped",
                           useMSAA,
                           RasterExpectation::kAllBlack,
                           [&](SkCanvas* canvas, const sktext::gpu::Slug* slug) {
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
                           });
        }
    }
}

#if !defined(SK_DISABLE_SDF_TEXT)
// SDFTSubRun glyphs share the A8 atlas with unpadded direct-mask glyphs and sample with linear
// filtering (plus +/- subpixel offsets for LCD and screen-space derivatives across 2x2 quads).
// Confirm clamping keeps both SDFTextRenderStep and SDFTextLCDRenderStep within the glyph's own
// padded rect.
DEF_CONDITIONAL_GRAPHITE_TEST_FOR_CONTEXTS(GlyphAtlasClamp_SDF,
                                           skgpu::IsRenderingContext,
                                           reporter,
                                           context,
                                           /*testContext*/,
                                           /*options*/,
                                           set_no_bilerp_options,
                                           /*condition=*/true,
                                           CtsEnforcement::kNever) {
    if (context->supportsProtectedContent() ||
        !context->priv().caps()->shaderCaps()->supportsDistanceFieldText()) {
        return;
    }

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
        run_transformed_case(reporter, context, cfg);
    }
}
#endif  // !defined(SK_DISABLE_SDF_TEXT)
