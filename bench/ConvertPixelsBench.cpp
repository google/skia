/*
 * Copyright 2026 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "bench/Benchmark.h"
#include "include/core/SkAlphaType.h"
#include "include/core/SkColor.h"
#include "include/core/SkColorType.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkString.h"
#include "src/core/SkConvertPixels.h"

#include <cstdint>

namespace {

class ConvertPixels1x1Bench : public Benchmark {
public:
    ConvertPixels1x1Bench(const char* name, SkAlphaType srcAT, SkColorType dstCT, SkAlphaType dstAT)
            : fName(SkStringPrintf("convert_pixels_1x1_f32_%s", name))
            , fSrcInfo(SkImageInfo::Make(1, 1, kRGBA_F32_SkColorType, srcAT))
            , fDstInfo(SkImageInfo::Make(1, 1, dstCT, dstAT)) {}

    bool isSuitableFor(Backend backend) override { return backend == Backend::kNonRendering; }

    const char* onGetName() override { return fName.c_str(); }

    void onDraw(int loops, SkCanvas*) override {
        static constexpr SkColor4f kColors[4] = {
                {0.0f, 0.0f, 0.0f, 0.0f},
                {1.0f, 1.0f, 1.0f, 1.0f},
                {0.25f, 0.5f, 0.75f, 1.0f},
                {0.1f, 0.4f, 0.9f, 0.5f},
        };
        uint64_t dstPixel[2] = {};
        uint64_t acc = 0;
        for (int loop = 0; loop < loops; ++loop) {
            for (int i = 0; i < 64; ++i) {
                const SkColor4f& c = kColors[i & 3];
                (void)SkConvertPixels(
                        fDstInfo, dstPixel, sizeof(dstPixel), fSrcInfo, &c, sizeof(c));
                acc ^= dstPixel[0] ^ dstPixel[1];
            }
        }
        [[maybe_unused]] volatile uint64_t sink = acc;
    }

private:
    SkString fName;
    SkImageInfo fSrcInfo;
    SkImageInfo fDstInfo;
};

}  // namespace

DEF_BENCH(return new ConvertPixels1x1Bench("to_8888_pm",
                                           kPremul_SkAlphaType,
                                           kRGBA_8888_SkColorType,
                                           kPremul_SkAlphaType);)
DEF_BENCH(return new ConvertPixels1x1Bench("to_8888_unpremul_to_pm",
                                           kUnpremul_SkAlphaType,
                                           kRGBA_8888_SkColorType,
                                           kPremul_SkAlphaType);)
DEF_BENCH(return new ConvertPixels1x1Bench(
                         "to_565", kPremul_SkAlphaType, kRGB_565_SkColorType, kOpaque_SkAlphaType);)
DEF_BENCH(return new ConvertPixels1x1Bench("to_f16",
                                           kPremul_SkAlphaType,
                                           kRGBA_F16_SkColorType,
                                           kPremul_SkAlphaType);)
