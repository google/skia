/*
 * Copyright 2026 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "bench/Benchmark.h"
#include "include/core/SkAlphaType.h"
#include "include/core/SkBitmap.h"
#include "include/core/SkColor.h"
#include "include/core/SkColorType.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkPixmap.h"
#include "include/core/SkRect.h"
#include "include/core/SkString.h"

#include <optional>

namespace {

class PixmapEraseBench final : public Benchmark {
public:
    PixmapEraseBench(SkColorType colorType,
                     const char* colorTypeName,
                     SkColor4f color,
                     const char* colorName,
                     int width,
                     int height,
                     std::optional<SkIRect> subset = std::nullopt,
                     const char* subsetSuffix = "")
            : fColorType(colorType)
            , fColor(color)
            , fWidth(width)
            , fHeight(height)
            , fSubset(subset)
            , fName(SkStringPrintf("pixmap_erase_%s_%s_%dx%d%s",
                                   colorTypeName,
                                   colorName,
                                   width,
                                   height,
                                   subsetSuffix)) {}

private:
    const char* onGetName() override { return fName.c_str(); }
    bool isSuitableFor(Backend backend) override { return backend == Backend::kNonRendering; }

    void onPerCanvasPreDraw(SkCanvas*) override {
        const SkAlphaType alphaType =
                SkColorTypeIsAlwaysOpaque(fColorType) ? kOpaque_SkAlphaType : kPremul_SkAlphaType;
        fBitmap.allocPixels(SkImageInfo::Make(fWidth, fHeight, fColorType, alphaType));
        // Pre-fault pages so nanobench's initial calibration draw does not pay OS page-fault cost.
        fBitmap.eraseColor(0xFF112233);
        fBitmap.peekPixels(&fPixmap);
    }

    void onPerCanvasPostDraw(SkCanvas*) override {
        fPixmap.reset();
        fBitmap.reset();
    }

    void onDraw(int loops, SkCanvas*) override {
        const SkIRect* subsetPtr = fSubset.has_value() ? &(*fSubset) : nullptr;
        for (int i = 0; i < loops; ++i) {
            fPixmap.erase(fColor, subsetPtr);
        }
    }

    SkColorType fColorType;
    SkColor4f fColor;
    int fWidth;
    int fHeight;
    std::optional<SkIRect> fSubset;
    SkBitmap fBitmap;
    SkPixmap fPixmap;
    SkString fName;
};

constexpr SkColor4f kOpaqueBlue = {0.2f, 0.4f, 0.6f, 1.0f};

}  // namespace

#define DEF_ERASE_BENCH(ct, ctName, color, colorName, w, h) \
    DEF_BENCH(return new PixmapEraseBench(ct, ctName, color, colorName, w, h);)

DEF_ERASE_BENCH(kRGBA_8888_SkColorType, "8888", SkColors::kTransparent, "transparent", 96, 96)
DEF_ERASE_BENCH(kRGBA_8888_SkColorType, "8888", SkColors::kTransparent, "transparent", 256, 256)
DEF_BENCH(return new PixmapEraseBench(kRGBA_8888_SkColorType,
                                      "8888",
                                      SkColors::kTransparent,
                                      "transparent",
                                      256,
                                      256,
                                      SkIRect::MakeXYWH(16, 16, 128, 128),
                                      "_subset");)
DEF_ERASE_BENCH(kRGBA_8888_SkColorType, "8888", SkColors::kTransparent, "transparent", 1024, 1024)
DEF_ERASE_BENCH(kRGBA_8888_SkColorType, "8888", SkColors::kWhite, "white", 256, 256)
DEF_ERASE_BENCH(kRGBA_8888_SkColorType, "8888", kOpaqueBlue, "color", 256, 256)
DEF_ERASE_BENCH(kAlpha_8_SkColorType, "A8", SkColors::kTransparent, "transparent", 256, 256)
DEF_ERASE_BENCH(kRGBA_F16_SkColorType, "F16", SkColors::kTransparent, "transparent", 256, 256)

#undef DEF_ERASE_BENCH
