/*
 * Copyright 2014 Google Inc.
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkBitmap.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkFont.h"
#include "include/core/SkFontArguments.h"
#include "include/core/SkFontMgr.h"
#include "include/core/SkFontStyle.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPoint.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkScalar.h"
#include "include/core/SkStream.h"
#include "include/core/SkString.h"
#include "include/core/SkTypeface.h"
#include "include/core/SkTypes.h"
#include "include/encode/SkPngEncoder.h"
#include "include/ports/SkFontMgr_fontconfig.h"
#include "src/ports/SkFontMgr_fontconfig_priv.h"

#ifdef SK_TYPEFACE_FACTORY_FONTATIONS
#include "include/ports/SkFontScanner_Fontations.h"
#endif
#ifdef SK_TYPEFACE_FACTORY_FREETYPE
#include "include/ports/SkFontScanner_FreeType.h"
#endif
#include "tests/Test.h"
#include "tools/Resources.h"

#include <array>
#include <fontconfig/fontconfig.h>
#include <memory>
#include <string>
#include <vector>

namespace {

bool bitmap_compare(const SkBitmap& ref, const SkBitmap& test) {
    auto count = 0;
    for (int y = 0; y < test.height(); ++y) {
        for (int x = 0; x < test.width(); ++x) {
            SkColor testColor = test.getColor(x, y);
            SkColor refColor = ref.getColor(x, y);
            if (refColor != testColor) {
                ++count;
                if ((false)) {
                    SkDebugf("%d: (%d,%d) ", count, x, y);
                }
            }
        }
    }
    return (count == 0);
}

FcConfig* build_fontconfig_with_fontfile(const char* fontFilename) {
    FcConfig* config = FcConfigCreate();

    // FontConfig may modify the passed path (make absolute or other).
    FcConfigSetSysRoot(config, reinterpret_cast<const FcChar8*>(GetResourcePath("").c_str()));
    // FontConfig will lexically compare paths against its version of the sysroot.
    SkString fontFilePath(reinterpret_cast<const char*>(FcConfigGetSysRoot(config)));
    fontFilePath += fontFilename;
    FcConfigAppFontAddFile(config, reinterpret_cast<const FcChar8*>(fontFilePath.c_str()));

    FcConfigBuildFonts(config);
    return config;
}

FcConfig* build_fontconfig_from_resources() {

    SkString path = GetResourcePath("");
    SkString content;
    content.append("<?xml version=\"1.0\" encoding=\"utf-8\"?>"
                   "<!DOCTYPE fontconfig SYSTEM \"fonts.dtd\">"
                   "<fontconfig>\n"
                   "<dir>/fonts</dir>\n");
    content.append("<match target=\"font\">\n"
                   "   <edit name=\"embolden\" mode=\"assign\">\n"
                   "       <bool>true</bool>\n"
                   "   </edit>\n"
                   "</match>");
    content.append("</fontconfig>\n");
    FcConfig* fc_config = FcConfigCreate();
    FcConfigSetSysRoot(fc_config, reinterpret_cast<const FcChar8*>(path.c_str()));
    if (FcConfigParseAndLoadFromMemory(
                fc_config, reinterpret_cast<const FcChar8*>(content.c_str()),
                FcTrue) != FcTrue) {
        SkDebugf("FcConfigParseAndLoadFromMemory\n");
    }
    if (FcConfigBuildFonts(fc_config) != FcTrue) {
        SkDebugf("!FcConfigBuildFonts\n");
    }
    return fc_config;
}

[[maybe_unused]]
static void write_bitmap(const SkBitmap* bm, const char fileName[]) {
    SkFILEWStream file(fileName);
    SkAssertResult(file.isValid());
    SkAssertResult(SkPngEncoder::Encode(&file, bm->pixmap(), {}));
}

void add_pattern_string(FcPattern* pattern, const char* object, const char* value, bool strong) {
    FcValue val;
    val.type = FcTypeString;
    val.u.s = reinterpret_cast<const FcChar8*>(value);

    if (strong) {
        FcPatternAdd(pattern, object, val, FcTrue);
        return;
    }

    FcPatternAddWeak(pattern, object, val, FcTrue);
}

std::vector<std::string> get_pattern_strings(FcPattern* pattern, const char* object) {
    std::vector<std::string> results;
    for (int id = 0;; ++id) {
        FcChar8* val = nullptr;
        FcResult res = FcPatternGetString(pattern, object, id, &val);
        if (res != FcResultMatch || !val) {
            break;
        }
        results.push_back(reinterpret_cast<const char*>(val));
    }
    return results;
}

}  // namespace

DEF_TEST(FontMgrFontConfig, reporter) {
    FcConfig* config = build_fontconfig_with_fontfile("/fonts/Distortable.ttf");

    sk_sp<SkFontMgr> fontMgr(SkFontMgr_New_FontConfig(config, SkFontScanner_Make_FreeType()));
    sk_sp<SkTypeface> typeface(fontMgr->legacyMakeTypeface("Distortable", SkFontStyle()));
    if (!typeface) {
        ERRORF(reporter, "Could not find typeface. FcVersion: %d", FcGetVersion());
        return;
    }

    SkBitmap bitmapStream;
    bitmapStream.allocN32Pixels(64, 64);
    SkCanvas canvasStream(bitmapStream);
    canvasStream.drawColor(SK_ColorWHITE);

    SkBitmap bitmapClone;
    bitmapClone.allocN32Pixels(64, 64);
    SkCanvas canvasClone(bitmapClone);
    canvasStream.drawColor(SK_ColorWHITE);

    SkPaint paint;
    paint.setColor(SK_ColorGRAY);

    constexpr float kTextSize = 20;

    std::unique_ptr<SkStreamAsset> distortableStream(
            GetResourceAsStream("fonts/Distortable.ttf"));
    if (!distortableStream) {
        return;
    }

    SkPoint point = SkPoint::Make(20.0f, 20.0f);
    SkFourByteTag tag = SkSetFourByteTag('w', 'g', 'h', 't');

    for (int i = 0; i < 10; ++i) {
        SkScalar styleValue =
            SkDoubleToScalar(0.5 + i * ((2.0 - 0.5) / 10));
        SkFontArguments::VariationPosition::Coordinate
            coordinates[] = {{tag, styleValue}};
        SkFontArguments::VariationPosition
            position = {coordinates, std::size(coordinates)};

        SkFont fontStream(
            fontMgr->makeFromStream(distortableStream->duplicate(),
                                    SkFontArguments().setVariationDesignPosition(position)),
            kTextSize);
        fontStream.setEdging(SkFont::Edging::kSubpixelAntiAlias);

        SkFont fontClone(
            typeface->makeClone(SkFontArguments().setVariationDesignPosition(position)), kTextSize);
        fontClone.setEdging(SkFont::Edging::kSubpixelAntiAlias);

        constexpr char text[] = "abc";

        canvasStream.drawColor(SK_ColorWHITE);
        canvasStream.drawString(text, point.fX, point.fY, fontStream, paint);

        canvasClone.drawColor(SK_ColorWHITE);
        canvasClone.drawString(text, point.fX, point.fY, fontClone, paint);

        bool success = bitmap_compare(bitmapStream, bitmapClone);
        REPORTER_ASSERT(reporter, success);
    }
}

void testAllBold(sk_sp<SkFontMgr> fontMgr, skiatest::Reporter* reporter) {
    constexpr float kTextSize = 20;
    constexpr char text[] = "abc";

    SkString filePath = GetResourcePath("fonts/Roboto-Regular.ttf");
    sk_sp<SkTypeface> dataTypeface(fontMgr->makeFromFile(filePath.c_str(), 0));
    if (!dataTypeface) {
        ERRORF(reporter, "Could not find data typeface. FcVersion: %d", FcGetVersion());
        return;
    }

    SkFont dataFont(dataTypeface, kTextSize);
    dataFont.setEmbolden(true);

    sk_sp<SkTypeface> matchTypeface(fontMgr->matchFamilyStyle("Roboto", SkFontStyle()));
    if (!matchTypeface) {
        ERRORF(reporter, "Could not find match typeface. FcVersion: %d", FcGetVersion());
        return;
    }
    SkFont matchFont(matchTypeface, kTextSize);

    SkBitmap bitmapData;
    bitmapData.allocN32Pixels(64, 64);
    SkCanvas canvasData(bitmapData);

    SkBitmap bitmapMatch;
    bitmapMatch.allocN32Pixels(64, 64);
    SkCanvas canvasMatch(bitmapMatch);

    SkPaint paint;
    paint.setColor(SK_ColorBLACK);

    canvasData.drawColor(SK_ColorGRAY);
    canvasData.drawString(text, 20.0f, 20.0f, dataFont, paint);
    if ((false)) {
        // In case we wonder what's been painted
        SkString dataPath = GetResourcePath("/fonts/data.png");
        write_bitmap(&bitmapData, dataPath.c_str());
    }

    canvasMatch.drawColor(SK_ColorGRAY);
    canvasMatch.drawString(text, 20.0f, 20.0f, matchFont, paint);
    if ((false)) {
        SkString matchPath = GetResourcePath("/fonts/match.png");
        write_bitmap(&bitmapMatch, matchPath.c_str());
    }

    bool success = bitmap_compare(bitmapData, bitmapMatch);
    REPORTER_ASSERT(reporter, success);
}

#if defined(SK_TYPEFACE_FACTORY_FREETYPE)
DEF_TEST(FontMgrFontConfig_FreeType_AllBold, reporter) {

    FcConfig* config = build_fontconfig_from_resources();
    sk_sp<SkFontMgr> fontMgr(SkFontMgr_New_FontConfig(config, SkFontScanner_Make_FreeType()));

    testAllBold(fontMgr, reporter);
}
#endif

#if defined(SK_TYPEFACE_FACTORY_FONTATIONS)
DEF_TEST(FontMgrFontConfig_Fontations_AllBold, reporter) {

    FcConfig* config = build_fontconfig_from_resources();
    sk_sp<SkFontMgr> fontMgr(SkFontMgr_New_FontConfig(config, SkFontScanner_Make_Fontations()));

    testAllBold(fontMgr, reporter);
}
#endif

#if defined(SK_TYPEFACE_FACTORY_FREETYPE) && defined(SK_TYPEFACE_FACTORY_FONTATIONS)
// The results may not match but it's still interesting to run sometimes
DEF_TEST_DISABLED(FontMgrFontConfig_MatchFonts, reporter) {
    FcConfig* config = build_fontconfig_from_resources();
    sk_sp<SkFontMgr> freeTypeFontMgr(
            SkFontMgr_New_FontConfig(config, SkFontScanner_Make_FreeType()));
    sk_sp<SkFontMgr> fontationsFontMgr(
            SkFontMgr_New_FontConfig(config, SkFontScanner_Make_Fontations()));

    constexpr float kTextSize = 20;
    constexpr char text[] = "abc";

    sk_sp<SkTypeface> dataTypeface(freeTypeFontMgr->matchFamilyStyle("Roboto", SkFontStyle()));
    if (!dataTypeface) {
        ERRORF(reporter, "Could not find data typeface. FcVersion: %d", FcGetVersion());
        return;
    }
    SkFont dataFont(dataTypeface, kTextSize);

    sk_sp<SkTypeface> matchTypeface(fontationsFontMgr->matchFamilyStyle("Roboto", SkFontStyle()));
    if (!matchTypeface) {
        ERRORF(reporter, "Could not find match typeface. FcVersion: %d", FcGetVersion());
        return;
    }
    SkFont matchFont(matchTypeface, kTextSize);

    SkBitmap bitmapData;
    bitmapData.allocN32Pixels(64, 64);
    SkCanvas canvasData(bitmapData);

    SkBitmap bitmapMatch;
    bitmapMatch.allocN32Pixels(64, 64);
    SkCanvas canvasMatch(bitmapMatch);

    SkPaint paint;
    paint.setColor(SK_ColorBLACK);

    canvasData.drawColor(SK_ColorGRAY);
    canvasData.drawString(text, 20.0f, 20.0f, dataFont, paint);
    if ((false)) {
        // In case we wonder what's been painted
        SkString dataPath = GetResourcePath("/fonts/data.png");
        write_bitmap(&bitmapData, dataPath.c_str());
    }

    canvasMatch.drawColor(SK_ColorGRAY);
    canvasMatch.drawString(text, 20.0f, 20.0f, matchFont, paint);
    if ((false)) {
        SkString matchPath = GetResourcePath("/fonts/match.png");
        write_bitmap(&bitmapMatch, matchPath.c_str());
    }

    bool success = bitmap_compare(bitmapData, bitmapMatch);
    REPORTER_ASSERT(reporter, success);
}
#endif

DEF_TEST(FontMgrFontConfig_MatchFamilyStyleCharacter, reporter) {
    FcConfig* config = build_fontconfig_with_fontfile("/fonts/Roboto-Regular.ttf");
    sk_sp<SkFontMgr> fontMgr(SkFontMgr_New_FontConfig(config, SkFontScanner_Make_FreeType()));
    const char* bcp47[] = {"en"};

    // Each character is found in a font which has it, also when the request repeats.
    for (SkUnichar character : {'A', 'b', 'A'}) {
        sk_sp<SkTypeface> typeface(fontMgr->matchFamilyStyleCharacter(
                "Roboto", SkFontStyle(), bcp47, std::size(bcp47), character));
        REPORTER_ASSERT(reporter, typeface);
        REPORTER_ASSERT(reporter, typeface && typeface->unicharToGlyph(character) != 0);
    }

    // No font has a private use character of plane 16.
    sk_sp<SkTypeface> none(fontMgr->matchFamilyStyleCharacter(
            "Roboto", SkFontStyle(), bcp47, std::size(bcp47), 0x10FFFD));
    REPORTER_ASSERT(reporter, !none);

    // Unicode has no character above U+10FFFF. FcCharSet keeps a page number in 16 bits, so the
    // page of 0x1000041 has the number of the page of 'A' there.
    for (SkUnichar character : {-1, 0x110000, 0x1000000, 0x1000041}) {
        sk_sp<SkTypeface> outOfUnicode(fontMgr->matchFamilyStyleCharacter(
                "Roboto", SkFontStyle(), bcp47, std::size(bcp47), character));
        REPORTER_ASSERT(reporter, !outOfUnicode);
    }
}

DEF_TEST(FontMgrFontConfig_MatchFamilyStyleCharacter_Color, reporter) {
    // FcFontMatch ranks FC_COLOR above FC_CHARSET, so a color font without the character wins.
    const char* content = "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
                          "<!DOCTYPE fontconfig SYSTEM \"fonts.dtd\">"
                          "<fontconfig>"
                          "<match target=\"pattern\">"
                          "<edit name=\"color\" mode=\"assign\"><bool>true</bool></edit>"
                          "</match>"
                          "</fontconfig>";
    FcConfig* config = FcConfigCreate();
    FcConfigParseAndLoadFromMemory(config, reinterpret_cast<const FcChar8*>(content), FcTrue);
    for (const char* file : {"fonts/Roboto-Regular.ttf", "fonts/planetcolr.ttf"}) {
        FcConfigAppFontAddFile(config,
                               reinterpret_cast<const FcChar8*>(GetResourcePath(file).c_str()));
    }
    FcConfigBuildFonts(config);
    sk_sp<SkFontMgr> fontMgr(SkFontMgr_New_FontConfig(config, SkFontScanner_Make_FreeType()));

    sk_sp<SkTypeface> none(
            fontMgr->matchFamilyStyleCharacter("Roboto", SkFontStyle(), nullptr, 0, 'A'));
    REPORTER_ASSERT(reporter, !none);

    sk_sp<SkTypeface> color(
            fontMgr->matchFamilyStyleCharacter("Roboto", SkFontStyle(), nullptr, 0, 0x263F));
    REPORTER_ASSERT(reporter, color && color->unicharToGlyph(0x263F) != 0);
}

DEF_TEST(FontMgrFontConfig_MatchFamily_AliasOrder, reporter) {
    // Both fonts are Regular, so only the order of families in the alias tells them apart
    const char* content =
            "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
            "<!DOCTYPE fontconfig SYSTEM \"fonts.dtd\">"
            "<fontconfig>"
            "<alias binding=\"same\"><family>ColorFirst</family><prefer>"
            "<family>Emoji COLR</family><family>Emoji EBDT</family>"
            "</prefer></alias>"
            "<alias binding=\"same\"><family>MonoFirst</family><prefer>"
            "<family>Emoji EBDT</family><family>Emoji COLR</family>"
            "</prefer></alias>"
            "</fontconfig>";
    FcConfig* config = FcConfigCreate();
    FcConfigParseAndLoadFromMemory(config, reinterpret_cast<const FcChar8*>(content), FcTrue);
    for (const char* file : {"fonts/colr.ttf", "fonts/ebdt_glyf.ttf"}) {
        FcConfigAppFontAddFile(config,
                               reinterpret_cast<const FcChar8*>(GetResourcePath(file).c_str()));
    }
    FcConfigBuildFonts(config);
    sk_sp<SkFontMgr> fontMgr(SkFontMgr_New_FontConfig(config, SkFontScanner_Make_FreeType()));

    struct {
        const char* alias;
        const char* family;
    } const kCases[] = {{"ColorFirst", "Emoji COLR"}, {"MonoFirst", "Emoji EBDT"}};
    for (const auto& c : kCases) {
        sk_sp<SkFontStyleSet> set(fontMgr->matchFamily(c.alias));
        REPORTER_ASSERT(reporter, set && set->count() == 2, "%s", c.alias);
        sk_sp<SkTypeface> fromSet = set ? set->matchStyle(SkFontStyle()) : nullptr;
        sk_sp<SkTypeface> direct(fontMgr->matchFamilyStyle(c.alias, SkFontStyle()));
        REPORTER_ASSERT(reporter, fromSet && direct, "%s", c.alias);
        if (!fromSet || !direct) {
            continue;
        }
        SkString fromSetFamily, directFamily;
        fromSet->getFamilyName(&fromSetFamily);
        direct->getFamilyName(&directFamily);
        REPORTER_ASSERT(reporter,
                        fromSetFamily.equals(c.family),
                        "%s: matchStyle gives %s",
                        c.alias,
                        fromSetFamily.c_str());
        REPORTER_ASSERT(reporter,
                        directFamily.equals(c.family),
                        "%s: matchFamilyStyle gives %s",
                        c.alias,
                        directFamily.c_str());
    }
}

DEF_TEST(FontMgrFontConfig_remove_weak, reporter) {
    using UniqueFcPattern = std::unique_ptr<FcPattern, SkFunctionObject<FcPatternDestroy>>;

    // 1. Empty pattern (no elements of FC_FAMILY)
    {
        UniqueFcPattern pattern(FcPatternCreate());
        SkFontMgr_fontconfig_priv::remove_weak(pattern.get(), FC_FAMILY);
        std::vector<std::string> families = get_pattern_strings(pattern.get(), FC_FAMILY);
        REPORTER_ASSERT(reporter, families.empty());
    }

    // 2. Single strong element: [Strong1] -> [Strong1]
    {
        UniqueFcPattern pattern(FcPatternCreate());
        add_pattern_string(pattern.get(), FC_FAMILY, "Strong1", true);
        SkFontMgr_fontconfig_priv::remove_weak(pattern.get(), FC_FAMILY);
        std::vector<std::string> families = get_pattern_strings(pattern.get(), FC_FAMILY);
        REPORTER_ASSERT(reporter, (families == std::vector<std::string>{"Strong1"}));
    }

    // 3. Single weak element: [Weak1] -> [Weak1] (all weak, pattern left alone)
    {
        UniqueFcPattern pattern(FcPatternCreate());
        add_pattern_string(pattern.get(), FC_FAMILY, "Weak1", false);
        SkFontMgr_fontconfig_priv::remove_weak(pattern.get(), FC_FAMILY);
        std::vector<std::string> families = get_pattern_strings(pattern.get(), FC_FAMILY);
        REPORTER_ASSERT(reporter, (families == std::vector<std::string>{"Weak1"}));
    }

    // 4. All strong elements: [Strong1, Strong2, Strong3] -> [Strong1, Strong2, Strong3]
    {
        UniqueFcPattern pattern(FcPatternCreate());
        add_pattern_string(pattern.get(), FC_FAMILY, "Strong1", true);
        add_pattern_string(pattern.get(), FC_FAMILY, "Strong2", true);
        add_pattern_string(pattern.get(), FC_FAMILY, "Strong3", true);
        SkFontMgr_fontconfig_priv::remove_weak(pattern.get(), FC_FAMILY);
        std::vector<std::string> families = get_pattern_strings(pattern.get(), FC_FAMILY);
        REPORTER_ASSERT(reporter,
                        (families == std::vector<std::string>{"Strong1", "Strong2", "Strong3"}));
    }

    // 5. All weak elements: [Weak1, Weak2, Weak3] -> [Weak1, Weak2, Weak3] (all weak, pattern left
    // alone)
    {
        UniqueFcPattern pattern(FcPatternCreate());
        add_pattern_string(pattern.get(), FC_FAMILY, "Weak1", false);
        add_pattern_string(pattern.get(), FC_FAMILY, "Weak2", false);
        add_pattern_string(pattern.get(), FC_FAMILY, "Weak3", false);
        SkFontMgr_fontconfig_priv::remove_weak(pattern.get(), FC_FAMILY);
        std::vector<std::string> families = get_pattern_strings(pattern.get(), FC_FAMILY);
        REPORTER_ASSERT(reporter,
                        (families == std::vector<std::string>{"Weak1", "Weak2", "Weak3"}));
    }

    // 6. Strong followed by weak: [Strong1, Weak1] -> [Strong1]
    {
        UniqueFcPattern pattern(FcPatternCreate());
        add_pattern_string(pattern.get(), FC_FAMILY, "Strong1", true);
        add_pattern_string(pattern.get(), FC_FAMILY, "Weak1", false);
        SkFontMgr_fontconfig_priv::remove_weak(pattern.get(), FC_FAMILY);
        std::vector<std::string> families = get_pattern_strings(pattern.get(), FC_FAMILY);
        REPORTER_ASSERT(reporter, (families == std::vector<std::string>{"Strong1"}));
    }

    // 7. Strong followed by multiple weaks: [Strong1, Weak1, Weak2, Weak3] -> [Strong1]
    {
        UniqueFcPattern pattern(FcPatternCreate());
        add_pattern_string(pattern.get(), FC_FAMILY, "Strong1", true);
        add_pattern_string(pattern.get(), FC_FAMILY, "Weak1", false);
        add_pattern_string(pattern.get(), FC_FAMILY, "Weak2", false);
        add_pattern_string(pattern.get(), FC_FAMILY, "Weak3", false);
        SkFontMgr_fontconfig_priv::remove_weak(pattern.get(), FC_FAMILY);
        std::vector<std::string> families = get_pattern_strings(pattern.get(), FC_FAMILY);
        REPORTER_ASSERT(reporter, (families == std::vector<std::string>{"Strong1"}));
    }

    // 8. Weak followed by strong: [Weak1, Strong1] -> [Weak1, Strong1] (weak before strong is kept)
    {
        UniqueFcPattern pattern(FcPatternCreate());
        add_pattern_string(pattern.get(), FC_FAMILY, "Weak1", false);
        add_pattern_string(pattern.get(), FC_FAMILY, "Strong1", true);
        SkFontMgr_fontconfig_priv::remove_weak(pattern.get(), FC_FAMILY);
        std::vector<std::string> families = get_pattern_strings(pattern.get(), FC_FAMILY);
        REPORTER_ASSERT(reporter, (families == std::vector<std::string>{"Weak1", "Strong1"}));
    }

    // 9. Multiple weaks followed by strong: [Weak1, Weak2, Strong1] -> [Weak1, Weak2, Strong1]
    {
        UniqueFcPattern pattern(FcPatternCreate());
        add_pattern_string(pattern.get(), FC_FAMILY, "Weak1", false);
        add_pattern_string(pattern.get(), FC_FAMILY, "Weak2", false);
        add_pattern_string(pattern.get(), FC_FAMILY, "Strong1", true);
        SkFontMgr_fontconfig_priv::remove_weak(pattern.get(), FC_FAMILY);
        std::vector<std::string> families = get_pattern_strings(pattern.get(), FC_FAMILY);
        REPORTER_ASSERT(reporter,
                        (families == std::vector<std::string>{"Weak1", "Weak2", "Strong1"}));
    }

    // 10. Weak, strong, weak: [Weak1, Strong1, Weak2] -> [Weak1, Strong1] (only weaks after last
    // strong removed)
    {
        UniqueFcPattern pattern(FcPatternCreate());
        add_pattern_string(pattern.get(), FC_FAMILY, "Weak1", false);
        add_pattern_string(pattern.get(), FC_FAMILY, "Strong1", true);
        add_pattern_string(pattern.get(), FC_FAMILY, "Weak2", false);
        SkFontMgr_fontconfig_priv::remove_weak(pattern.get(), FC_FAMILY);
        std::vector<std::string> families = get_pattern_strings(pattern.get(), FC_FAMILY);
        REPORTER_ASSERT(reporter, (families == std::vector<std::string>{"Weak1", "Strong1"}));
    }

    // 11. Complex interspersed: [Weak1, Strong1, Weak2, Strong2, Weak3, Weak4] -> [Weak1, Strong1,
    // Weak2, Strong2]
    {
        UniqueFcPattern pattern(FcPatternCreate());
        add_pattern_string(pattern.get(), FC_FAMILY, "Weak1", false);
        add_pattern_string(pattern.get(), FC_FAMILY, "Strong1", true);
        add_pattern_string(pattern.get(), FC_FAMILY, "Weak2", false);
        add_pattern_string(pattern.get(), FC_FAMILY, "Strong2", true);
        add_pattern_string(pattern.get(), FC_FAMILY, "Weak3", false);
        add_pattern_string(pattern.get(), FC_FAMILY, "Weak4", false);
        SkFontMgr_fontconfig_priv::remove_weak(pattern.get(), FC_FAMILY);
        std::vector<std::string> families = get_pattern_strings(pattern.get(), FC_FAMILY);
        REPORTER_ASSERT(
                reporter,
                (families == std::vector<std::string>{"Weak1", "Strong1", "Weak2", "Strong2"}));
    }

    // 12. Multiple strongs followed by multiple weaks: [Strong1, Strong2, Weak1, Weak2] ->
    // [Strong1, Strong2]
    {
        UniqueFcPattern pattern(FcPatternCreate());
        add_pattern_string(pattern.get(), FC_FAMILY, "Strong1", true);
        add_pattern_string(pattern.get(), FC_FAMILY, "Strong2", true);
        add_pattern_string(pattern.get(), FC_FAMILY, "Weak1", false);
        add_pattern_string(pattern.get(), FC_FAMILY, "Weak2", false);
        SkFontMgr_fontconfig_priv::remove_weak(pattern.get(), FC_FAMILY);
        std::vector<std::string> families = get_pattern_strings(pattern.get(), FC_FAMILY);
        REPORTER_ASSERT(reporter, (families == std::vector<std::string>{"Strong1", "Strong2"}));
    }

    // 13. Targeting FC_POSTSCRIPT_NAME while preserving other objects like FC_FAMILY
    {
        UniqueFcPattern pattern(FcPatternCreate());
        add_pattern_string(pattern.get(), FC_POSTSCRIPT_NAME, "PSStrong", true);
        add_pattern_string(pattern.get(), FC_POSTSCRIPT_NAME, "PSWeak", false);
        add_pattern_string(pattern.get(), FC_FAMILY, "FamStrong", true);
        add_pattern_string(pattern.get(), FC_FAMILY, "FamWeak", false);

        SkFontMgr_fontconfig_priv::remove_weak(pattern.get(), FC_POSTSCRIPT_NAME);

        std::vector<std::string> psNames = get_pattern_strings(pattern.get(), FC_POSTSCRIPT_NAME);
        REPORTER_ASSERT(reporter, (psNames == std::vector<std::string>{"PSStrong"}));

        std::vector<std::string> families = get_pattern_strings(pattern.get(), FC_FAMILY);
        REPORTER_ASSERT(reporter, (families == std::vector<std::string>{"FamStrong", "FamWeak"}));
    }

    // 14. Non-string attributes (e.g. FC_SLANT, FC_WEIGHT) are preserved
    {
        UniqueFcPattern pattern(FcPatternCreate());
        add_pattern_string(pattern.get(), FC_FAMILY, "Strong1", true);
        add_pattern_string(pattern.get(), FC_FAMILY, "Weak1", false);
        FcPatternAddInteger(pattern.get(), FC_SLANT, FC_SLANT_ITALIC);
        FcPatternAddInteger(pattern.get(), FC_WEIGHT, FC_WEIGHT_BOLD);

        SkFontMgr_fontconfig_priv::remove_weak(pattern.get(), FC_FAMILY);

        std::vector<std::string> families = get_pattern_strings(pattern.get(), FC_FAMILY);
        REPORTER_ASSERT(reporter, (families == std::vector<std::string>{"Strong1"}));

        int slant = -1;
        REPORTER_ASSERT(reporter,
                        FcPatternGetInteger(pattern.get(), FC_SLANT, 0, &slant) == FcResultMatch);
        REPORTER_ASSERT(reporter, slant == FC_SLANT_ITALIC);

        int weight = -1;
        REPORTER_ASSERT(reporter,
                        FcPatternGetInteger(pattern.get(), FC_WEIGHT, 0, &weight) == FcResultMatch);
        REPORTER_ASSERT(reporter, weight == FC_WEIGHT_BOLD);
    }
}

// Verify SkFontMgr_New_FontConfig and matchFamily skip patterns missing FC_FAMILY and terminate
DEF_TEST(FontMgrFontConfig_MissingFamily, reporter) {
    using UniqueFcConfig = std::unique_ptr<FcConfig, SkFunctionObject<FcConfigDestroy>>;
    UniqueFcConfig config(FcConfigCreate());
    REPORTER_ASSERT(reporter, config != nullptr);
    if (!config) {
        return;
    }
    for (const char* file : {"fonts/Roboto-Regular.ttf", "fonts/colr.ttf"}) {
        REPORTER_ASSERT(reporter,
                        FcConfigAppFontAddFile(config.get(),
                                               reinterpret_cast<const FcChar8*>(
                                                       GetResourcePath(file).c_str())) == FcTrue,
                        "Failed to add %s",
                        file);
    }
    REPORTER_ASSERT(reporter, FcConfigBuildFonts(config.get()) == FcTrue);

    FcFontSet* appFonts = FcConfigGetFonts(config.get(), FcSetApplication);
    REPORTER_ASSERT(reporter,
                    appFonts && appFonts->nfont == 2,
                    "Expected 2 app fonts, got %d",
                    appFonts ? appFonts->nfont : -1);
    if (!appFonts || appFonts->nfont != 2) {
        return;
    }

    int deletedCount = 0;
    for (int i = 0; i < appFonts->nfont; ++i) {
        FcChar8* family = nullptr;
        if (FcPatternGetString(appFonts->fonts[i], FC_FAMILY, 0, &family) == FcResultMatch &&
            family && std::string(reinterpret_cast<const char*>(family)) == "Roboto") {
            FcPatternDel(appFonts->fonts[i], FC_FAMILY);
            FcChar8* dummy = nullptr;
            FcResult res = FcPatternGetString(appFonts->fonts[i], FC_FAMILY, 0, &dummy);
            REPORTER_ASSERT(
                    reporter, res == FcResultNoMatch, "Expected FcResultNoMatch, got %d", res);
            ++deletedCount;
        }
    }
    REPORTER_ASSERT(reporter, deletedCount == 1, "Expected 1 deleted family, got %d", deletedCount);

    sk_sp<SkFontMgr> fontMgr(
            SkFontMgr_New_FontConfig(config.release(), SkFontScanner_Make_FreeType()));
    REPORTER_ASSERT(reporter, fontMgr != nullptr);
    if (!fontMgr) {
        return;
    }
    int familyCount = fontMgr->countFamilies();
    REPORTER_ASSERT(reporter, familyCount == 1, "Expected 1 family, got %d", familyCount);
    if (familyCount == 1) {
        SkString survivingFamily;
        fontMgr->getFamilyName(0, &survivingFamily);
        REPORTER_ASSERT(reporter,
                        survivingFamily.equals("Emoji COLR"),
                        "Expected Emoji COLR, got %s",
                        survivingFamily.c_str());
    }

    sk_sp<SkFontStyleSet> missingSet(fontMgr->matchFamily("Roboto"));
    REPORTER_ASSERT(reporter, missingSet != nullptr);
    int missingCount = missingSet->count();
    REPORTER_ASSERT(reporter, missingCount == 0, "Expected 0 styles, got %d", missingCount);

    sk_sp<SkFontStyleSet> survivingSet(fontMgr->matchFamily("Emoji COLR"));
    REPORTER_ASSERT(reporter, survivingSet != nullptr);
    int survivingCount = survivingSet->count();
    REPORTER_ASSERT(reporter, survivingCount == 1, "Expected 1 style, got %d", survivingCount);
}

// Verify matchFamilyStyleCharacter terminates when the matched pattern has no FC_CHARSET
DEF_TEST(FontMgrFontConfig_MissingCharSet, reporter) {
    // FcMatchFont runs in FcFontRenderPrepare (called by FcFontSetMatch), leaving the scanned
    // font's FC_CHARSET intact for coverageClass while stripping it from the matched pattern
    const char* content =
            "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
            "<!DOCTYPE fontconfig SYSTEM \"fonts.dtd\">"
            "<fontconfig>"
            "<match target=\"font\">"
            "<edit name=\"charset\" mode=\"delete\"/>"
            "</match>"
            "</fontconfig>";
    using UniqueFcConfig = std::unique_ptr<FcConfig, SkFunctionObject<FcConfigDestroy>>;
    UniqueFcConfig config(FcConfigCreate());
    REPORTER_ASSERT(reporter, config != nullptr);
    if (!config) {
        return;
    }
    REPORTER_ASSERT(
            reporter,
            FcConfigParseAndLoadFromMemory(
                    config.get(), reinterpret_cast<const FcChar8*>(content), FcTrue) == FcTrue);
    REPORTER_ASSERT(
            reporter,
            FcConfigAppFontAddFile(config.get(),
                                   reinterpret_cast<const FcChar8*>(
                                           GetResourcePath("fonts/Roboto-Regular.ttf").c_str())) ==
                    FcTrue);
    REPORTER_ASSERT(reporter, FcConfigBuildFonts(config.get()) == FcTrue);

    FcFontSet* appFonts = FcConfigGetFonts(config.get(), FcSetApplication);
    REPORTER_ASSERT(reporter,
                    appFonts && appFonts->nfont == 1,
                    "Expected 1 app font, got %d",
                    appFonts ? appFonts->nfont : -1);
    if (!appFonts || appFonts->nfont != 1) {
        return;
    }
    FcCharSet* cs = nullptr;
    FcResult csRes = FcPatternGetCharSet(appFonts->fonts[0], FC_CHARSET, 0, &cs);
    REPORTER_ASSERT(reporter,
                    csRes == FcResultMatch && cs && FcCharSetHasChar(cs, 'A'),
                    "Expected app font charset with 'A', res=%d",
                    csRes);

    sk_sp<SkFontMgr> fontMgr(
            SkFontMgr_New_FontConfig(config.release(), SkFontScanner_Make_FreeType()));
    REPORTER_ASSERT(reporter, fontMgr != nullptr);
    if (!fontMgr) {
        return;
    }
    int familyCount = fontMgr->countFamilies();
    REPORTER_ASSERT(reporter, familyCount == 1, "Expected 1 family, got %d", familyCount);
    sk_sp<SkTypeface> typeface(
            fontMgr->matchFamilyStyleCharacter("Roboto", SkFontStyle(), nullptr, 0, 'A'));
    REPORTER_ASSERT(reporter, typeface == nullptr);
}
