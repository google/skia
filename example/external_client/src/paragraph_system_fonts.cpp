/*
 * Copyright 2026 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

// Lays out a multi-script paragraph with SkParagraph using the platform's system fonts and
// Unicode support, then writes it to a PNG. The BUILD rule picks the SkFontMgr and SkUnicode
// backends per OS; the macros below are defined by those Bazel targets

#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkFontMgr.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkPixmap.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkStream.h"
#include "include/core/SkSurface.h"
#include "include/encode/SkPngEncoder.h"
#include "modules/skparagraph/include/FontCollection.h"
#include "modules/skparagraph/include/Paragraph.h"
#include "modules/skparagraph/include/ParagraphBuilder.h"
#include "modules/skparagraph/include/ParagraphStyle.h"
#include "modules/skparagraph/include/TextStyle.h"
#include "modules/skunicode/include/SkUnicode.h"

#if defined(SK_FONTMGR_CORETEXT_AVAILABLE)
#include "include/ports/SkFontMgr_mac_ct.h"
#elif defined(SK_FONTMGR_DIRECTWRITE_AVAILABLE)
#include "include/ports/SkTypeface_win.h"
#elif defined(SK_FONTMGR_FONTCONFIG_AVAILABLE)
#include "include/ports/SkFontMgr_fontconfig.h"
#include "include/ports/SkFontScanner_FreeType.h"
#else
#error "Depend on fontmgr_coretext, fontmgr_win_dw or fontmgr_fontconfig"
#endif

#if defined(SK_UNICODE_APPLE_IMPLEMENTATION)
#include "modules/skunicode/include/SkUnicode_apple.h"
#elif defined(SK_UNICODE_ICU_IMPLEMENTATION)
#include "modules/skunicode/include/SkUnicode_icu.h"
#else
#error "Depend on skunicode_apple or skunicode_icu"
#endif

#include <cmath>
#include <cstdio>
#include <memory>

using skia::textlayout::FontCollection;
using skia::textlayout::Paragraph;
using skia::textlayout::ParagraphBuilder;
using skia::textlayout::ParagraphStyle;
using skia::textlayout::TextStyle;

namespace {

// Several scripts and both directions, so the output shows system font fallback and BiDi
constexpr char kText[] =
        "SkParagraph with system fonts. "
        "Русский, ελληνικά, עברית, العربية, 中文, 日本語, 한국어.";

sk_sp<SkFontMgr> make_system_font_mgr() {
#if defined(SK_FONTMGR_CORETEXT_AVAILABLE)
    return SkFontMgr_New_CoreText(nullptr);
#elif defined(SK_FONTMGR_DIRECTWRITE_AVAILABLE)
    return SkFontMgr_New_DirectWrite();
#else
    return SkFontMgr_New_FontConfig(nullptr, SkFontScanner_Make_FreeType());
#endif
}

sk_sp<SkUnicode> make_unicode() {
#if defined(SK_UNICODE_APPLE_IMPLEMENTATION)
    return SkUnicodes::Apple::Make();
#else
    return SkUnicodes::ICU::Make();
#endif
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        printf("Usage: %s <name.png>\n", argv[0]);
        return 1;
    }
    sk_sp<SkFontMgr> fontMgr = make_system_font_mgr();
    sk_sp<SkUnicode> unicode = make_unicode();
    if (!fontMgr || !unicode) {
        printf("Cannot create the system SkFontMgr or SkUnicode\n");
        return 1;
    }

    auto fontCollection = sk_make_sp<FontCollection>();
    fontCollection->setDefaultFontManager(fontMgr);

    TextStyle textStyle;
    textStyle.setColor(SK_ColorBLACK);
    textStyle.setFontSize(20);
    ParagraphStyle paragraphStyle;
    paragraphStyle.setTextStyle(textStyle);

    std::unique_ptr<ParagraphBuilder> builder =
            ParagraphBuilder::make(paragraphStyle, fontCollection, unicode);
    builder->addText(kText);
    std::unique_ptr<Paragraph> paragraph = builder->Build();

    constexpr int kWidth = 400;
    constexpr int kMargin = 10;
    paragraph->layout(kWidth - 2 * kMargin);
    int height = static_cast<int>(std::ceil(paragraph->getHeight())) + 2 * kMargin;

    sk_sp<SkSurface> surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(kWidth, height));
    if (!surface) {
        printf("Cannot create a %dx%d raster surface\n", kWidth, height);
        return 1;
    }
    SkCanvas* canvas = surface->getCanvas();
    canvas->clear(SK_ColorWHITE);
    paragraph->paint(canvas, kMargin, kMargin);

    SkFILEWStream output(argv[1]);
    SkPixmap pixmap;
    if (!output.isValid() || !surface->peekPixels(&pixmap) ||
        !SkPngEncoder::Encode(&output, pixmap, {})) {
        printf("Cannot write %s\n", argv[1]);
        return 1;
    }
    return 0;
}
