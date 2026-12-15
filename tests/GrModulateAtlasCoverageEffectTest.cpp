/*
 * Copyright 2026 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkAlphaType.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkMatrix.h"
#include "include/core/SkPoint.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkSize.h"
#include "include/core/SkString.h"
#include "include/core/SkSurfaceProps.h"
#include "include/gpu/GpuTypes.h"
#include "include/gpu/ganesh/GrBackendSurface.h"
#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/ganesh/GrTypes.h"
#include "include/private/SkTArray.h"
#include "include/private/gpu/ganesh/GrTypesPriv.h"
#include "src/core/SkColorData.h"
#include "src/gpu/KeyBuilder.h"
#include "src/gpu/SkBackingFit.h"
#include "src/gpu/Swizzle.h"
#include "src/gpu/ganesh/GrCaps.h"
#include "src/gpu/ganesh/GrDirectContextPriv.h"
#include "src/gpu/ganesh/GrFragmentProcessor.h"
#include "src/gpu/ganesh/GrImageInfo.h"
#include "src/gpu/ganesh/GrPaint.h"
#include "src/gpu/ganesh/GrPixmap.h"
#include "src/gpu/ganesh/GrProcessor.h"
#include "src/gpu/ganesh/GrProxyProvider.h"
#include "src/gpu/ganesh/GrSurfaceProxy.h"
#include "src/gpu/ganesh/GrSurfaceProxyView.h"
#include "src/gpu/ganesh/GrTexture.h"
#include "src/gpu/ganesh/GrTextureProxy.h"
#include "src/gpu/ganesh/SurfaceDrawContext.h"
#include "src/gpu/ganesh/effects/GrModulateAtlasCoverageEffect.h"
#include "src/gpu/ganesh/effects/GrTextureEffect.h"
#include "tests/CtsEnforcement.h"
#include "tests/Test.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

class GrResourceProvider;

namespace {

using Flags = GrModulateAtlasCoverageEffect::Flags;

constexpr int kSize = 16;
constexpr uint8_t kSentinelAlpha = 0xFF;

const GrTextureEffect* find_texture_effect(const GrFragmentProcessor* fp) {
    if (!fp || fp->classID() == GrProcessor::kGrTextureEffect_ClassID) {
        return static_cast<const GrTextureEffect*>(fp);
    }
    for (int i = 0; i < fp->numChildProcessors(); ++i) {
        if (const GrTextureEffect* te = find_texture_effect(fp->childProcessor(i))) {
            return te;
        }
    }
    return nullptr;
}

// GrTextureEffect::onAddToKey packs fShaderModes[0] (X) and fShaderModes[1] (Y) as 8-bit ints,
// where 1 == ShaderMode::kClamp.
bool has_shader_clamp_xy(const GrCaps& caps, const GrFragmentProcessor* fp) {
    const GrTextureEffect* te = find_texture_effect(fp);
    if (!te) {
        return false;
    }
    skia_private::TArray<uint32_t, true> key;
    skgpu::KeyBuilder builder(&key);
    te->addToKey(*caps.shaderCaps(), &builder);
    builder.flush();
    return key.size() == 1 && (key[0] & 0xFF) == 1 && ((key[0] >> 8) & 0xFF) == 1;
}

SkMatrix make_dev_to_atlas(const SkIRect& devIBounds, SkIPoint atlasLoc, bool transposed) {
    if (!transposed) {
        return SkMatrix::Translate(atlasLoc.x() - devIBounds.left(),
                                   atlasLoc.y() - devIBounds.top());
    }
    return SkMatrix::MakeAll(0, 1, atlasLoc.x() - devIBounds.top(),
                             1, 0, atlasLoc.y() - devIBounds.left(),
                             0, 0, 1);
}

void verify_effect(skiatest::Reporter* reporter,
                   GrDirectContext* dContext,
                   skgpu::ganesh::SurfaceDrawContext* dstSDC,
                   GrSurfaceProxyView atlasView,
                   const std::vector<uint8_t>& atlasPixels,
                   const SkIRect& devIBounds,
                   SkIPoint atlasLoc,
                   bool transposed,
                   Flags flags,
                   bool expectShaderClamp) {
    const GrCaps& caps = *dContext->priv().caps();
    const SkMatrix devToAtlas = make_dev_to_atlas(devIBounds, atlasLoc, transposed);
    auto fp = std::make_unique<GrModulateAtlasCoverageEffect>(
            flags, /*inputFP=*/nullptr, std::move(atlasView), devToAtlas, devIBounds, caps);
    if (expectShaderClamp) {
        REPORTER_ASSERT(reporter, has_shader_clamp_xy(caps, fp.get()));
    }
    REPORTER_ASSERT(reporter, fp->isEqual(*fp->clone()));

    dstSDC->clear(SK_PMColor4fTRANSPARENT);
    GrPaint paint;
    paint.setColor4f(SK_PMColor4fWHITE);
    paint.setCoverageFragmentProcessor(std::move(fp));
    // Draw over the entire destination without a scissor so out-of-bounds pixels exercise clamping
    // (when kCheckBounds is unset) or zero-coverage masking (when kCheckBounds is set).
    dstSDC->drawPaint(/*clip=*/nullptr, std::move(paint), SkMatrix::I());

    const GrImageInfo info(GrColorType::kRGBA_8888, kPremul_SkAlphaType, nullptr, kSize, kSize);
    std::vector<uint8_t> dstPixels(kSize * kSize * 4, 0);
    if (!dstSDC->readPixels(dContext, GrPixmap(info, dstPixels.data(), kSize * 4), {0, 0})) {
        ERRORF(reporter, "readPixels failed");
        return;
    }

    const bool checkBounds = static_cast<bool>(flags & Flags::kCheckBounds);
    const bool invert = static_cast<bool>(flags & Flags::kInvertCoverage);
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            uint8_t expected = 0;
            if (!checkBounds || devIBounds.contains(x, y)) {
                const int cx = std::clamp(x, devIBounds.left(), devIBounds.right() - 1);
                const int cy = std::clamp(y, devIBounds.top(), devIBounds.bottom() - 1);
                const int ax = transposed ? atlasLoc.x() + (cy - devIBounds.top())
                                          : atlasLoc.x() + (cx - devIBounds.left());
                const int ay = transposed ? atlasLoc.y() + (cx - devIBounds.left())
                                          : atlasLoc.y() + (cy - devIBounds.top());
                expected = atlasPixels[(ay * kSize + ax) * 4 + 3];
            }
            if (invert) {
                expected = 255 - expected;
            }
            const uint8_t actual = dstPixels[(y * kSize + x) * 4 + 3];
            REPORTER_ASSERT(reporter,
                            actual == expected,
                            "pixel (%d, %d): expected alpha %u, got %u",
                            x,
                            y,
                            expected,
                            actual);
        }
    }
}

}  // namespace

DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(GrModulateAtlasCoverageEffect_Clamp,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNever) {
    GrDirectContext* dContext = ctxInfo.directContext();
    if (dContext->supportsProtectedContent()) {
        return;  // Pixel readback is not supported on protected contexts.
    }

    const GrCaps& caps = *dContext->priv().caps();
    const GrImageInfo info(GrColorType::kRGBA_8888, kPremul_SkAlphaType, nullptr, kSize, kSize);
    auto dstSDC = skgpu::ganesh::SurfaceDrawContext::Make(dContext,
                                                          GrColorType::kRGBA_8888,
                                                          nullptr,
                                                          SkBackingFit::kExact,
                                                          {kSize, kSize},
                                                          SkSurfaceProps(),
                                                          /*label=*/{});
    REPORTER_ASSERT(reporter, dstSDC != nullptr);
    if (!dstSDC) {
        return;
    }

    struct EntryCase {
        const char* fName;
        SkIRect fDevIBounds;
        SkIPoint fAtlasLoc;
        bool fTransposed;
    };
    constexpr EntryCase kCases[] = {
            {"3x2", SkIRect::MakeXYWH(5, 6, 3, 2), {2, 3}, false},
            {"3x2_transposed", SkIRect::MakeXYWH(5, 6, 3, 2), {9, 4}, true},
            {"1x1", SkIRect::MakeXYWH(7, 9, 1, 1), {4, 11}, false},
            {"1x4_transposed", SkIRect::MakeXYWH(7, 4, 1, 4), {2, 12}, true},
    };
    constexpr Flags kFlagCombos[] = {
            Flags::kNone,
            Flags::kInvertCoverage,
            Flags::kCheckBounds,
            Flags::kCheckBounds | Flags::kInvertCoverage,
    };

    for (GrSurfaceOrigin origin : {kTopLeft_GrSurfaceOrigin, kBottomLeft_GrSurfaceOrigin}) {
        skiatest::ReporterContext originCtx(
                reporter, origin == kTopLeft_GrSurfaceOrigin ? "TopLeft" : "BottomLeft");

        auto atlasSDC = skgpu::ganesh::SurfaceDrawContext::Make(dContext,
                                                                GrColorType::kRGBA_8888,
                                                                nullptr,
                                                                SkBackingFit::kExact,
                                                                {kSize, kSize},
                                                                SkSurfaceProps(),
                                                                /*label=*/{},
                                                                /*sampleCnt=*/1,
                                                                skgpu::Mipmapped::kNo,
                                                                GrProtected::kNo,
                                                                origin);
        REPORTER_ASSERT(reporter, atlasSDC != nullptr);
        if (!atlasSDC) {
            continue;
        }

        for (const EntryCase& tc : kCases) {
            skiatest::ReporterContext caseCtx(reporter, tc.fName);
            const int atlasW = tc.fTransposed ? tc.fDevIBounds.height() : tc.fDevIBounds.width();
            const int atlasH = tc.fTransposed ? tc.fDevIBounds.width() : tc.fDevIBounds.height();

            // Fill outside the entry with kSentinelAlpha; assign distinct non-0/non-sentinel
            // alphas inside the entry so clamping to each edge/corner is observable.
            std::vector<uint8_t> atlasPixels(kSize * kSize * 4, kSentinelAlpha);
            for (int y = 0; y < atlasH; ++y) {
                for (int x = 0; x < atlasW; ++x) {
                    const uint8_t a = static_cast<uint8_t>(0x20 + 0x18 * (y * atlasW + x));
                    const size_t idx =
                            ((tc.fAtlasLoc.y() + y) * kSize + (tc.fAtlasLoc.x() + x)) * 4;
                    atlasPixels[idx + 0] = a;
                    atlasPixels[idx + 1] = a;
                    atlasPixels[idx + 2] = a;
                    atlasPixels[idx + 3] = a;
                }
            }
            REPORTER_ASSERT(
                    reporter,
                    atlasSDC->writePixels(
                            dContext, GrPixmap(info, atlasPixels.data(), kSize * 4), {0, 0}));

            for (Flags flags : kFlagCombos) {
                skiatest::ReporterContext flagCtx(
                        reporter, SkStringPrintf("flags=%d", static_cast<int>(flags)));
                verify_effect(reporter,
                              dContext,
                              dstSDC.get(),
                              atlasSDC->readSurfaceView(),
                              atlasPixels,
                              tc.fDevIBounds,
                              tc.fAtlasLoc,
                              tc.fTransposed,
                              flags,
                              /*expectShaderClamp=*/true);
            }

            if (origin == kTopLeft_GrSurfaceOrigin && !tc.fTransposed &&
                tc.fDevIBounds.width() == 3) {
                // Verify two effects with identical matrix and Flags::kNone but different bounds
                // are not treated as equal (their subset clamp differs).
                const SkMatrix devToAtlas = make_dev_to_atlas(tc.fDevIBounds, tc.fAtlasLoc, false);
                auto fp1 =
                        std::make_unique<GrModulateAtlasCoverageEffect>(Flags::kNone,
                                                                        nullptr,
                                                                        atlasSDC->readSurfaceView(),
                                                                        devToAtlas,
                                                                        tc.fDevIBounds,
                                                                        caps);
                auto fp2 = std::make_unique<GrModulateAtlasCoverageEffect>(
                        Flags::kNone,
                        nullptr,
                        atlasSDC->readSurfaceView(),
                        devToAtlas,
                        tc.fDevIBounds.makeOutset(1, 0),
                        caps);
                REPORTER_ASSERT(reporter, !fp1->isEqual(*fp2));

                // Verify fully-lazy proxies (as used by GrDynamicAtlas) always emit shader clamp
                // and clamp accurately once instantiated.
                dContext->flushAndSubmit();
                sk_sp<GrTexture> backingTex = sk_ref_sp(atlasSDC->asTextureProxy()->peekTexture());
                REPORTER_ASSERT(reporter, backingTex != nullptr);
                if (backingTex) {
                    const GrBackendFormat format = caps.getDefaultBackendFormat(
                            GrColorType::kRGBA_8888, GrRenderable::kYes);
                    sk_sp<GrTextureProxy> lazyProxy = GrProxyProvider::MakeFullyLazyProxy(
                            [backingTex](GrResourceProvider*,
                                         const GrSurfaceProxy::LazySurfaceDesc&) {
                                return GrSurfaceProxy::LazyCallbackResult(backingTex);
                            },
                            format,
                            GrRenderable::kYes,
                            /*renderTargetSampleCnt=*/1,
                            GrProtected::kNo,
                            caps,
                            GrSurfaceProxy::UseAllocator::kYes);
                    GrSurfaceProxyView lazyView(
                            std::move(lazyProxy),
                            kTopLeft_GrSurfaceOrigin,
                            caps.getReadSwizzle(format, GrColorType::kRGBA_8888));
                    verify_effect(reporter,
                                  dContext,
                                  dstSDC.get(),
                                  std::move(lazyView),
                                  atlasPixels,
                                  tc.fDevIBounds,
                                  tc.fAtlasLoc,
                                  /*transposed=*/false,
                                  Flags::kNone,
                                  /*expectShaderClamp=*/true);
                }
            }
        }
    }
}
