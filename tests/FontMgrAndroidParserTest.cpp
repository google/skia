/*
 * Copyright 2014 Google Inc.
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkBitmap.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkData.h"
#include "include/core/SkFont.h"
#include "include/core/SkFontArguments.h"
#include "include/core/SkFontMgr.h"
#include "include/core/SkFontParameters.h"
#include "include/core/SkFontScanner.h"
#include "include/core/SkFontStyle.h"
#include "include/core/SkFontTypes.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPoint.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkScalar.h"
#include "include/core/SkStream.h"
#include "include/core/SkString.h"
#include "include/core/SkTypeface.h"
#include "include/core/SkTypes.h"
#include "include/ports/SkFontMgr_android.h"
#include "include/private/SkDebug.h"
#include "include/private/SkFixed.h"
#include "include/private/SkTArray.h"
#include "include/private/SkTDArray.h"
#include "src/core/SkAdvancedTypefaceMetrics.h"
#include "src/core/SkFontDescriptor.h"
#include "src/core/SkOSFile.h"
#include "src/core/SkScalerContext.h"
#include "src/core/SkTHash.h"
#include "src/ports/SkFontMgr_android_parser.h"
#include "src/ports/SkTypeface_proxy.h"
#include "tests/Test.h"
#include "tools/Resources.h"
#include "tools/flags/CommandLineFlags.h"

#ifdef SK_TYPEFACE_FACTORY_FONTATIONS
#include "include/ports/SkFontScanner_Fontations.h"
#include "src/ports/SkTypeface_fontations_factory.h"
#endif
#ifdef SK_TYPEFACE_FACTORY_FREETYPE
#include "include/ports/SkFontScanner_FreeType.h"
#include "src/ports/SkTypeface_FreeType.h"
#endif

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#ifdef SK_TYPEFACE_FACTORY_FONTATIONS
static_assert(SkTypeface_proxy::UnicodeCoverage::kFontationsFactoryId ==
              SkTypefaces::Fontations::FactoryId);
#endif
#ifdef SK_TYPEFACE_FACTORY_FREETYPE
static_assert(SkTypeface_proxy::UnicodeCoverage::kFreeTypeFactoryId ==
              SkTypeface_FreeType::FactoryId);
#endif

DECLARE_bool(verboseFontMgr)

int CountFallbacks(SkSpan<std::unique_ptr<FontFamily>> fontFamilies) {
    int countOfFallbackFonts = 0;
    for (auto&& family : fontFamilies) {
        if (family->fIsFallbackFont) {
            countOfFallbackFonts++;
        }
    }
    return countOfFallbackFonts;
}

//https://tools.ietf.org/html/rfc5234#appendix-B.1
static bool isALPHA(int c) {
    return ('a' <= c && c <= 'z') || ('A' <= c && c <= 'Z');
}

//https://tools.ietf.org/html/rfc5234#appendix-B.1
static bool isDIGIT(int c) {
    return ('0' <= c && c <= '9');
}

static void ValidateLoadedFonts(SkSpan<std::unique_ptr<FontFamily>> fontFamilies,
                                const char* firstExpectedFile,
                                skiatest::Reporter* reporter) {
    REPORTER_ASSERT(reporter, fontFamilies[0]->fNames.size() == 5);
    REPORTER_ASSERT(reporter, !strcmp(fontFamilies[0]->fNames[0].c_str(), "sans-serif"));
    REPORTER_ASSERT(reporter,
                    !strcmp(fontFamilies[0]->fFonts[0].fFileName.c_str(), firstExpectedFile));
    REPORTER_ASSERT(reporter, !fontFamilies[0]->fIsFallbackFont);

    // Check that the languages are all sane.
    for (auto&& fontFamily : fontFamilies) {
        for (auto&& lang : fontFamily->fLanguages) {
            const SkString& langString = lang.getTag();
            for (size_t i = 0; i < langString.size(); ++i) {
                int c = langString[i];
                REPORTER_ASSERT(reporter, isALPHA(c) || isDIGIT(c) || '-' == c);
            }
        }
    }

    // All file names in the test configuration files start with a capital letter.
    // This is not a general requirement, but it is true of all the test configuration data.
    // Verifying ensures the filenames have been read sanely and have not been 'sliced'.
    for (auto&& family : fontFamilies) {
        for (auto&& file : family->fFonts) {
            REPORTER_ASSERT(reporter, !file.fFileName.isEmpty() &&
                                      file.fFileName[0] >= 'A' &&
                                      file.fFileName[0] <= 'Z');
        }
    }
}

static void DumpFiles(const FontFamily& fontFamily) {
    for (auto&& ffi : fontFamily.fFonts) {
        SkDebugf("  file (%d) %s#%d", ffi.fWeight, ffi.fFileName.c_str(), ffi.fIndex);
        for (const auto& coordinate : ffi.fVariationDesignPosition) {
            SkDebugf(" @'%c%c%c%c'=%f",
                     (char)((coordinate.axis >> 24) & 0xFF),
                     (char)((coordinate.axis >> 16) & 0xFF),
                     (char)((coordinate.axis >> 8) & 0xFF),
                     (char)((coordinate.axis) & 0xFF),
                     coordinate.value);
        }
        SkDebugf("\n");
    }
}

static void DumpLoadedFonts(SkSpan<std::unique_ptr<FontFamily>> fontFamilies, const char* label) {
    if (!FLAGS_verboseFontMgr) {
        return;
    }

    SkDebugf("\n--- Dumping %s\n", label);
    size_t i = 0;
    for (auto&& family : fontFamilies) {
        SkDebugf("Family %zu:\n", i);
        switch(family->fVariant) {
            case kElegant_FontVariant: SkDebugf("  elegant\n"); break;
            case kCompact_FontVariant: SkDebugf("  compact\n"); break;
            default: break;
        }
        SkDebugf("  basePath %s\n", family->fBasePath.c_str());
        if (!family->fLanguages.empty()) {
            SkDebugf("  language");
            for (const auto& lang : family->fLanguages) {
                SkDebugf(" %s", lang.getTag().c_str());
            }
            SkDebugf("\n");
        }
        for (int j = 0; j < family->fNames.size(); ++j) {
            SkDebugf("  name %s\n", family->fNames[j].c_str());
        }
        DumpFiles(*family);
        for (const auto& [unused, fallbackFamily] : family->fallbackFamilies) {
            SkDebugf("  Fallback for: %s\n", fallbackFamily->fFallbackFor.c_str());
            DumpFiles(*fallbackFamily);
        }
        ++i;
    }
    SkDebugf("\n\n");
}

template <int N, typename T> static double test_parse_fixed_r(skiatest::Reporter* reporter,
                                                              double low, double high, double inc)
{
    double SK_FixedMax_double = nextafter(1 << (sizeof(T) * CHAR_BIT - N - 1), 0.0);
    double SK_FixedEpsilon_double = (1.0 / (1 << N));
    double maxError = 0;
    char buffer[64];
    for (double f = low; f < high; f += inc) {
        SkString s;
        // 'sprintf' formatting as expected depends on the current locale being "C".
        // We currently expect tests and tools to run in the "C" locale.
        snprintf(buffer, std::size(buffer), "%.20f", f);
        T fix;
        bool b = parse_fixed<N>(buffer, &fix);
        if (b) {
            double f2 = fix * SK_FixedEpsilon_double;
            double error = fabs(f - f2);
            REPORTER_ASSERT(reporter,  error <= SK_FixedEpsilon_double);
            maxError = std::max(maxError, error);
        } else {
            REPORTER_ASSERT(reporter, f < -SK_FixedMax_double || SK_FixedMax_double < f);
        }
    }

    //SkDebugf("maxError: %.20f\n", maxError);
    return maxError;
}

static void test_parse_fixed(skiatest::Reporter* reporter) {
    test_parse_fixed_r<27, int32_t>(reporter, -8.1, -7.9, 0.000001);
    test_parse_fixed_r<27, int32_t>(reporter, -0.1, 0.1, 0.000001);
    test_parse_fixed_r<27, int32_t>(reporter, 7.9, 8.1, 0.000001);
    test_parse_fixed_r<16, int32_t>(reporter, -0.125, 0.125, 1.0 / (1 << 19));
    test_parse_fixed_r<16, int32_t>(reporter, -32768.125, -32766.875, 1.0 / (1 << 17));
    test_parse_fixed_r<16, int32_t>(reporter, 32766.875, 32768.125, 1.0 / (1 << 17));
    test_parse_fixed_r<16, int32_t>(reporter, -1.1, 1.1, 0.0001);

    SkFixed fix;
    REPORTER_ASSERT(reporter, !parse_fixed<27>("-17.1", &fix));
    REPORTER_ASSERT(reporter, !parse_fixed<16>("32768", &fix));
    REPORTER_ASSERT(reporter, !parse_fixed<16>("", &fix));
    REPORTER_ASSERT(reporter, !parse_fixed<16>(".", &fix));
    REPORTER_ASSERT(reporter, !parse_fixed<16>("123.", &fix));
    REPORTER_ASSERT(reporter, !parse_fixed<16>("a", &fix));
    REPORTER_ASSERT(reporter, !parse_fixed<16>(".123a", &fix));
}

#ifdef SK_TYPEFACE_FACTORY_FONTATIONS
#define DEF_TEST_FONTATIONS(name, reporter) \
    DEF_TEST(name##Fontations, reporter) { name(reporter, SkFontScanner_Make_Fontations()); }
#else
#define DEF_TEST_FONTATIONS(name, reporter)
#endif

#define DEF_TEST_SCANNERS(name, reporter) \
    static void name(skiatest::Reporter*, std::unique_ptr<SkFontScanner>);                     \
    DEF_TEST(name, reporter) { name(reporter, SkFontScanner_Make_FreeType()); }                \
    DEF_TEST_FONTATIONS(name, reporter)                                                        \
    void name(skiatest::Reporter* reporter, std::unique_ptr<SkFontScanner> fs)

DEF_TEST_SCANNERS(FontMgrAndroidParser, reporter) {
    test_parse_fixed(reporter);

    bool resourcesMissing = false;

    std::vector<std::unique_ptr<FontFamily>> preV17FontFamilies;
    SkFontMgr_Android_Parser::GetCustomFontFamilies(preV17FontFamilies,
        SkString("/custom/font/path/"),
        GetResourcePath("android_fonts/pre_v17/system_fonts.xml").c_str(),
        GetResourcePath("android_fonts/pre_v17/fallback_fonts.xml").c_str());

    if (preV17FontFamilies.size() > 0) {
        REPORTER_ASSERT(reporter, preV17FontFamilies.size() == 14);
        REPORTER_ASSERT(reporter, CountFallbacks(preV17FontFamilies) == 10);

        DumpLoadedFonts(preV17FontFamilies, "pre version 17");
        ValidateLoadedFonts(preV17FontFamilies, "Roboto-Regular.ttf", reporter);
    } else {
        resourcesMissing = true;
    }


    std::vector<std::unique_ptr<FontFamily>> v17FontFamilies;
    SkFontMgr_Android_Parser::GetCustomFontFamilies(v17FontFamilies,
        SkString("/custom/font/path/"),
        GetResourcePath("android_fonts/v17/system_fonts.xml").c_str(),
        GetResourcePath("android_fonts/v17/fallback_fonts.xml").c_str(),
        GetResourcePath("android_fonts/v17").c_str());

    if (v17FontFamilies.size() > 0) {
        REPORTER_ASSERT(reporter, v17FontFamilies.size() == 56);
        REPORTER_ASSERT(reporter, CountFallbacks(v17FontFamilies) == 46);

        DumpLoadedFonts(v17FontFamilies, "version 17");
        ValidateLoadedFonts(v17FontFamilies, "Roboto-Regular.ttf", reporter);
    } else {
        resourcesMissing = true;
    }

    std::vector<std::unique_ptr<FontFamily>> v22FontFamilies;
    SkFontMgr_Android_Parser::GetCustomFontFamilies(v22FontFamilies,
        SkString("/custom/font/path/"),
        GetResourcePath("android_fonts/v22/fonts.xml").c_str(),
        nullptr);

    if (v22FontFamilies.size() > 0) {
        REPORTER_ASSERT(reporter, v22FontFamilies.size() == 54);
        REPORTER_ASSERT(reporter, CountFallbacks(v22FontFamilies) == 42);

        DumpLoadedFonts(v22FontFamilies, "version 22");
        ValidateLoadedFonts(v22FontFamilies, "Roboto-Thin.ttf", reporter);
    } else {
        resourcesMissing = true;
    }

    if (resourcesMissing) {
        SkDebugf("---- Resource files missing for FontConfigParser test\n");
    }
}

DEF_TEST_SCANNERS(FontMgrAndroidParserFamilyList, reporter) {
    bool resourcesMissing = false;
    std::vector<std::unique_ptr<FontFamily>> families;
    SkFontMgr_Android_Parser::GetCustomFontFamilies(
            families,
            SkString("/custom/font/path/"),
            GetResourcePath("android_fonts/family_list/fonts_family_list.xml").c_str(),
            nullptr);

    if (families.size() > 0) {
        REPORTER_ASSERT(reporter, families.size() == 2);

        REPORTER_ASSERT(reporter, families[0]->fNames.size() == 1);
        REPORTER_ASSERT(reporter, families[0]->fNames[0].equals("list-family"));
        REPORTER_ASSERT(reporter, families[0]->fFonts.size() == 1);
        REPORTER_ASSERT(reporter, families[0]->fFonts[0].fFileName.equals("ListFont.ttf"));
        REPORTER_ASSERT(reporter, !families[0]->fIsFallbackFont);

        REPORTER_ASSERT(reporter, families[1]->fNames.size() == 1);
        REPORTER_ASSERT(reporter, families[1]->fNames[0].equals("list-family"));
        REPORTER_ASSERT(reporter, families[1]->fFonts.size() == 1);
        REPORTER_ASSERT(reporter, families[1]->fFonts[0].fFileName.equals("ListFontFallback.ttf"));
        REPORTER_ASSERT(reporter, !families[1]->fIsFallbackFont);
    } else {
        resourcesMissing = true;
    }

    if (resourcesMissing) {
        SkDebugf("---- Resource files missing for FontConfigParser family-list test\n");
    }
}

DEF_TEST_SCANNERS(FontMgrAndroidParserFontsModification, reporter) {
    bool resourcesMissing = false;
    std::vector<std::unique_ptr<FontFamily>> families;
    SkFontMgr_Android_Parser::GetCustomFontFamilies(
            families,
            SkString("/custom/font/path/"),
            GetResourcePath("android_fonts/mod/fonts_modification.xml").c_str(),
            nullptr);

    if (families.size() > 0) {
        REPORTER_ASSERT(reporter, families.size() == 1);
        REPORTER_ASSERT(reporter, families[0]->fNames.size() == 1);
        REPORTER_ASSERT(reporter, families[0]->fNames[0].equals("mod-family"));
        REPORTER_ASSERT(reporter, families[0]->fFonts[0].fFileName.equals("ModFont.ttf"));
    } else {
        resourcesMissing = true;
    }

    if (resourcesMissing) {
        SkDebugf("---- Resource files missing for FontConfigParser fonts-modification test\n");
    }
}

DEF_TEST_SCANNERS(FontMgrAndroidParserAliasBugfix, reporter) {
    bool resourcesMissing = false;
    std::vector<std::unique_ptr<FontFamily>> families;
    SkFontMgr_Android_Parser::GetCustomFontFamilies(
            families,
            SkString("/custom/font/path/"),
            GetResourcePath("android_fonts/alias/fonts_alias_caps.xml").c_str(),
            nullptr);

    if (families.size() > 0) {
        REPORTER_ASSERT(reporter, families.size() == 1);
        REPORTER_ASSERT(reporter, families[0]->fNames.size() == 2);
        REPORTER_ASSERT(reporter, families[0]->fNames[0].equals("sans-serif-black"));
        REPORTER_ASSERT(reporter, families[0]->fNames[1].equals("test-alias"));
    } else {
        resourcesMissing = true;
    }

    if (resourcesMissing) {
        SkDebugf("---- Resource files missing for FontConfigParser alias bugfix test\n");
    }
}

// b/591046645: AOSP fonts.xml separates 'lang' tags with ',' (e.g. "zh-Hant,zh-Bopo"); each tag
// must be matchable on its own, with surrounding whitespace dropped
DEF_TEST_SCANNERS(FontMgrAndroidParserCommaSeparatedLanguages, reporter) {
    std::vector<std::unique_ptr<FontFamily>> families;
    SkFontMgr_Android_Parser::GetCustomFontFamilies(
            families,
            SkString("/custom/font/path/"),
            GetResourcePath("android_fonts/lang/fonts_lang_list.xml").c_str(),
            nullptr);
    if (families.empty()) {
        SkDebugf("---- Resource files missing for FontConfigParser lang list test\n");
        return;
    }

    const std::vector<std::vector<const char*>> expected = {
        {"zh-Hant", "zh-Bopo"},
        {"zh-Hant-HK", "zh-Hant-MO", "yue-Hant"},
    };
    REPORTER_ASSERT(reporter, families.size() == expected.size(), "families %zu",
                    families.size());
    for (size_t i = 0; i < std::min(families.size(), expected.size()); ++i) {
        const auto& langs = families[i]->fLanguages;
        REPORTER_ASSERT(reporter, (size_t)langs.size() == expected[i].size(),
                        "family %zu has %d langs, first \"%s\"", i, langs.size(),
                        langs.empty() ? "" : langs[0].getTag().c_str());
        for (size_t j = 0; j < std::min((size_t)langs.size(), expected[i].size()); ++j) {
            REPORTER_ASSERT(reporter, langs[j].getTag().equals(expected[i][j]),
                            "family %zu lang %zu: \"%s\" expected \"%s\"", i, j,
                            langs[j].getTag().c_str(), expected[i][j]);
        }
    }
}

// b/591046645: subtags compare case-insensitively wherever they sit in the tag; a font tagged
// "zh-Hant-HK" is a prefix match for a "zh-Hant" request but never an exact one
DEF_TEST(FontMgrAndroidNDKLanguageMatch, reporter) {
    struct Case {
        const char* font;
        const char* request;
        bool exact;
        bool prefix;
    };
    constexpr std::array<Case, 8> kCases = {{
        {"zh-Hant",    "zh-Hant",    true,  true},
        {"zh-Hant",    "zh-hant",    true,  true},
        {"zh-Hant-HK", "zh-Hant",    false, true},
        {"zh-Hant-HK", "zh-Hant-hk", true,  true},
        {"zh-Hant",    "zh",         false, true},
        {"zh",         "zh-Hant",    false, false},
        {"zh-Hant",    "zh-Hant-TW", false, false},
        {"zh-Hans",    "zh-Hant",    false, false},
    }};
    for (const Case& c : kCases) {
        SkALanguage font(c.font);
        SkALanguage request(c.request);
        bool exact = font.matches(request, SkALanguage::Match::kExact);
        bool prefix = font.matches(request, SkALanguage::Match::kPrefix);
        REPORTER_ASSERT(reporter, exact == c.exact && prefix == c.prefix,
                        "font \"%s\" request \"%s\": exact %d prefix %d, expected %d %d; "
                        "script \"%s\" vs \"%s\", region \"%s\" vs \"%s\"",
                        c.font, c.request, exact, prefix, c.exact, c.prefix,
                        font.getScript().c_str(), request.getScript().c_str(),
                        font.getRegion().c_str(), request.getRegion().c_str());
    }
}

// b/591046645: a fallback whose tag equals the request (any case) beats an earlier, more specific
// "zh-Hant-HK" fallback, also among fallbackFor="serif" faces; HK and "yue-Hant" get the HK face.
// "und" means no locale, so it takes the first fallback with the glyph, not an "und-*" one
DEF_TEST_SCANNERS(FontMgrAndroidSystemFallbackLanguageOrder, reporter) {
    constexpr char fontsXmlFilename[] = "android_fonts/lang/fonts_lang_order.xml";
    SkString basePath = GetResourcePath("fonts/");
    SkString fontsXml = GetResourcePath(fontsXmlFilename);
    if (!sk_exists(fontsXml.c_str())) {
        ERRORF(reporter, "file missing: %s\n", fontsXmlFilename);
        return;
    }

    SkFontMgr_Android_CustomFonts custom;
    custom.fSystemFontUse = SkFontMgr_Android_CustomFonts::kOnlyCustom;
    custom.fBasePath = basePath.c_str();
    custom.fFontsXml = fontsXml.c_str();
    custom.fFallbackFontsXml = nullptr;
    custom.fIsolated = false;
    sk_sp<SkFontMgr> fontMgr(SkFontMgr_New_Android(&custom, std::move(fs)));

    // The "zh-Hant-HK,yue-Hant" and "und-Arab" faces are bold, the "ja" and "zh-Hant" faces are
    // regular; all have '!'
    struct Case {
        const char* family;
        const char* request;
        int weight;
    };
    constexpr std::array<Case, 8> kCases = {{
        {nullptr, "zh-Hant",    SkFontStyle::kNormal_Weight},
        {nullptr, "zh-hant",    SkFontStyle::kNormal_Weight},
        {nullptr, "zh-Hant-HK", SkFontStyle::kBold_Weight},
        {nullptr, "zh-hant-hk", SkFontStyle::kBold_Weight},
        {nullptr, "yue-Hant",   SkFontStyle::kBold_Weight},
        {"serif", "zh-Hant",    SkFontStyle::kNormal_Weight},
        {"serif", "zh-Hant-HK", SkFontStyle::kBold_Weight},
        {nullptr, "und",        SkFontStyle::kNormal_Weight},
    }};
    for (const Case& c : kCases) {
        const char* bcp47[] = {c.request};
        sk_sp<SkTypeface> typeface(
                fontMgr->matchFamilyStyleCharacter(c.family, SkFontStyle(), bcp47, 1, '!'));
        int weight = typeface ? typeface->fontStyle().weight() : -1;
        REPORTER_ASSERT(reporter, weight == c.weight,
                        "family %s request \"%s\": weight %d, expected %d",
                        c.family ? c.family : "null", c.request, weight, c.weight);
    }
}

DEF_TEST_SCANNERS(FontMgrAndroidLegacyMakeTypeface, reporter) {
    constexpr char fontsXmlFilename[] = "fonts/fonts.xml";
    SkString basePath = GetResourcePath("fonts/");
    SkString fontsXml = GetResourcePath(fontsXmlFilename);

    if (!sk_exists(fontsXml.c_str())) {
        ERRORF(reporter, "file missing: %s\n", fontsXmlFilename);
        return;
    }

    SkFontMgr_Android_CustomFonts custom;
    custom.fSystemFontUse = SkFontMgr_Android_CustomFonts::kOnlyCustom;
    custom.fBasePath = basePath.c_str();
    custom.fFontsXml = fontsXml.c_str();
    custom.fFallbackFontsXml = nullptr;
    custom.fIsolated = false;

    sk_sp<SkFontMgr> fm(SkFontMgr_New_Android(&custom, std::move(fs)));
    sk_sp<SkTypeface> t(fm->legacyMakeTypeface("non-existent-font", SkFontStyle()));
    REPORTER_ASSERT(reporter, nullptr == t);
}

static int bitmap_compare(const SkBitmap& ref, const SkBitmap& test) {
    int count = 0;
    for (int y = 0; y < test.height(); ++y) {
        for (int x = 0; x < test.width(); ++x) {
            SkColor testColor = test.getColor(x, y);
            SkColor refColor = ref.getColor(x, y);
            if (refColor != testColor) {
                ++count;
            }
        }
    }
    return count;
}

DEF_TEST_SCANNERS(FontMgrAndroidSystemVariableTypeface, reporter) {
    constexpr char fontsXmlFilename[] = "fonts/fonts.xml";
    SkString basePath = GetResourcePath("fonts/");
    SkString fontsXml = GetResourcePath(fontsXmlFilename);

    if (!sk_exists(fontsXml.c_str())) {
        ERRORF(reporter, "file missing: %s\n", fontsXmlFilename);
        return;
    }

    SkFontMgr_Android_CustomFonts custom;
    custom.fSystemFontUse = SkFontMgr_Android_CustomFonts::kOnlyCustom;
    custom.fBasePath = basePath.c_str();
    custom.fFontsXml = fontsXml.c_str();
    custom.fFallbackFontsXml = nullptr;
    custom.fIsolated = false;

    sk_sp<SkFontMgr> fontMgr(SkFontMgr_New_Android(&custom, std::move(fs)));
    // "sans-serif" in "fonts/fonts.xml" is "fonts/Distortable.ttf"
    sk_sp<SkTypeface> typeface(fontMgr->legacyMakeTypeface("sans-serif", SkFontStyle()));

    SkString expectedResourceName(basePath);
    expectedResourceName.append("Distortable.ttf");
    SkString resourceName;
    REPORTER_ASSERT(reporter, typeface->getResourceName(&resourceName) == 1);
    REPORTER_ASSERT(reporter, resourceName == expectedResourceName,
                    "Expected %s, got %s", expectedResourceName.c_str(), resourceName.c_str());
    REPORTER_ASSERT(reporter, typeface->getResourceName(nullptr) == 1);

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
    paint.setAntiAlias(true);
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


        sk_sp<SkTypeface> clonedTypeface(
            typeface->makeClone(SkFontArguments().setVariationDesignPosition(position)));
        SkString clonedResourceName;
        REPORTER_ASSERT(reporter, clonedTypeface->getResourceName(&clonedResourceName) == 1);
        REPORTER_ASSERT(reporter, clonedResourceName == expectedResourceName,
                        "Expected %s, got %s",
                        expectedResourceName.c_str(), clonedResourceName.c_str());
        SkFont fontClone(std::move(clonedTypeface), kTextSize);
        fontClone.setEdging(SkFont::Edging::kSubpixelAntiAlias);

        constexpr char text[] = "abc";

        canvasStream.drawColor(SK_ColorWHITE);
        canvasStream.drawString(text, point.fX, point.fY, fontStream, paint);

        canvasClone.drawColor(SK_ColorWHITE);
        canvasClone.drawString(text, point.fX, point.fY, fontClone, paint);

        auto count = bitmap_compare(bitmapStream, bitmapClone);
        REPORTER_ASSERT(reporter, count == 0);
    }
}

DEF_TEST_SCANNERS(FontMgrAndroidSystemFallbackFor, reporter) {
    constexpr char fontsXmlFilename[] = "fonts/fonts.xml";
    SkString basePath = GetResourcePath("fonts/");
    SkString fontsXml = GetResourcePath(fontsXmlFilename);

    if (!sk_exists(fontsXml.c_str())) {
        ERRORF(reporter, "file missing: %s\n", fontsXmlFilename);
        return;
    }

    SkFontMgr_Android_CustomFonts custom;
    custom.fSystemFontUse = SkFontMgr_Android_CustomFonts::kOnlyCustom;
    custom.fBasePath = basePath.c_str();
    custom.fFontsXml = fontsXml.c_str();
    custom.fFallbackFontsXml = nullptr;
    custom.fIsolated = false;

    sk_sp<SkFontMgr> fontMgr(SkFontMgr_New_Android(&custom, std::move(fs)));
    // "sans-serif" in "fonts/fonts.xml" is "fonts/Distortable.ttf", which doesn't have a '!'
    // but "TestTTC" has a bold font which does have '!' and is marked as fallback for "sans-serif"
    // and should take precedence over the same font marked as normal weight next to it.
    sk_sp<SkTypeface> typeface(fontMgr->matchFamilyStyleCharacter(
        "sans-serif", SkFontStyle(), nullptr, 0, '!'));

    REPORTER_ASSERT(reporter, typeface->fontStyle() == SkFontStyle::Bold());
}

namespace {

class CountingScanner final : public SkFontScanner {
public:
    CountingScanner(std::unique_ptr<SkFontScanner> inner,
                    int* makeCount,
                    std::vector<const void*>* memoryBases = nullptr)
            : fInner(std::move(inner))
            , fMakeCount(makeCount)
            , fMemoryBases(memoryBases) {}

    bool scanFile(SkStreamAsset* stream, int* numFaces) const override {
        return fInner->scanFile(stream, numFaces);
    }
    bool scanFace(SkStreamAsset* stream, int faceIndex, int* numInstances) const override {
        return fInner->scanFace(stream, faceIndex, numInstances);
    }
    bool scanInstance(SkStreamAsset* stream,
                      int faceIndex,
                      int instanceIndex,
                      SkString* name,
                      SkFontStyle* style,
                      bool* isFixedPitch,
                      AxisDefinitions* axes,
                      VariationPosition* position) const override {
        return fInner->scanInstance(
                stream, faceIndex, instanceIndex, name, style, isFixedPitch, axes, position);
    }
    sk_sp<SkTypeface> MakeFromStream(std::unique_ptr<SkStreamAsset> stream,
                                     const SkFontArguments& args) const override {
        ++(*fMakeCount);
        if (fMemoryBases) {
            fMemoryBases->push_back(stream ? stream->getMemoryBase() : nullptr);
        }
        return fInner->MakeFromStream(std::move(stream), args);
    }
    SkFourByteTag getFactoryId() const override { return fInner->getFactoryId(); }

private:
    std::unique_ptr<SkFontScanner> fInner;
    int* fMakeCount;
    std::vector<const void*>* fMemoryBases;
};

class FailingLazyProxy final : public SkTypeface_proxy {
public:
    explicit FailingLazyProxy(std::shared_ptr<const SkFontScanner> scanner)
            : SkTypeface_proxy(
                      LazyDescriptor{
                              sk_make_sp<SharedLazyStream>(
                                      SkString("/nonexistent/missing_font.ttf")),
                              0,
                              {},
                              std::move(scanner)},
                      SkFontStyle(),
                      false) {}
};

static sk_sp<SkFontMgr> create_counting_font_mgr(
        skiatest::Reporter* reporter,
        std::unique_ptr<SkFontScanner> scanner,
        bool isolated,
        int* makeCount,
        std::vector<const void*>* memoryBases = nullptr) {
    constexpr char fontsXmlFilename[] = "fonts/fonts.xml";
    SkString basePath = GetResourcePath("fonts/");
    SkString fontsXml = GetResourcePath(fontsXmlFilename);

    if (!sk_exists(fontsXml.c_str())) {
        ERRORF(reporter, "file missing: %s\n", fontsXmlFilename);
        return nullptr;
    }

    SkFontMgr_Android_CustomFonts custom;
    custom.fSystemFontUse = SkFontMgr_Android_CustomFonts::kOnlyCustom;
    custom.fBasePath = basePath.c_str();
    custom.fFontsXml = fontsXml.c_str();
    custom.fFallbackFontsXml = nullptr;
    custom.fIsolated = isolated;

    return SkFontMgr_New_Android(
            &custom,
            std::make_unique<CountingScanner>(std::move(scanner), makeCount, memoryBases));
}

}  // namespace

DEF_TEST_SCANNERS(FontMgrAndroidLazyCacheFontFiles, reporter) {
    int lazyMakeCount = 0;
    sk_sp<SkFontMgr> lazyMgr =
            create_counting_font_mgr(reporter, std::move(fs), false, &lazyMakeCount);
    if (!lazyMgr) {
        return;
    }
    const int startupCount = lazyMakeCount;
    REPORTER_ASSERT(reporter, startupCount > 0);

    sk_sp<SkTypeface> hangingS(lazyMgr->legacyMakeTypeface("HangingS", SkFontStyle()));
    sk_sp<SkTypeface> spider(lazyMgr->legacyMakeTypeface("Spider", SkFontStyle()));
    REPORTER_ASSERT(reporter, hangingS != nullptr);
    REPORTER_ASSERT(reporter, spider != nullptr);
    // Matching metadata alone must not realize the underlying typeface.
    SkString hangingSResource;
    REPORTER_ASSERT(reporter, hangingS->getResourceName(&hangingSResource) == 1);
    REPORTER_ASSERT(reporter, !hangingSResource.isEmpty());
    REPORTER_ASSERT(reporter, lazyMakeCount == startupCount);

    // Uncovered fallback sweeps must not latch unrealized faces and must cache
    // coverage across sibling proxies (Bold hits Distortable.ttf#0 via findCoverage).
    REPORTER_ASSERT(reporter,
                    lazyMgr->matchFamilyStyleCharacter(
                            "serif", SkFontStyle(), nullptr, 0, 0xE000) == nullptr);
    REPORTER_ASSERT(reporter, lazyMakeCount > startupCount);
    const int afterMissCount = lazyMakeCount;
    REPORTER_ASSERT(reporter,
                    lazyMgr->matchFamilyStyleCharacter(
                            "serif", SkFontStyle::Bold(), nullptr, 0, 0xE001) == nullptr);
    REPORTER_ASSERT(reporter, lazyMakeCount == afterMissCount);

    // First glyph query realizes only the queried typeface, then SkOnce caches it.
    REPORTER_ASSERT(reporter, hangingS->countGlyphs() > 0);
    REPORTER_ASSERT(reporter, lazyMakeCount == afterMissCount + 1);
    REPORTER_ASSERT(reporter, hangingS->countGlyphs() > 0);
    REPORTER_ASSERT(reporter, lazyMakeCount == afterMissCount + 1);

    SkFont font(hangingS, 20.0f);
    REPORTER_ASSERT(reporter, font.measureText("A", 1, SkTextEncoding::kUTF8) > 0);
    REPORTER_ASSERT(reporter, lazyMakeCount == afterMissCount + 1);

    // Lazy typeface must remain valid after its owning SkFontMgr is released,
    // including copyTableData() on an unrealized proxy.
    lazyMgr.reset();
    sk_sp<SkData> headTable = spider->copyTableData(SkSetFourByteTag('h', 'e', 'a', 'd'));
    REPORTER_ASSERT(reporter, headTable && headTable->size() > 0);
    REPORTER_ASSERT(reporter, lazyMakeCount == afterMissCount + 2);
    REPORTER_ASSERT(reporter, spider->countGlyphs() > 0);
    REPORTER_ASSERT(reporter, lazyMakeCount == afterMissCount + 2);
}

DEF_TEST_SCANNERS(FontMgrAndroidEagerIsolatedCacheFontFiles, reporter) {
    int eagerMakeCount = 0;
    sk_sp<SkFontMgr> eagerMgr =
            create_counting_font_mgr(reporter, std::move(fs), true, &eagerMakeCount);
    if (!eagerMgr) {
        return;
    }
    const int startupCount = eagerMakeCount;
    REPORTER_ASSERT(reporter, startupCount > 0);

    sk_sp<SkTypeface> hangingS(eagerMgr->legacyMakeTypeface("HangingS", SkFontStyle()));
    REPORTER_ASSERT(reporter, hangingS != nullptr);
    REPORTER_ASSERT(reporter, hangingS->countGlyphs() > 0);
    REPORTER_ASSERT(reporter, eagerMakeCount == startupCount);
}

DEF_TEST_SCANNERS(FontMgrAndroidLazySharedStreamTTC, reporter) {
    int lazyMakeCount = 0;
    std::vector<const void*> makeBases;
    sk_sp<SkFontMgr> lazyMgr =
            create_counting_font_mgr(reporter, std::move(fs), false, &lazyMakeCount, &makeBases);
    if (!lazyMgr) {
        return;
    }
    const size_t startupCalls = makeBases.size();
    REPORTER_ASSERT(reporter, startupCalls > 0);

    // Collect both faces backed by fonts/test.ttc across the unnamed fallback style sets.
    std::vector<sk_sp<SkTypeface>> ttcFaces;
    for (unsigned i = 0; i < 32u; ++i) {
        SkString fallbackName;
        fallbackName.printf("%.2x##fallback", i);
        sk_sp<SkFontStyleSet> candidate = lazyMgr->matchFamily(fallbackName.c_str());
        if (!candidate) {
            continue;
        }
        for (int j = 0; j < candidate->count(); ++j) {
            if (sk_sp<SkTypeface> face = candidate->createTypeface(j)) {
                ttcFaces.push_back(std::move(face));
            }
        }
    }
    REPORTER_ASSERT(reporter, ttcFaces.size() == 2);
    if (ttcFaces.size() != 2) {
        return;
    }

    sk_sp<SkTypeface> face0 = ttcFaces[0];
    sk_sp<SkTypeface> face1 = ttcFaces[1];
    REPORTER_ASSERT(reporter, makeBases.size() == startupCalls);

    REPORTER_ASSERT(reporter, face0->countGlyphs() > 0);
    REPORTER_ASSERT(reporter, makeBases.size() == startupCalls + 1);
    REPORTER_ASSERT(reporter, face1->countGlyphs() > 0);
    REPORTER_ASSERT(reporter, makeBases.size() == startupCalls + 2);

    // Sibling collection faces must duplicate and share the same mmap-backed stream.
    REPORTER_ASSERT(reporter, makeBases[startupCalls] != nullptr);
    REPORTER_ASSERT(reporter, makeBases[startupCalls + 1] != nullptr);
    REPORTER_ASSERT(reporter, makeBases[startupCalls] == makeBases[startupCalls + 1]);
    int ttcIdx0 = -1;
    int ttcIdx1 = -1;
    std::unique_ptr<SkStreamAsset> s0 = face0->openStream(&ttcIdx0);
    std::unique_ptr<SkStreamAsset> s1 = face1->openStream(&ttcIdx1);
    REPORTER_ASSERT(reporter, s0 && s1);
    REPORTER_ASSERT(reporter, ttcIdx0 == 0 && ttcIdx1 == 1);
    if (s0 && s1) {
        REPORTER_ASSERT(reporter, s0->getMemoryBase() != nullptr);
        REPORTER_ASSERT(reporter, s1->getMemoryBase() != nullptr);
        REPORTER_ASSERT(reporter, s0->getMemoryBase() == s1->getMemoryBase());
    }
}

DEF_TEST_SCANNERS(FontMgrAndroidLazyCoveredFallback, reporter) {
    int lazyMakeCount = 0;
    sk_sp<SkFontMgr> lazyMgr =
            create_counting_font_mgr(reporter, std::move(fs), false, &lazyMakeCount);
    if (!lazyMgr) {
        return;
    }
    const int startupCount = lazyMakeCount;
    REPORTER_ASSERT(reporter, startupCount > 0);

    sk_sp<SkTypeface> em(lazyMgr->legacyMakeTypeface("Em", SkFontStyle()));
    sk_sp<SkTypeface> hangingS(lazyMgr->legacyMakeTypeface("HangingS", SkFontStyle()));
    sk_sp<SkTypeface> spider(lazyMgr->legacyMakeTypeface("Spider", SkFontStyle()));
    sk_sp<SkTypeface> funkster(lazyMgr->legacyMakeTypeface("Funkster", SkFontStyle()));
    REPORTER_ASSERT(reporter, em && hangingS && spider && funkster);
    REPORTER_ASSERT(reporter, lazyMakeCount == startupCount);

    // Matching a late fallback glyph latches only the matched face; earlier missed
    // faces stay unlatched (with coverage cached) and unvisited faces stay lazy.
    sk_sp<SkTypeface> matchedSpider(
            lazyMgr->matchFamilyStyleCharacter("serif", SkFontStyle(), nullptr, 0, 0xF021));
    REPORTER_ASSERT(reporter, matchedSpider != nullptr);
    REPORTER_ASSERT(reporter, matchedSpider->uniqueID() == spider->uniqueID());
    const int afterSpiderMatch = lazyMakeCount;
    REPORTER_ASSERT(reporter, afterSpiderMatch > startupCount);

    // Repeating the late fallback query reuses cached coverage for earlier faces
    // and the latched matched typeface, incurring zero MakeFromStream calls.
    sk_sp<SkTypeface> matchedSpiderRepeat(
            lazyMgr->matchFamilyStyleCharacter("serif", SkFontStyle(), nullptr, 0, 0xF021));
    REPORTER_ASSERT(reporter, matchedSpiderRepeat != nullptr);
    REPORTER_ASSERT(reporter, matchedSpiderRepeat->uniqueID() == spider->uniqueID());
    REPORTER_ASSERT(reporter, lazyMakeCount == afterSpiderMatch);

    // Spider stays latched on subsequent queries.
    REPORTER_ASSERT(reporter, spider->countGlyphs() > 0);
    REPORTER_ASSERT(reporter, lazyMakeCount == afterSpiderMatch);

    // Earlier missed faces skipped Spider via cached coverage, realizing only the
    // new match (+1 MakeFromStream total across all earlier faces).
    sk_sp<SkTypeface> matchedS(
            lazyMgr->matchFamilyStyleCharacter("serif", SkFontStyle(), nullptr, 0, 'S'));
    REPORTER_ASSERT(reporter, matchedS != nullptr);
    REPORTER_ASSERT(reporter, matchedS->uniqueID() == hangingS->uniqueID());
    const int afterSMatch = lazyMakeCount;
    REPORTER_ASSERT(reporter, afterSMatch == afterSpiderMatch + 1);

    // Missed Em and unvisited Funkster remained unlatched until directly queried.
    REPORTER_ASSERT(reporter, em->countGlyphs() > 0);
    REPORTER_ASSERT(reporter, lazyMakeCount == afterSMatch + 1);
    REPORTER_ASSERT(reporter, funkster->countGlyphs() > 0);
    REPORTER_ASSERT(reporter, lazyMakeCount == afterSMatch + 2);
}

DEF_TEST_SCANNERS(SkTypefaceProxyFailedRealizeFallback, reporter) {
    std::shared_ptr<const SkFontScanner> scanner(std::move(fs));
    auto emptyProxy = sk_make_sp<FailingLazyProxy>(scanner);
    // Probe hasCharacter() before countGlyphs() to cover the unrealized failure latch.
    REPORTER_ASSERT(reporter, !emptyProxy->hasCharacter('a'));
    REPORTER_ASSERT(reporter, !emptyProxy->hasCharacter('a'));
    REPORTER_ASSERT(reporter, emptyProxy->countGlyphs() == 0);
    SkFont font(emptyProxy, 12.0f);
    REPORTER_ASSERT(reporter, font.measureText("a", 1, SkTextEncoding::kUTF8) == 0);

    // Probe copyTableData() directly on a fresh unrealized failing proxy.
    auto copyProxy = sk_make_sp<FailingLazyProxy>(std::move(scanner));
    REPORTER_ASSERT(reporter, copyProxy->copyTableData(SkSetFourByteTag('h', 'e', 'a', 'd')) ==
                                      nullptr);
    REPORTER_ASSERT(reporter, copyProxy->countGlyphs() == 0);
}

namespace {

void append_be16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
}

void append_be32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
}

struct CmapSubtableSpec {
    uint16_t platformId;
    uint16_t encodingId;
    std::vector<uint8_t> bytes;
};

std::vector<uint8_t> build_cmap_table(const std::vector<CmapSubtableSpec>& subtables) {
    std::vector<uint8_t> out;
    append_be16(out, 0);
    append_be16(out, static_cast<uint16_t>(subtables.size()));
    uint32_t offset = 4 + static_cast<uint32_t>(subtables.size()) * 8;
    for (const auto& s : subtables) {
        append_be16(out, s.platformId);
        append_be16(out, s.encodingId);
        append_be32(out, offset);
        offset += static_cast<uint32_t>(s.bytes.size());
    }
    for (const auto& s : subtables) {
        out.insert(out.end(), s.bytes.begin(), s.bytes.end());
    }
    return out;
}

struct Fmt4Seg {
    uint16_t start;
    uint16_t end;
    uint16_t delta;
    uint16_t rangeOff;
};

std::vector<uint8_t> build_cmap_format4(std::initializer_list<Fmt4Seg> segs,
                                        std::initializer_list<uint16_t> glyphArray = {},
                                        bool appendSentinel = true) {
    std::vector<Fmt4Seg> all(segs);
    if (appendSentinel) {
        all.push_back({0xFFFFu, 0xFFFFu, 1u, 0u});
    }
    const uint16_t segCount = static_cast<uint16_t>(all.size());
    const uint16_t segCountX2 = static_cast<uint16_t>(segCount * 2u);
    uint16_t maxPow2 = 1;
    uint16_t entrySelector = 0;
    while (static_cast<uint16_t>(maxPow2 * 2u) <= segCount) {
        maxPow2 = static_cast<uint16_t>(maxPow2 * 2u);
        ++entrySelector;
    }
    const uint16_t searchRange = static_cast<uint16_t>(maxPow2 * 2u);
    const uint16_t rangeShift = static_cast<uint16_t>(segCountX2 - searchRange);
    const uint16_t length = static_cast<uint16_t>(16u + segCount * 8u + glyphArray.size() * 2u);

    std::vector<uint8_t> out;
    append_be16(out, 4);
    append_be16(out, length);
    append_be16(out, 0);
    append_be16(out, segCountX2);
    append_be16(out, searchRange);
    append_be16(out, entrySelector);
    append_be16(out, rangeShift);
    for (const auto& s : all) {
        append_be16(out, s.end);
    }
    append_be16(out, 0);
    for (const auto& s : all) {
        append_be16(out, s.start);
    }
    for (const auto& s : all) {
        append_be16(out, s.delta);
    }
    for (const auto& s : all) {
        append_be16(out, s.rangeOff);
    }
    for (uint16_t gid : glyphArray) {
        append_be16(out, gid);
    }
    return out;
}

std::vector<uint8_t> build_cmap_format4_simple(
        std::initializer_list<std::pair<uint16_t, uint16_t>> ranges) {
    std::vector<Fmt4Seg> segs;
    for (auto [lo, hi] : ranges) {
        segs.push_back({lo, hi, static_cast<uint16_t>(1u - lo), 0u});
    }
    segs.push_back({0xFFFFu, 0xFFFFu, 1u, 0u});
    const uint16_t segCount = static_cast<uint16_t>(segs.size());
    const uint16_t segCountX2 = static_cast<uint16_t>(segCount * 2u);
    uint16_t maxPow2 = 1;
    uint16_t entrySelector = 0;
    while (static_cast<uint16_t>(maxPow2 * 2u) <= segCount) {
        maxPow2 = static_cast<uint16_t>(maxPow2 * 2u);
        ++entrySelector;
    }
    const uint16_t searchRange = static_cast<uint16_t>(maxPow2 * 2u);
    const uint16_t rangeShift = static_cast<uint16_t>(segCountX2 - searchRange);

    std::vector<uint8_t> out;
    append_be16(out, 4);
    append_be16(out, static_cast<uint16_t>(16u + segCount * 8u));
    append_be16(out, 0);
    append_be16(out, segCountX2);
    append_be16(out, searchRange);
    append_be16(out, entrySelector);
    append_be16(out, rangeShift);
    for (const auto& s : segs) {
        append_be16(out, s.end);
    }
    append_be16(out, 0);
    for (const auto& s : segs) {
        append_be16(out, s.start);
    }
    for (const auto& s : segs) {
        append_be16(out, s.delta);
    }
    for (const auto& s : segs) {
        append_be16(out, s.rangeOff);
    }
    return out;
}

std::vector<uint8_t> build_cmap_format6(uint16_t firstCode,
                                        std::initializer_list<uint16_t> glyphIds) {
    std::vector<uint8_t> out;
    const uint16_t count = static_cast<uint16_t>(glyphIds.size());
    append_be16(out, 6);
    append_be16(out, static_cast<uint16_t>(10u + count * 2u));
    append_be16(out, 0);
    append_be16(out, firstCode);
    append_be16(out, count);
    for (uint16_t gid : glyphIds) {
        append_be16(out, gid);
    }
    return out;
}

struct Fmt12Group {
    uint32_t start;
    uint32_t end;
    uint32_t gid;
};

std::vector<uint8_t> build_cmap_format12_or_13(uint16_t format,
                                               std::initializer_list<Fmt12Group> groups) {
    std::vector<uint8_t> out;
    const uint32_t count = static_cast<uint32_t>(groups.size());
    append_be16(out, format);
    append_be16(out, 0);
    append_be32(out, 16u + count * 12u);
    append_be32(out, 0);
    append_be32(out, count);
    for (const auto& g : groups) {
        append_be32(out, g.start);
        append_be32(out, g.end);
        append_be32(out, g.gid);
    }
    return out;
}

std::vector<uint8_t> build_cmap_format10(uint32_t startChar,
                                         std::initializer_list<uint16_t> glyphIds) {
    std::vector<uint8_t> out;
    const uint32_t count = static_cast<uint32_t>(glyphIds.size());
    append_be16(out, 10);
    append_be16(out, 0);
    append_be32(out, 20u + count * 2u);
    append_be32(out, 0);
    append_be32(out, startChar);
    append_be32(out, count);
    for (uint16_t gid : glyphIds) {
        append_be16(out, gid);
    }
    return out;
}

sk_sp<SkData> build_minimal_sfnt(const std::vector<uint8_t>& cmapTable) {
    constexpr uint16_t kNumGlyphs = 16;
    std::vector<uint8_t> glyf(4, 0);
    std::vector<uint8_t> head(54, 0);
    head[1] = 1;  // version 1.0
    head[12] = 0x5Fu;
    head[13] = 0x0Fu;
    head[14] = 0x3Cu;
    head[15] = 0xF5u;  // magicNumber
    head[17] = 0x03u;  // flags
    head[18] = 0x03u;
    head[19] = 0xE8u;  // unitsPerEm = 1000

    std::vector<uint8_t> hhea(36, 0);
    hhea[1] = 1;       // version 1.0
    hhea[4] = 0x03u;
    hhea[5] = 0x20u;   // ascender = 800
    hhea[6] = 0xFFu;
    hhea[7] = 0x38u;   // descender = -200
    hhea[35] = 1;      // numberOfHMetrics = 1

    std::vector<uint8_t> hmtx(4 + (kNumGlyphs - 1) * 2, 0);
    hmtx[0] = 0x01u;
    hmtx[1] = 0xF4u;  // advanceWidth = 500

    std::vector<uint8_t> loca((kNumGlyphs + 1) * 2, 0);

    std::vector<uint8_t> maxp(32, 0);
    maxp[1] = 1;  // version 1.0
    maxp[5] = static_cast<uint8_t>(kNumGlyphs);

    std::vector<uint8_t> name(6, 0);
    name[5] = 6;  // stringOffset = 6

    std::vector<uint8_t> post(32, 0);
    post[1] = 3;  // version 3.0

    struct Table {
        uint32_t tag;
        const std::vector<uint8_t>* bytes;
    };
    const Table tables[] = {
            {SkSetFourByteTag('c', 'm', 'a', 'p'), &cmapTable},
            {SkSetFourByteTag('g', 'l', 'y', 'f'), &glyf},
            {SkSetFourByteTag('h', 'e', 'a', 'd'), &head},
            {SkSetFourByteTag('h', 'h', 'e', 'a'), &hhea},
            {SkSetFourByteTag('h', 'm', 't', 'x'), &hmtx},
            {SkSetFourByteTag('l', 'o', 'c', 'a'), &loca},
            {SkSetFourByteTag('m', 'a', 'x', 'p'), &maxp},
            {SkSetFourByteTag('n', 'a', 'm', 'e'), &name},
            {SkSetFourByteTag('p', 'o', 's', 't'), &post},
    };
    constexpr uint16_t kNumTables = sizeof(tables) / sizeof(tables[0]);
    std::vector<uint8_t> sfnt;
    append_be32(sfnt, 0x00010000u);
    append_be16(sfnt, kNumTables);
    append_be16(sfnt, 128);  // searchRange
    append_be16(sfnt, 3);    // entrySelector
    append_be16(sfnt, static_cast<uint16_t>(kNumTables * 16u - 128u));

    uint32_t offset = 12u + kNumTables * 16u;
    for (const auto& t : tables) {
        const uint32_t len = static_cast<uint32_t>(t.bytes->size());
        uint32_t checksum = 0;
        for (size_t i = 0; i < len; i += 4) {
            uint32_t word = 0;
            for (size_t j = 0; j < 4; ++j) {
                word <<= 8;
                if (i + j < len) {
                    word |= (*t.bytes)[i + j];
                }
            }
            checksum += word;
        }
        append_be32(sfnt, t.tag);
        append_be32(sfnt, checksum);
        append_be32(sfnt, offset);
        append_be32(sfnt, len);
        offset += (len + 3u) & ~3u;
    }
    for (const auto& t : tables) {
        sfnt.insert(sfnt.end(), t.bytes->begin(), t.bytes->end());
        while ((sfnt.size() & 3u) != 0) {
            sfnt.push_back(0);
        }
    }
    return SkData::MakeWithCopy(sfnt.data(), sfnt.size());
}

class FakeCmapTypeface final : public SkTypeface {
public:
    explicit FakeCmapTypeface(std::vector<uint8_t> cmap)
            : SkTypeface(SkFontStyle(), false), fCmap(std::move(cmap)) {}

protected:
    std::unique_ptr<SkStreamAsset> onOpenStream(int*) const override { return nullptr; }
    sk_sp<SkTypeface> onMakeClone(const SkFontArguments&) const override {
        return sk_ref_sp(this);
    }
    std::unique_ptr<SkScalerContext> onCreateScalerContext(
            const SkScalerContextEffects& effects, const SkDescriptor* desc) const override {
        return SkScalerContext::MakeEmpty(*const_cast<FakeCmapTypeface*>(this), effects, desc);
    }
    void onFilterRec(SkScalerContextRec*) const override {}
    std::unique_ptr<SkAdvancedTypefaceMetrics> onGetAdvancedMetrics() const override {
        return nullptr;
    }
    void onGetFontDescriptor(SkFontDescriptor* desc, bool* serialize) const override {
        desc->setFactoryId(SkSetFourByteTag('f', 'a', 'k', 'e'));
        *serialize = false;
    }
    void onCharsToGlyphs(SkSpan<const SkUnichar>, SkSpan<SkGlyphID> glyphs) const override {
        std::fill(glyphs.begin(), glyphs.end(), 0);
    }
    int onCountGlyphs() const override { return 16; }
    void getPostScriptGlyphNames(SkString*) const override {}
    void getGlyphToUnicodeMap(SkSpan<SkUnichar>) const override {}
    int onGetUPEM() const override { return 1000; }
    bool onComputeBounds(SkRect*) const override { return false; }
    class EmptyLocalized final : public SkTypeface::LocalizedStrings {
    public:
        bool next(SkTypeface::LocalizedString*) override { return false; }
    };
    void onGetFamilyName(SkString* familyName) const override { familyName->reset(); }
    bool onGetPostScriptName(SkString*) const override { return false; }
    SkTypeface::LocalizedStrings* onCreateFamilyNameIterator() const override {
        return new EmptyLocalized;
    }
    bool onGlyphMaskNeedsCurrentColor() const override { return false; }
    int onGetVariationDesignPosition(
            SkSpan<SkFontArguments::VariationPosition::Coordinate>) const override {
        return 0;
    }
    int onGetVariationDesignParameters(SkSpan<SkFontParameters::Variation::Axis>) const override {
        return 0;
    }
    int onGetTableTags(SkSpan<SkFontTableTag> tags) const override {
        if (!tags.empty()) {
            tags[0] = SkSetFourByteTag('c', 'm', 'a', 'p');
        }
        return 1;
    }
    size_t onGetTableData(SkFontTableTag tag,
                          size_t offset,
                          size_t length,
                          void* data) const override {
        if (tag != SkSetFourByteTag('c', 'm', 'a', 'p') || offset >= fCmap.size()) {
            return 0;
        }
        const size_t avail = std::min(length, fCmap.size() - offset);
        if (data) {
            std::memcpy(data, fCmap.data() + offset, avail);
        }
        return avail;
    }

private:
    std::vector<uint8_t> fCmap;
};

class OverrideStreamScanner final : public SkFontScanner {
public:
    OverrideStreamScanner(std::shared_ptr<const SkFontScanner> inner,
                          sk_sp<SkData> sfnt,
                          int* makeCount)
            : fInner(std::move(inner)), fSfnt(std::move(sfnt)), fMakeCount(makeCount) {}

    bool scanFile(SkStreamAsset* stream, int* numFaces) const override {
        return fInner->scanFile(stream, numFaces);
    }
    bool scanFace(SkStreamAsset* stream, int faceIndex, int* numInstances) const override {
        return fInner->scanFace(stream, faceIndex, numInstances);
    }
    bool scanInstance(SkStreamAsset* stream,
                      int faceIndex,
                      int instanceIndex,
                      SkString* name,
                      SkFontStyle* style,
                      bool* isFixedPitch,
                      AxisDefinitions* axes,
                      VariationPosition* position) const override {
        return fInner->scanInstance(
                stream, faceIndex, instanceIndex, name, style, isFixedPitch, axes, position);
    }
    sk_sp<SkTypeface> MakeFromStream(std::unique_ptr<SkStreamAsset>,
                                     const SkFontArguments& args) const override {
        ++(*fMakeCount);
        return fInner->MakeFromStream(std::make_unique<SkMemoryStream>(fSfnt), args);
    }
    SkFourByteTag getFactoryId() const override { return fInner->getFactoryId(); }

private:
    std::shared_ptr<const SkFontScanner> fInner;
    sk_sp<SkData> fSfnt;
    int* fMakeCount;
};

class TestCmapProxy final : public SkTypeface_proxy {
public:
    TestCmapProxy(sk_sp<SharedLazyStream> stream,
                  std::shared_ptr<const SkFontScanner> scanner)
            : SkTypeface_proxy(
                      LazyDescriptor{std::move(stream), 0, {}, std::move(scanner)},
                      SkFontStyle(),
                      false) {}
};

}  // namespace

DEF_TEST(SkTypefaceProxyUnicodeCoverageEdgeCases, reporter) {
    constexpr SkFourByteTag kFontations = SkTypeface_proxy::UnicodeCoverage::kFontationsFactoryId;
    constexpr SkFourByteTag kFreeType = SkTypeface_proxy::UnicodeCoverage::kFreeTypeFactoryId;
    constexpr SkFourByteTag kUnknown = SkSetFourByteTag('x', 'y', 'z', 'z');

    // 1. Overlapping ranges with UINT32_MAX must coalesce without nesting.
    for (uint16_t format : {static_cast<uint16_t>(12u), static_cast<uint16_t>(13u)}) {
        auto cmap = build_cmap_table({{3, 10,
                                       build_cmap_format12_or_13(
                                               format,
                                               {{0x7FFFFFF0u, 0xFFFFFFFFu, 1},
                                                {0x7FFFFFF8u, 0x7FFFFFFEu, 2},
                                                {0x41u, 0x41u, 3}})}});
        auto face = sk_make_sp<FakeCmapTypeface>(std::move(cmap));
        auto cov = SkTypeface_proxy::UnicodeCoverage::ExtractFromTypeface(
                *face, format == 12 ? kFreeType : kFontations);
        REPORTER_ASSERT(reporter, cov != nullptr);
        REPORTER_ASSERT(reporter, cov->contains('A'));
        REPORTER_ASSERT(reporter, cov->contains(0x7FFFFFFF));
        REPORTER_ASSERT(reporter, !cov->contains(0x7FFFFFEF));
    }

    // 2. format 4: early 0xFFFF sentinel does not truncate later segments, and
    //    idRangeOffset must be even and >= (segCount - i) * 2.
    {
        auto cmap = build_cmap_table({{3, 1,
                                       build_cmap_format4(
                                               {{0xFFFFu, 0xFFFFu, 1u, 0u},
                                                {0x41u, 0x43u, static_cast<uint16_t>(1u - 0x41u),
                                                 0u}},
                                               {},
                                               /*appendSentinel=*/false)}});
        auto face = sk_make_sp<FakeCmapTypeface>(std::move(cmap));
        auto cov = SkTypeface_proxy::UnicodeCoverage::ExtractFromTypeface(*face, kFreeType);
        REPORTER_ASSERT(reporter, cov != nullptr);
        REPORTER_ASSERT(reporter, cov->contains('A'));
        REPORTER_ASSERT(reporter, cov->contains('B'));
        REPORTER_ASSERT(reporter, cov->contains('C'));
        REPORTER_ASSERT(reporter, !cov->contains(0xFFFF));
    }
    {
        // Valid non-zero idRangeOffset: 2 segments, i = 0, idRangeOff = 4, glyphArray = {1, 0, 2}.
        auto cmap = build_cmap_table(
                {{3, 1, build_cmap_format4({{0x41u, 0x43u, 0u, 4u}}, {1u, 0u, 2u})}});
        auto face = sk_make_sp<FakeCmapTypeface>(std::move(cmap));
        auto cov = SkTypeface_proxy::UnicodeCoverage::ExtractFromTypeface(*face, kFreeType);
        REPORTER_ASSERT(reporter, cov != nullptr);
        REPORTER_ASSERT(reporter, cov->contains('A'));
        REPORTER_ASSERT(reporter, !cov->contains('B'));
        REPORTER_ASSERT(reporter, cov->contains('C'));
    }
    for (uint16_t badRangeOff : {static_cast<uint16_t>(2u), static_cast<uint16_t>(5u)}) {
        auto cmap = build_cmap_table({{3, 1,
                                       build_cmap_format4({{0x41u, 0x43u, 0u, badRangeOff}},
                                                          {1u, 2u, 3u})}});
        auto face = sk_make_sp<FakeCmapTypeface>(std::move(cmap));
        auto badCov = SkTypeface_proxy::UnicodeCoverage::ExtractFromTypeface(*face, kFreeType);
        REPORTER_ASSERT(reporter, badCov == nullptr);
    }

    // 3. Backend-specific subtable priority & format rules.
    {
        // (0, 6) format 12 vs (3, 1) format 4: Fontations takes (0, 6); FreeType takes (3, 1).
        auto cmap = build_cmap_table({
                {0, 6, build_cmap_format12_or_13(12, {{0x1F600u, 0x1F600u, 1}})},
                {3, 1, build_cmap_format4_simple({{'A', 'A'}})},
        });
        auto face = sk_make_sp<FakeCmapTypeface>(std::move(cmap));
        auto fnCov = SkTypeface_proxy::UnicodeCoverage::ExtractFromTypeface(*face, kFontations);
        auto ftCov = SkTypeface_proxy::UnicodeCoverage::ExtractFromTypeface(*face, kFreeType);
        REPORTER_ASSERT(reporter, fnCov != nullptr && ftCov != nullptr);
        REPORTER_ASSERT(reporter, fnCov->contains(0x1F600) && !fnCov->contains('A'));
        REPORTER_ASSERT(reporter, ftCov->contains('A') && !ftCov->contains(0x1F600));
        REPORTER_ASSERT(
                reporter,
                SkTypeface_proxy::UnicodeCoverage::ExtractFromTypeface(*face, kUnknown) == nullptr);
    }
    {
        // (0, 6) format 13 gets UCS-4 priority in FreeType too.
        auto cmap = build_cmap_table({
                {0, 6, build_cmap_format12_or_13(13, {{0x1F600u, 0x1F600u, 1}})},
                {3, 1, build_cmap_format4_simple({{'A', 'A'}})},
        });
        auto face = sk_make_sp<FakeCmapTypeface>(std::move(cmap));
        auto ftCov = SkTypeface_proxy::UnicodeCoverage::ExtractFromTypeface(*face, kFreeType);
        REPORTER_ASSERT(reporter, ftCov != nullptr);
        REPORTER_ASSERT(reporter, ftCov->contains(0x1F600) && !ftCov->contains('A'));
    }
    {
        // FreeType picks (3, 10) format 10 over (3, 1) format 4 -> nullptr fallback;
        // Fontations skips format 10 and keeps (3, 1) format 4.
        auto cmap = build_cmap_table({
                {3, 1, build_cmap_format4_simple({{'A', 'A'}})},
                {3, 10, build_cmap_format10(0x1F600u, {1u, 2u})},
        });
        auto face = sk_make_sp<FakeCmapTypeface>(std::move(cmap));
        auto ftCov = SkTypeface_proxy::UnicodeCoverage::ExtractFromTypeface(*face, kFreeType);
        REPORTER_ASSERT(reporter, ftCov == nullptr);
        auto fnCov = SkTypeface_proxy::UnicodeCoverage::ExtractFromTypeface(*face, kFontations);
        REPORTER_ASSERT(reporter, fnCov != nullptr);
        REPORTER_ASSERT(reporter, fnCov->contains('A') && !fnCov->contains(0x1F600));
    }
    {
        // Dual (3, 0) + (3, 1): Fontations picks (3, 0) with 0xF000..0xF0FF mirror only;
        // FreeType picks (3, 1) without unioning (3, 0).
        auto cmap = build_cmap_table({
                {3, 0, build_cmap_format4_simple({{0x0020u, 0x0020u}, {0xF021u, 0xF023u}})},
                {3, 1, build_cmap_format4_simple({{'A', 'A'}})},
        });
        auto face = sk_make_sp<FakeCmapTypeface>(std::move(cmap));
        auto fnCov = SkTypeface_proxy::UnicodeCoverage::ExtractFromTypeface(*face, kFontations);
        auto ftCov = SkTypeface_proxy::UnicodeCoverage::ExtractFromTypeface(*face, kFreeType);
        REPORTER_ASSERT(reporter, fnCov != nullptr && ftCov != nullptr);
        REPORTER_ASSERT(reporter, fnCov->contains(' ') && fnCov->contains('!'));
        REPORTER_ASSERT(reporter, fnCov->contains(0xF021) && !fnCov->contains('A'));
        REPORTER_ASSERT(reporter, ftCov->contains('A') && !ftCov->contains(0xF021));
        REPORTER_ASSERT(reporter, !ftCov->contains(' ') && !ftCov->contains('!'));
    }
    {
        // Pure (3, 0) without Unicode subtable: Fontations mirrors 0xF021->'!', FreeType does not.
        auto cmap = build_cmap_table(
                {{3, 0, build_cmap_format4_simple({{0x0020u, 0x0020u}, {0xF021u, 0xF023u}})}});
        auto face = sk_make_sp<FakeCmapTypeface>(std::move(cmap));
        auto fnCov = SkTypeface_proxy::UnicodeCoverage::ExtractFromTypeface(*face, kFontations);
        auto ftCov = SkTypeface_proxy::UnicodeCoverage::ExtractFromTypeface(*face, kFreeType);
        REPORTER_ASSERT(reporter, fnCov != nullptr && ftCov != nullptr);
        REPORTER_ASSERT(reporter, fnCov->contains(' ') && fnCov->contains('!') &&
                                          fnCov->contains(0xF021));
        REPORTER_ASSERT(reporter, ftCov->contains(' ') && ftCov->contains(0xF021) &&
                                          !ftCov->contains('!'));
    }
}

DEF_TEST_SCANNERS(SkTypefaceProxyCmapScannerParity, reporter) {
    SkString emPath = GetResourcePath("fonts/Em.ttf");
    if (!sk_exists(emPath.c_str())) {
        ERRORF(reporter, "file missing: fonts/Em.ttf\n");
        return;
    }
    std::shared_ptr<const SkFontScanner> baseScanner = std::move(fs);
    const SkFourByteTag factoryId = baseScanner->getFactoryId();
    const bool isFontations =
            (factoryId == SkTypeface_proxy::UnicodeCoverage::kFontationsFactoryId);
    const bool isFreeType = (factoryId == SkTypeface_proxy::UnicodeCoverage::kFreeTypeFactoryId);
    REPORTER_ASSERT(reporter, isFontations || isFreeType);

    auto makeProxy = [&](const std::vector<uint8_t>& cmap, int* makeCount) {
        sk_sp<SkData> sfnt = build_minimal_sfnt(cmap);
        auto stream = sk_make_sp<SkTypeface_proxy::SharedLazyStream>(emPath);
        auto scanner = std::make_shared<OverrideStreamScanner>(baseScanner, std::move(sfnt),
                                                               makeCount);
        return sk_make_sp<TestCmapProxy>(std::move(stream), std::move(scanner));
    };

    // Case A: (0, 6) format 12 + (3, 1) format 4.
    {
        int makeCount = 0;
        auto proxy = makeProxy(
                build_cmap_table({
                        {0, 6, build_cmap_format12_or_13(12, {{0x1F600u, 0x1F600u, 1}})},
                        {3, 1, build_cmap_format4_simple({{'A', 'A'}})},
                }),
                &makeCount);
        if (isFontations) {
            REPORTER_ASSERT(reporter, !proxy->hasCharacter('A'));
            REPORTER_ASSERT(reporter, makeCount == 1);
            REPORTER_ASSERT(reporter, !proxy->hasCharacter('A'));
            REPORTER_ASSERT(reporter, makeCount == 1);
            REPORTER_ASSERT(reporter, proxy->hasCharacter(0x1F600));
            REPORTER_ASSERT(reporter, makeCount == 2);
        } else {
            REPORTER_ASSERT(reporter, !proxy->hasCharacter(0x1F600));
            REPORTER_ASSERT(reporter, makeCount == 1);
            REPORTER_ASSERT(reporter, !proxy->hasCharacter(0x1F600));
            REPORTER_ASSERT(reporter, makeCount == 1);
            REPORTER_ASSERT(reporter, proxy->hasCharacter('A'));
            REPORTER_ASSERT(reporter, makeCount == 2);
        }
    }

    // Case B: Dual (3, 0) + (3, 1) must not union or falsely trigger realization.
    {
        int makeCount = 0;
        auto proxy = makeProxy(
                build_cmap_table({
                        {3, 0, build_cmap_format4_simple({{0x0020u, 0x0020u}, {0xF021u, 0xF023u}})},
                        {3, 1, build_cmap_format4_simple({{'A', 'A'}})},
                }),
                &makeCount);
        if (isFontations) {
            REPORTER_ASSERT(reporter, !proxy->hasCharacter('A'));
            REPORTER_ASSERT(reporter, makeCount == 1);
            REPORTER_ASSERT(reporter, !proxy->hasCharacter('A'));
            REPORTER_ASSERT(reporter, makeCount == 1);
            REPORTER_ASSERT(reporter, proxy->hasCharacter('!'));
            REPORTER_ASSERT(reporter, makeCount == 2);
        } else {
            REPORTER_ASSERT(reporter, !proxy->hasCharacter(0xF021));
            REPORTER_ASSERT(reporter, makeCount == 1);
            REPORTER_ASSERT(reporter, !proxy->hasCharacter(' '));
            REPORTER_ASSERT(reporter, !proxy->hasCharacter('!'));
            REPORTER_ASSERT(reporter, makeCount == 1);
            REPORTER_ASSERT(reporter, proxy->hasCharacter('A'));
            REPORTER_ASSERT(reporter, makeCount == 2);
        }
    }

    // Case C: Pure (3, 0) symbol table with U+0020 + 0xF021..0xF023 mirrors only under Fontations.
    {
        int makeCount = 0;
        auto proxy = makeProxy(
                build_cmap_table({{3, 0,
                                   build_cmap_format4_simple({{0x0020u, 0x0020u},
                                                              {0xF021u, 0xF023u}})}}),
                &makeCount);
        if (isFontations) {
            REPORTER_ASSERT(reporter, !proxy->hasCharacter('A'));
            REPORTER_ASSERT(reporter, makeCount == 1);
            REPORTER_ASSERT(reporter, proxy->hasCharacter('!'));
            REPORTER_ASSERT(reporter, makeCount == 2);
        } else {
            REPORTER_ASSERT(reporter, !proxy->hasCharacter('!'));
            REPORTER_ASSERT(reporter, makeCount == 1);
            REPORTER_ASSERT(reporter, !proxy->hasCharacter('!'));
            REPORTER_ASSERT(reporter, makeCount == 1);
            REPORTER_ASSERT(reporter, proxy->hasCharacter(0xF021));
            REPORTER_ASSERT(reporter, makeCount == 2);
        }
    }

    // Case D: Equal-priority (3, 1) format 6 after (3, 1) format 4 falls back cleanly on FreeType
    //         while Fontations ignores format 6 and keeps (3, 1) format 4.
    {
        int makeCount = 0;
        auto proxy = makeProxy(
                build_cmap_table({
                        {3, 1, build_cmap_format4_simple({{'A', 'A'}})},
                        {3, 1, build_cmap_format6('B', {1u, 2u})},
                }),
                &makeCount);
        if (isFontations) {
            REPORTER_ASSERT(reporter, !proxy->hasCharacter('B'));
            REPORTER_ASSERT(reporter, makeCount == 1);
            REPORTER_ASSERT(reporter, !proxy->hasCharacter('B'));
            REPORTER_ASSERT(reporter, makeCount == 1);
            REPORTER_ASSERT(reporter, proxy->hasCharacter('A'));
            REPORTER_ASSERT(reporter, makeCount == 2);
        } else {
            REPORTER_ASSERT(reporter, !proxy->hasCharacter('A'));
            REPORTER_ASSERT(reporter, makeCount == 1);
            REPORTER_ASSERT(reporter, proxy->hasCharacter('B'));
            REPORTER_ASSERT(reporter, makeCount == 2);
        }
    }
}

DEF_TEST_SCANNERS(SkTypeface_Make_AndroidSystem, reporter) {
    REPORTER_ASSERT(reporter, SkTypeface_Make_AndroidSystem(nullptr, "sans-serif") == nullptr);

    std::unique_ptr<SkStreamAsset> stream = GetResourceAsStream("fonts/Roboto-Regular.ttf");
    if (!stream) {
        ERRORF(reporter, "file missing: fonts/Roboto-Regular.ttf\n");
        return;
    }
    sk_sp<SkTypeface> realTypeface = fs->MakeFromStream(std::move(stream), {});
    REPORTER_ASSERT(reporter, realTypeface != nullptr);
    if (!realTypeface) {
        return;
    }

    // Empty family name returns the original typeface unchanged.
    sk_sp<SkTypeface> unchanged = SkTypeface_Make_AndroidSystem(realTypeface, "");
    REPORTER_ASSERT(reporter, unchanged.get() == realTypeface.get());

    constexpr char kOverrideName[] = "91##fallback";
    sk_sp<SkTypeface> wrapped = SkTypeface_Make_AndroidSystem(realTypeface, kOverrideName);
    REPORTER_ASSERT(reporter, wrapped != nullptr);
    if (!wrapped) {
        return;
    }

    SkString familyName;
    wrapped->getFamilyName(&familyName);
    REPORTER_ASSERT(reporter, familyName.equals(kOverrideName),
                    "expected '%s', got '%s'", kOverrideName, familyName.c_str());

    SkFontDescriptor desc;
    bool isLocal = true;
    wrapped->getFontDescriptor(&desc, &isLocal);
    REPORTER_ASSERT(reporter, desc.getFamilyName() &&
                              strcmp(desc.getFamilyName(), kOverrideName) == 0);
    REPORTER_ASSERT(reporter, !isLocal);

    // Exercise onCreateScalerContext() through SkTypeface_proxy.
    REPORTER_ASSERT(reporter, SkFont(wrapped).measureText("A", 1, SkTextEncoding::kUTF8) > 0);
}
