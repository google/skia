/*
 * Copyright 2026 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */
#include "include/core/SkBitmap.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkFontArguments.h"
#include "include/core/SkFontMgr.h"
#include "include/core/SkFontStyle.h"
#include "include/core/SkPaint.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkScalar.h"
#include "include/core/SkString.h"
#include "include/core/SkTypeface.h"
#include "include/core/SkTypes.h"
#include "modules/skparagraph/include/DartTypes.h"
#include "modules/skparagraph/include/FontCollection.h"
#include "modules/skparagraph/include/Paragraph.h"
#include "modules/skparagraph/include/ParagraphCache.h"
#include "modules/skparagraph/include/ParagraphStyle.h"
#include "modules/skparagraph/include/TextStyle.h"
#include "modules/skparagraph/src/ParagraphBuilderImpl.h"
#include "modules/skparagraph/src/ParagraphImpl.h"
#include "modules/skparagraph/tests/SkParagraphTestUtils.h"
#include "src/core/SkTaskGroup.h"
#include "tests/Test.h"
#include "tools/fonts/FontToolUtils.h"

#include <string.h>
#include <array>
#include <atomic>
#include <chrono>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using namespace skia::textlayout;
using namespace skia::textlayout::test;

UNIX_ONLY_TEST(SkParagraph_CachePreservesUnresolvedGlyphs, reporter) {
    sk_sp<ResourceFontCollection> fonts = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fonts)
    fonts->disableFontFallback();
    ParagraphStyle style;
    TextStyle textStyle;
    textStyle.setFontFamilies({SkString("Roboto")});
    textStyle.setFontSize(14);
    style.setTextStyle(textStyle);
    auto make = [&](SkScalar width) {
        ParagraphBuilderImpl builder(style, fonts, get_unicode());
        builder.addText("missing \xF3\xB0\x80\x80");  // U+F0000 has no Roboto glyph.
        auto paragraph = builder.Build();
        paragraph->layout(width);
        return paragraph;
    };
    auto cold = make(120);
    const auto unresolved = cold->unresolvedCodepoints();
    REPORTER_ASSERT(reporter, cold->unresolvedGlyphs() == 1);
    REPORTER_ASSERT(reporter, unresolved.size() == 1 && unresolved.count(0xF0000) == 1);
    auto cached = make(180);
    REPORTER_ASSERT(reporter, cached->unresolvedGlyphs() == cold->unresolvedGlyphs());
    REPORTER_ASSERT(reporter, cached->unresolvedCodepoints() == unresolved);
    // Shaping again after a cache hit must not change the set the cache shares
    fonts->getParagraphCache()->turnOn(false);
    cached->markDirty();
    cached->layout(150);
    REPORTER_ASSERT(reporter, cached->unresolvedCodepoints() == unresolved);
    REPORTER_ASSERT(reporter, cold->unresolvedCodepoints() == unresolved);
    REPORTER_ASSERT(reporter, make(120)->unresolvedCodepoints() == unresolved);
}

UNIX_ONLY_TEST(SkParagraph_CacheText, reporter) {
    ParagraphCache cache;
    cache.turnOn(true);
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)

    ParagraphStyle paragraph_style;
    paragraph_style.turnHintingOff();

    TextStyle text_style;
    text_style.setFontFamilies({SkString("Roboto")});
    text_style.setColor(SK_ColorBLACK);

    auto test = [&](const char* text, int count, bool expectedToBeFound) {
        ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());
        builder.pushStyle(text_style);
        builder.addText(text, strlen(text));
        builder.pop();
        auto paragraph = builder.Build();

        auto impl = static_cast<ParagraphImpl*>(paragraph.get());
        REPORTER_ASSERT(reporter, count == cache.count());
        auto found = cache.findParagraph(impl);
        REPORTER_ASSERT(reporter, found == expectedToBeFound);
        auto added = cache.updateParagraph(impl);
        REPORTER_ASSERT(reporter, added != expectedToBeFound);
    };

    test("text1", 0, false);
    test("text1", 1, true);
    test("text2", 1, false);
    test("text2", 2, true);
    test("text3", 2, false);
}

UNIX_ONLY_TEST(SkParagraph_CacheFonts, reporter) {
    ParagraphCache cache;
    cache.turnOn(true);
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)

    ParagraphStyle paragraph_style;
    paragraph_style.turnHintingOff();

    TextStyle text_style;
    text_style.setColor(SK_ColorBLACK);

    const char* text = "text";
    const size_t len = strlen(text);

    auto test = [&](int count, bool expectedToBeFound) {
        ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());
        builder.pushStyle(text_style);
        builder.addText(text, len);
        builder.pop();
        auto paragraph = builder.Build();
        auto impl = static_cast<ParagraphImpl*>(paragraph.get());

        REPORTER_ASSERT(reporter, count == cache.count());
        auto found = cache.findParagraph(impl);
        REPORTER_ASSERT(reporter, found == expectedToBeFound);
        auto added = cache.updateParagraph(impl);
        REPORTER_ASSERT(reporter, added != expectedToBeFound);
    };

    text_style.setFontFamilies({SkString("Roboto")});
    test(0, false);
    test(1, true);
    text_style.setFontFamilies({SkString("Homemade Apple")});
    test(1, false);
    test(2, true);
    text_style.setFontFamilies({SkString("Noto Color Emoji")});
    test(2, false);
}

UNIX_ONLY_TEST(SkParagraph_CacheFontRanges, reporter) {
    ParagraphCache cache;
    cache.turnOn(true);
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)

    ParagraphStyle paragraph_style;
    paragraph_style.turnHintingOff();

    TextStyle text_style;
    text_style.setFontFamilies({SkString("Roboto")});
    text_style.setColor(SK_ColorBLACK);

    auto test = [&](const char* text1,
                    const char* text2,
                    const char* font1,
                    const char* font2,
                    int count,
                    bool expectedToBeFound) {
        ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());
        text_style.setFontFamilies({SkString(font1)});
        builder.pushStyle(text_style);
        builder.addText(text1, strlen(text1));
        builder.pop();
        text_style.setFontFamilies({SkString(font2)});
        builder.pushStyle(text_style);
        builder.addText(text2, strlen(text2));
        builder.pop();
        auto paragraph = builder.Build();
        auto impl = static_cast<ParagraphImpl*>(paragraph.get());

        REPORTER_ASSERT(reporter, count == cache.count());
        auto found = cache.findParagraph(impl);
        REPORTER_ASSERT(reporter, found == expectedToBeFound);
        auto added = cache.updateParagraph(impl);
        REPORTER_ASSERT(reporter, added != expectedToBeFound);
    };

    test("text", "", "Roboto", "Homemade Apple", 0, false);
    test("t", "ext", "Roboto", "Homemade Apple", 1, false);
    test("te", "xt", "Roboto", "Homemade Apple", 2, false);
    test("tex", "t", "Roboto", "Homemade Apple", 3, false);
    test("text", "", "Roboto", "Homemade Apple", 4, true);
}

UNIX_ONLY_TEST(SkParagraph_CacheStyles, reporter) {
    ParagraphCache cache;
    cache.turnOn(true);
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)

    ParagraphStyle paragraph_style;
    paragraph_style.turnHintingOff();

    TextStyle text_style;
    text_style.setFontFamilies({SkString("Roboto")});
    text_style.setColor(SK_ColorBLACK);

    const char* text = "text";
    const size_t len = strlen(text);

    auto test = [&](int count, bool expectedToBeFound) {
        ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());
        builder.pushStyle(text_style);
        builder.addText(text, len);
        builder.pop();
        auto paragraph = builder.Build();
        auto impl = static_cast<ParagraphImpl*>(paragraph.get());

        REPORTER_ASSERT(reporter, count == cache.count());
        auto found = cache.findParagraph(impl);
        REPORTER_ASSERT(reporter, found == expectedToBeFound);
        auto added = cache.updateParagraph(impl);
        REPORTER_ASSERT(reporter, added != expectedToBeFound);
    };

    test(0, false);
    test(1, true);
    text_style.setLetterSpacing(10);
    test(1, false);
    test(2, true);
    text_style.setWordSpacing(10);
    test(2, false);
}

namespace {
struct CacheProbe {
    std::function<void(ParagraphStyle&, TextStyle& text, TextStyle& placeholder)> fMutate;
    const char* fName;
};

// Lays out a paragraph with text and a placeholder, reporting whether the cache was hit
bool layoutHitsCache(sk_sp<FontCollection> fontCollection, const CacheProbe* probe) {
    ParagraphStyle paragraphStyle;
    StrutStyle strutStyle;
    strutStyle.setStrutEnabled(true);
    strutStyle.setFontSize(30.0f);
    strutStyle.setHeightOverride(true);
    strutStyle.setHeight(2.0f);
    paragraphStyle.setStrutStyle(strutStyle);
    TextStyle textStyle;
    textStyle.setFontSize(30.0f);
    textStyle.setHeightOverride(true);
    textStyle.setHeight(2.0f);
    TextStyle placeholderTextStyle = textStyle;
    if (probe) {
        probe->fMutate(paragraphStyle, textStyle, placeholderTextStyle);
    }

    ParagraphBuilderImpl builder(paragraphStyle, fontCollection, get_unicode());
    builder.pushStyle(textStyle);
    builder.addText("Hello world");
    builder.pop();
    builder.pushStyle(placeholderTextStyle);
    builder.addPlaceholder(
            PlaceholderStyle(20, 20, PlaceholderAlignment::kTop, TextBaseline::kAlphabetic, 0));
    builder.pop();
    auto paragraph = builder.Build();

    bool found = false;
    fontCollection->getParagraphCache()->setChecker(
            [&found](ParagraphImpl*, const char* event, bool) {
                found |= strcmp(event, "foundParagraph") == 0;
            });
    paragraph->layout(1000.0f);
    fontCollection->getParagraphCache()->setChecker([](ParagraphImpl*, const char*, bool) {});
    return found;
}
}  // namespace

// Changing any shaping input must miss ParagraphCache, or stale shaped runs are reused
DEF_TEST(SkParagraph_CacheKeyCoversShapingInputs, reporter) {
    auto makeCollection = []() {
        auto fontCollection = sk_make_sp<FontCollection>();
        fontCollection->setDefaultFontManager(ToolUtils::TestFontMgr());
        return fontCollection;
    };

    auto same = makeCollection();
    layoutHitsCache(same, nullptr);
    REPORTER_ASSERT(reporter, layoutHitsCache(same, nullptr));

    // Without the override the shaper ignores the height value
    CacheProbe ignoredHeight = {[](ParagraphStyle&, TextStyle& t, TextStyle& p) {
                                    t.setHeightOverride(false);
                                    p.setHeightOverride(false);
                                },
                                "ignoredHeight"};
    CacheProbe otherIgnoredHeight = {[](ParagraphStyle&, TextStyle& t, TextStyle& p) {
                                         t.setHeightOverride(false);
                                         t.setHeight(3.0f);
                                         p.setHeightOverride(false);
                                         p.setHeight(3.0f);
                                     },
                                     "otherIgnoredHeight"};
    auto heights = makeCollection();
    layoutHitsCache(heights, &ignoredHeight);
    REPORTER_ASSERT(reporter, layoutHitsCache(heights, &otherIgnoredHeight));

    const CacheProbe probes[] = {
            {[](ParagraphStyle&, TextStyle& t, TextStyle&) { t.setHalfLeading(true); },
             "halfLeading"},
            {[](ParagraphStyle&, TextStyle& t, TextStyle&) { t.setHeightOverride(false); },
             "heightOverride"},
            {[](ParagraphStyle&, TextStyle& t, TextStyle&) {
                 t.setFontEdging(SkFont::Edging::kAlias);
             },
             "edging"},
            {[](ParagraphStyle&, TextStyle& t, TextStyle&) {
                 t.setFontHinting(SkFontHinting::kFull);
             },
             "hinting"},
            {[](ParagraphStyle&, TextStyle& t, TextStyle&) { t.setSubpixel(false); }, "subpixel"},
            {[](ParagraphStyle& s, TextStyle&, TextStyle&) { s.setFakeMissingFontStyles(false); },
             "fakeMissingFontStyles"},
            {[](ParagraphStyle& s, TextStyle&, TextStyle&) { s.setLetterSpacingByCSSSpec(true); },
             "letterSpacingByCSSSpec"},
            {[](ParagraphStyle& s, TextStyle&, TextStyle&) {
                 StrutStyle strut = s.getStrutStyle();
                 strut.setHalfLeading(true);
                 s.setStrutStyle(strut);
             },
             "strutHalfLeading"},
            {[](ParagraphStyle&, TextStyle&, TextStyle& p) { p.setFontSize(80.0f); },
             "placeholderFontSize"},
    };
    for (const CacheProbe& probe : probes) {
        auto fontCollection = makeCollection();
        layoutHitsCache(fontCollection, nullptr);
        REPORTER_ASSERT(reporter, !layoutHitsCache(fontCollection, &probe), "%s", probe.fName);
    }
}

// Toggling the leading distribution on the same text must change the laid out baseline
DEF_TEST(SkParagraph_CachedLayoutFollowsHalfLeading, reporter) {
    auto baselineOf = [](sk_sp<FontCollection> fontCollection, bool halfLeading) {
        TextStyle textStyle;
        textStyle.setFontSize(13.0f);
        textStyle.setHeightOverride(true);
        textStyle.setHeight(22.5f / 13.0f);
        textStyle.setHalfLeading(halfLeading);
        ParagraphStyle paragraphStyle;
        ParagraphBuilderImpl builder(paragraphStyle, fontCollection, get_unicode());
        builder.pushStyle(textStyle);
        builder.addText("Hello");
        builder.pop();
        auto paragraph = builder.Build();
        paragraph->layout(1000.0f);
        return paragraph->getAlphabeticBaseline();
    };
    auto makeCollection = []() {
        auto fontCollection = sk_make_sp<FontCollection>();
        fontCollection->setDefaultFontManager(ToolUtils::TestFontMgr());
        return fontCollection;
    };

    for (bool first : {false, true}) {
        const SkScalar expected = baselineOf(makeCollection(), !first);
        auto shared = makeCollection();
        const SkScalar previous = baselineOf(shared, first);
        REPORTER_ASSERT(reporter, !SkScalarNearlyEqual(previous, expected, EPSILON100));
        REPORTER_ASSERT(reporter,
                        SkScalarNearlyEqual(baselineOf(shared, !first), expected, EPSILON100),
                        "halfLeading %d after %d",
                        !first,
                        first);
    }
}

// A paragraph restored from ParagraphCache must report the same font resolution
DEF_TEST(SkParagraph_CacheRestoresFontResolution, reporter) {
    auto fontCollection = sk_make_sp<FontCollection>();
    fontCollection->setDefaultFontManager(ToolUtils::TestFontMgr());

    bool found = false;
    auto layout = [&]() {
        ParagraphStyle paragraphStyle;
        TextStyle textStyle;
        textStyle.setFontSize(30.0f);
        ParagraphBuilderImpl builder(paragraphStyle, fontCollection, get_unicode());
        builder.pushStyle(textStyle);
        builder.addText("Hello \xE2\xBF\xB0 \xF0\x9F\x98\x80");
        builder.pop();
        auto paragraph = builder.Build();
        found = false;
        fontCollection->getParagraphCache()->setChecker(
                [&found](ParagraphImpl*, const char* event, bool) {
                    found |= strcmp(event, "foundParagraph") == 0;
                });
        paragraph->layout(1000.0f);
        return paragraph;
    };

    auto shaped = layout();
    REPORTER_ASSERT(reporter, !found);
    auto cached = layout();
    REPORTER_ASSERT(reporter, found);
    fontCollection->getParagraphCache()->setChecker([](ParagraphImpl*, const char*, bool) {});

    auto* shapedImpl = static_cast<ParagraphImpl*>(shaped.get());
    auto* cachedImpl = static_cast<ParagraphImpl*>(cached.get());
    REPORTER_ASSERT(reporter,
                    cachedImpl->resolvedFonts().size() == shapedImpl->resolvedFonts().size());
}

UNIX_ONLY_TEST(SkParagraph_MemoryLeak, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)
    fontCollection->setDefaultFontManager(ToolUtils::TestFontMgr());

    std::string text;
    for (size_t i = 0; i < 10; i++) {
        SkPaint paint;
        paint.setAntiAlias(true);
        paint.setColor(SK_ColorBLACK);

        TextStyle textStyle;
        textStyle.setForegroundColor(paint);
        textStyle.setFontFamilies({SkString("Roboto")});

        ParagraphStyle paragraphStyle;
        paragraphStyle.setTextStyle(textStyle);

        ParagraphBuilderImpl builder(paragraphStyle, fontCollection, get_unicode());
        text += "Text ";
        builder.addText(text.c_str());

        auto paragraph = builder.Build();
        paragraph->layout(100);

        //used to add a delay so I can monitor memory usage
        //std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    }
}

// This test does not produce an image
UNIX_ONLY_TEST(SkParagraph_NoCache1, reporter) {

    ParagraphCache cache;
    cache.turnOn(true);

    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>(true);
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)
    // Long arabic text with english spaces
    const char* text =
            "من أسر وإعلان الخاصّة وهولندا،, عل قائمة الضغوط بالمطالبة تلك. الصفحة "
            "من أسر وإعلان الخاصّة وهولندا،, عل قائمة الضغوط بالمطالبة تلك. الصفحة "
            "من أسر وإعلان الخاصّة وهولندا،, عل قائمة الضغوط بالمطالبة تلك. الصفحة "
            "من أسر وإعلان الخاصّة وهولندا،, عل قائمة الضغوط بالمطالبة تلك. الصفحة "
            "من أسر وإعلان الخاصّة وهولندا،, عل قائمة الضغوط بالمطالبة تلك. الصفحة "
            "عل بمباركة التقليدية قام عن. تصفح";

    SkString str;

    ParagraphStyle paragraph_style;
    paragraph_style.setTextDirection(TextDirection::kLtr);
    TextStyle text_style;
    text_style.setFontFamilies({SkString("Ahem")});
    text_style.setFontSize(14);
    text_style.setColor(SK_ColorBLACK);

    auto test = [&](const char* test, const char* text, bool editing) {
        ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());
        //SkDebugf("test %s:\n", test);
        builder.pushStyle(text_style);
        builder.addText(text);
        builder.pop();

        auto cache = fontCollection->getParagraphCache();
        auto countBefore = cache->count();
        auto paragraph = builder.Build();
        paragraph->layout(TestCanvasWidth);
        auto countAfter = cache->count();

        if (test == nullptr) {
            return;
        }

        REPORTER_ASSERT(reporter, (countBefore == countAfter) == editing);
    };

    str.append(text);
    test("Long arabic text", str.c_str(), false);

    str.append("عل");
    test("+2 character at the end", str.c_str(), true);

    str = SkString(text);
    test("-2 characters from the end", str.c_str(), true);

    str.insert(0, "عل");
    test("+2 character at the start", str.c_str(), true);

    test("-2 characters from the start", text, true);

    // Make sure that different strings are not flagged as editing
    test("different strings", "0123456789 0123456789 0123456789 0123456789 0123456789", false);
}

static void performGetRectsForRangeConcurrently(skiatest::Reporter* reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)

    auto const text = std::u16string(42000, 'x');
    ParagraphStyle paragraphStyle;
    TextStyle textStyle;
    textStyle.setFontFamilies({SkString("Roboto")});
    textStyle.setFontSize(14);
    textStyle.setColor(SK_ColorBLACK);
    textStyle.setFontStyle(SkFontStyle(
            SkFontStyle::kMedium_Weight, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant));

    ParagraphBuilderImpl builder(paragraphStyle, fontCollection, get_unicode());
    builder.pushStyle(textStyle);
    builder.addText(text);
    builder.pop();

    auto paragraph = builder.Build();
    paragraph->layout(std::numeric_limits<float>::max());

    RectHeightStyle heightStyle = RectHeightStyle::kMax;
    RectWidthStyle widthStyle = RectWidthStyle::kMax;
    auto t1 = std::thread([&] {
        auto result = paragraph->getRectsForRange(0, 2, heightStyle, widthStyle);
        REPORTER_ASSERT(reporter, !result.empty());
    });
    auto t2 = std::thread([&] {
        auto result = paragraph->getRectsForRange(5, 10, heightStyle, widthStyle);
        REPORTER_ASSERT(reporter, !result.empty());
    });
    t1.join();
    t2.join();
}

UNIX_ONLY_TEST(SkParagraph_GetRectsForRangeConcurrently, reporter) {
    auto const threads_count = 100;
    std::thread threads[threads_count];
    for (auto& thread : threads) {
        thread = std::thread(performGetRectsForRangeConcurrently, reporter);
    }
    for (auto& thread : threads) {
        thread.join();
    }
}

namespace {

constexpr SkScalar kSharedWidth = 200;
constexpr unsigned kWordOffset = 7;
constexpr const char* kLongText = "The quick brown fox jumps over the lazy dog and runs far away";

sk_sp<FontCollection> make_test_fonts() {
    auto fonts = sk_make_sp<FontCollection>();
    fonts->setDefaultFontManager(ToolUtils::TestFontMgr());
    return fonts;
}

std::unique_ptr<Paragraph> make_paragraph(sk_sp<FontCollection> fonts,
                                          const char* text,
                                          size_t maxLines,
                                          SkScalar width,
                                          SkScalar fontSize = 20,
                                          TextAlign align = TextAlign::kLeft) {
    TextStyle textStyle;
    textStyle.setFontSize(fontSize);
    textStyle.setColor(SK_ColorBLACK);
    ParagraphStyle paragraphStyle;
    paragraphStyle.setTextStyle(textStyle);
    paragraphStyle.setTextAlign(align);
    if (maxLines != 0) {
        paragraphStyle.setMaxLines(maxLines);
        paragraphStyle.setEllipsis(u"\u2026");
    }
    ParagraphBuilderImpl builder(paragraphStyle, std::move(fonts), get_unicode());
    builder.pushStyle(textStyle);
    builder.addText(text);
    auto paragraph = builder.Build();
    paragraph->layout(width);
    return paragraph;
}

// Paints into the caller's bitmap so threads reuse one allocation per thread
void draw(Paragraph* paragraph, SkBitmap* bitmap) {
    SkCanvas canvas(*bitmap);
    canvas.clear(SK_ColorWHITE);
    paragraph->paint(&canvas, 0, 0);
}

// Lines whose vertical band in the bitmap has at least one pure red pixel
size_t count_red_lines(const std::vector<LineMetrics>& lines, const SkBitmap& bitmap) {
    size_t redLines = 0;
    for (const LineMetrics& line : lines) {
        int top = std::max(SkScalarFloorToInt(line.fBaseline - line.fAscent), 0);
        int bottom = std::min(SkScalarCeilToInt(line.fBaseline + line.fDescent), bitmap.height());
        bool red = false;
        for (int y = top; y < bottom && !red; ++y) {
            for (int x = 0; x < bitmap.width() && !red; ++x) {
                red = bitmap.getColor(x, y) == SK_ColorRED;
            }
        }
        redLines += red ? 1 : 0;
    }
    return redLines;
}

int visit_glyphs(Paragraph* paragraph) {
    int glyphs = 0;
    paragraph->visit(
            [&](int, const Paragraph::VisitorInfo* info) { glyphs += info ? info->count : 0; });
    return glyphs;
}

// Results of every call the change allows from concurrent readers
struct Snapshot {
    SkBitmap pixels;
    int glyphs = 0;
    SkRange<size_t> word;
    std::vector<SkRect> boxes;
    std::vector<double> lineMetrics;
    int32_t hitPosition = 0;
    int32_t unresolved = 0;
};

void take_snapshot(Paragraph* paragraph, size_t textSize, Snapshot* out) {
    draw(paragraph, &out->pixels);
    out->glyphs = visit_glyphs(paragraph);
    out->word = paragraph->getWordBoundary(kWordOffset);
    out->boxes.clear();
    for (const TextBox& box : paragraph->getRectsForRange(
                 0, textSize, RectHeightStyle::kTight, RectWidthStyle::kTight)) {
        out->boxes.push_back(box.rect);
    }
    for (const TextBox& box : paragraph->getRectsForPlaceholders()) {
        out->boxes.push_back(box.rect);
    }
    std::vector<LineMetrics> lines;
    paragraph->getLineMetrics(lines);
    out->lineMetrics.clear();
    for (const LineMetrics& line : lines) {
        out->lineMetrics.insert(out->lineMetrics.end(),
                                {double(line.fStartIndex),
                                 double(line.fEndIndex),
                                 line.fBaseline,
                                 line.fWidth,
                                 line.fHeight});
    }
    out->hitPosition = paragraph->getGlyphPositionAtCoordinate(kSharedWidth / 2, 10).position;
    out->unresolved = paragraph->unresolvedGlyphs();
}

// Returns the first field that differs, or nullptr
const char* snapshot_diff(const Snapshot& a, const Snapshot& b) {
    if (a.pixels.computeByteSize() != b.pixels.computeByteSize() ||
        memcmp(a.pixels.getPixels(), b.pixels.getPixels(), a.pixels.computeByteSize()) != 0) {
        return "pixels";
    }
    if (a.glyphs != b.glyphs) {
        return "visit glyphs";
    }
    if (!(a.word == b.word)) {
        return "word boundary";
    }
    if (a.boxes != b.boxes) {
        return "boxes";
    }
    if (a.lineMetrics != b.lineMetrics) {
        return "line metrics";
    }
    if (a.hitPosition != b.hitPosition) {
        return "glyph position";
    }
    if (a.unresolved != b.unresolved) {
        return "unresolved glyphs";
    }
    return nullptr;
}

enum class Shape { kOneLine, kManyLines, kEllipsis, kEmpty };

struct SharedCase {
    const char* name;
    const char* text;
    size_t maxLines;
    Shape shape;
    SkScalar width = kSharedWidth;
};

bool has_shape(Paragraph* paragraph, Shape shape) {
    switch (shape) {
        case Shape::kOneLine:
            return paragraph->lineNumber() == 1;
        case Shape::kManyLines:
            return paragraph->lineNumber() > 1;
        case Shape::kEllipsis:
            return paragraph->didExceedMaxLines();
        case Shape::kEmpty:
            return paragraph->getHeight() > 0;
    }
    SkUNREACHABLE;
}

// Drops the lazy text blobs and words so concurrent readers race to rebuild them
void reset_lazy_caches(Paragraph* paragraph, SkScalar width) {
    paragraph->layout(kSharedWidth / 2);
    paragraph->layout(width);
    paragraph->markDirty();
    paragraph->layout(width);
}

// Readers of the shared paragraph, a mutator of its twin (cache hits -> updateTo) and a poller of
// ParagraphCache::count() start together; returns the number of mismatches. Cache hits and empty
// paragraphs add no entries, so the count stays constant
int run_concurrent_round(Paragraph* shared,
                         Paragraph* twin,
                         const SharedCase& c,
                         const Snapshot& reference,
                         ParagraphCache* cache) {
    constexpr int kReaders = 6;
    constexpr int kIterations = 10;
    std::atomic<bool> start{false};
    std::atomic<int> mismatches{0};
    const int cacheCount = cache->count();
    auto check = [&](Paragraph* paragraph, Snapshot* snapshot) {
        take_snapshot(paragraph, strlen(c.text), snapshot);
        mismatches += snapshot_diff(*snapshot, reference) ? 1 : 0;
    };
    auto worker = [&](int role) {
        Snapshot snapshot;
        snapshot.pixels.allocPixels(reference.pixels.info());
        while (!start.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        for (int i = 0; i < kIterations; ++i) {
            if (role == kReaders) {
                twin->markDirty();
                twin->layout(c.width);
                check(twin, &snapshot);
            } else if (role == kReaders + 1) {
                mismatches += cache->count() == cacheCount ? 0 : 1;
            } else {
                shared->layout(c.width);
                check(shared, &snapshot);
            }
        }
    };
    std::array<std::thread, kReaders + 2> threads;
    for (int i = 0; i < kReaders + 2; ++i) {
        threads[i] = std::thread(worker, i);
    }
    start.store(true, std::memory_order_release);
    for (std::thread& thread : threads) {
        thread.join();
    }
    return mismatches.load();
}

}  // namespace

// After layout(w), NaN included, threads may share a paragraph for layout(w), paint(), visit()
// and read-only queries, each getting the single-threaded result while the lazy caches rebuild
DEF_TEST(SkParagraph_SharedParagraphConcurrently, reporter) {
    constexpr std::array<SharedCase, 6> kCases = {{
            {"one line", "Hello world", 0, Shape::kOneLine},
            {"one line, NaN width", "Hello world", 0, Shape::kOneLine, SK_ScalarNaN},
            {"lines", kLongText, 0, Shape::kManyLines},
            {"ellipsis", kLongText, 1, Shape::kEllipsis},
            {"empty", "", 0, Shape::kEmpty},
            {"empty, NaN width", "", 0, Shape::kEmpty, SK_ScalarNaN},
    }};
    constexpr int kRounds = 5;
    sk_sp<FontCollection> fonts = make_test_fonts();
    for (const SharedCase& c : kCases) {
        skiatest::ReporterContext context(reporter, SkString(c.name));
        // Built on its own collection so the shared paragraph starts with empty lazy caches
        auto referenceParagraph = make_paragraph(make_test_fonts(), c.text, c.maxLines, c.width);
        REPORTER_ASSERT(reporter,
                        has_shape(referenceParagraph.get(), c.shape),
                        "lines %zu, height %g",
                        referenceParagraph->lineNumber(),
                        referenceParagraph->getHeight());
        Snapshot reference;
        reference.pixels.allocN32Pixels(
                SkScalarCeilToInt(kSharedWidth),
                std::max(1, SkScalarCeilToInt(referenceParagraph->getHeight())));
        take_snapshot(referenceParagraph.get(), strlen(c.text), &reference);

        auto shared = make_paragraph(fonts, c.text, c.maxLines, c.width);
        auto twin = make_paragraph(fonts, c.text, c.maxLines, c.width);
        for (int round = 0; round < kRounds; ++round) {
            reset_lazy_caches(shared.get(), c.width);
            reset_lazy_caches(twin.get(), c.width);
            int mismatches = run_concurrent_round(
                    shared.get(), twin.get(), c, reference, fonts->getParagraphCache());
            REPORTER_ASSERT(
                    reporter, mismatches == 0, "round %d: %d mismatches", round, mismatches);
        }
    }
}

// Concurrent layout, findTypefaces, and defaultFallback on a shared FontCollection must not race
// when FaceCache and VariationCache grow and rehash across threads
DEF_TEST(SkParagraph_FontCollectionConcurrently, reporter) {
    sk_sp<FontCollection> fontCollection = make_test_fonts();

    constexpr int kThreadCount = 100;
    std::array<SkTypefaceID, kThreadCount> sharedTypefaceIDs = {};
    FontArguments sharedArgs(SkFontArguments().setCollectionIndex(0));
    std::unique_ptr<SkFunctionalExecutor> executor =
            SkFunctionalExecutors::MakeFIFOThreadPool(kThreadCount, false);
    SkTaskGroup tasks(*executor);

    for (int i = 0; i < kThreadCount; ++i) {
        tasks.add([&, i] {
            auto sharedFaces =
                    fontCollection->findTypefaces({SkString("Roboto")}, SkFontStyle(), sharedArgs);
            if (!sharedFaces.empty() && sharedFaces[0]) {
                sharedTypefaceIDs[i] = sharedFaces[0]->uniqueID();
            }

            SkFontArguments skFontArgs = SkFontArguments().setCollectionIndex(i + 1);
            FontArguments fontArgs(skFontArgs);

            ParagraphStyle paragraphStyle;
            TextStyle textStyle;
            textStyle.setFontFamilies({SkString("Roboto")});
            textStyle.setFontSize(14);
            textStyle.setColor(SK_ColorBLACK);
            textStyle.setFontArguments(skFontArgs);

            ParagraphBuilderImpl builder(paragraphStyle, fontCollection, get_unicode());
            builder.pushStyle(textStyle);
            builder.addText(u"Concurrent layout text");
            builder.pop();

            auto paragraph = builder.Build();
            paragraph->layout(300);
            REPORTER_ASSERT(
                    reporter, paragraph->getHeight() > 0, "height %g", paragraph->getHeight());

            fontCollection->findTypefaces({SkString("Roboto")}, SkFontStyle::Bold(), fontArgs);
            fontCollection->defaultFallback(
                    0x276F, {SkString("Roboto")}, SkFontStyle(), SkString("en"), fontArgs);
        });
    }
    tasks.wait();
    REPORTER_ASSERT(reporter, sharedTypefaceIDs[0] != 0);
    for (SkTypefaceID id : sharedTypefaceIDs) {
        REPORTER_ASSERT(reporter, id == sharedTypefaceIDs[0], "%u vs %u", id, sharedTypefaceIDs[0]);
    }
}

// update*Paint() on a laid out and painted paragraph must reach every line on the next paint(),
// with or without layout() at the same width: lines keep the paint in text blobs and flags
DEF_TEST(SkParagraph_UpdatePaintReachesNextPaint, reporter) {
    struct Update {
        const char* name;
        void (*apply)(Paragraph*, size_t textSize);
    };
    constexpr std::array<Update, 2> kUpdates = {{
            {"foreground",
             [](Paragraph* p, size_t textSize) {
                 SkPaint paint;
                 paint.setColor(SK_ColorRED);
                 p->updateForegroundPaint(0, textSize, paint);
             }},
            {"background",
             [](Paragraph* p, size_t textSize) {
                 SkPaint paint;
                 paint.setColor(SK_ColorRED);
                 p->updateBackgroundPaint(0, textSize, paint);
             }},
    }};
    struct Text {
        const char* name;
        const char* text;
        size_t maxLines;
        size_t minLines;
    };
    constexpr std::array<Text, 3> kTexts = {{
            {"one line", "Hello world", 0, 1},
            {"wrapped", kLongText, 0, 2},
            {"ellipsis", kLongText, 2, 2},
    }};
    for (const Update& u : kUpdates) {
        for (const Text& t : kTexts) {
            for (bool relayout : {false, true}) {
                auto paragraph =
                        make_paragraph(make_test_fonts(), t.text, t.maxLines, kSharedWidth);
                SkBitmap bitmap;
                bitmap.allocN32Pixels(SkScalarCeilToInt(kSharedWidth),
                                      SkScalarCeilToInt(paragraph->getHeight()));
                draw(paragraph.get(), &bitmap);
                u.apply(paragraph.get(), strlen(t.text));
                if (relayout) {
                    paragraph->layout(kSharedWidth);
                }
                draw(paragraph.get(), &bitmap);
                std::vector<LineMetrics> lines;
                paragraph->getLineMetrics(lines);
                size_t redLines = count_red_lines(lines, bitmap);
                REPORTER_ASSERT(reporter,
                                lines.size() >= t.minLines,
                                "%s: %zu lines",
                                t.name,
                                lines.size());
                REPORTER_ASSERT(reporter,
                                redLines == lines.size(),
                                "%s, %s, relayout %d: %zu of %zu lines have red pixels",
                                u.name,
                                t.name,
                                relayout,
                                redLines,
                                lines.size());
            }
        }
    }
}

// updateTextAlign() and layout() at the same width on a painted paragraph must paint like a
// paragraph built with that alignment: text blobs keep the line shifts of the old alignment
DEF_TEST(SkParagraph_UpdateTextAlignReachesNextPaint, reporter) {
    struct Text {
        const char* name;
        const char* text;
    };
    constexpr std::array<Text, 2> kTexts = {{
            {"one line", "Hello world"},
            {"wrapped", kLongText},
    }};
    constexpr std::array<TextAlign, 3> kAligns = {
            TextAlign::kRight, TextAlign::kCenter, TextAlign::kJustify};
    for (const Text& t : kTexts) {
        for (TextAlign align : kAligns) {
            auto paragraph = make_paragraph(make_test_fonts(), t.text, 0, kSharedWidth);
            SkBitmap bitmap;
            bitmap.allocN32Pixels(SkScalarCeilToInt(kSharedWidth),
                                  SkScalarCeilToInt(paragraph->getHeight()));
            draw(paragraph.get(), &bitmap);
            paragraph->updateTextAlign(align);
            paragraph->layout(kSharedWidth);
            draw(paragraph.get(), &bitmap);

            auto fresh = make_paragraph(make_test_fonts(), t.text, 0, kSharedWidth, 20, align);
            SkBitmap freshBitmap;
            freshBitmap.allocN32Pixels(bitmap.width(), bitmap.height());
            draw(fresh.get(), &freshBitmap);
            int diffs = 0;
            for (int y = 0; y < bitmap.height(); ++y) {
                for (int x = 0; x < bitmap.width(); ++x) {
                    diffs += *bitmap.getAddr32(x, y) != *freshBitmap.getAddr32(x, y);
                }
            }
            REPORTER_ASSERT(reporter,
                            diffs == 0,
                            "%s, align %d: %d pixels differ",
                            t.name,
                            static_cast<int>(align),
                            diffs);
        }
    }
}

// Lazy words and text blobs must follow a relayout: ParagraphCache::updateTo replaces the words,
// a new width replaces the lines, and an empty paragraph relayouts after a font size change
DEF_TEST(SkParagraph_LazyCachesFollowRelayout, reporter) {
    struct Case {
        const char* name;
        const char* text;
        size_t maxLines;
        void (*mutate)(Paragraph*);
        SkScalar fontSize;
        SkScalar width;
    };
    constexpr std::array<Case, 3> kCases = {{
            {"words after cache hit",
             kLongText,
             0,
             [](Paragraph* p) {
                 p->getWordBoundary(kWordOffset);
                 p->markDirty();
                 p->layout(kSharedWidth);
             },
             20,
             kSharedWidth},
            {"blobs after width change",
             kLongText,
             1,
             [](Paragraph* p) {
                 visit_glyphs(p);
                 p->layout(kSharedWidth / 2);
             },
             20,
             kSharedWidth / 2},
            // Width 0 matches the fOldWidth reset in updateFontSize, so only the empty flag
            // forces the relayout
            {"empty after font size change",
             "",
             0,
             [](Paragraph* p) {
                 p->layout(0);
                 p->updateFontSize(0, 0, 40);
                 p->layout(0);
             },
             40,
             0},
    }};
    sk_sp<FontCollection> fonts = make_test_fonts();
    for (const Case& c : kCases) {
        auto paragraph = make_paragraph(fonts, c.text, c.maxLines, kSharedWidth);
        c.mutate(paragraph.get());
        auto fresh = make_paragraph(make_test_fonts(), c.text, c.maxLines, c.width, c.fontSize);
        SkRange<size_t> word = paragraph->getWordBoundary(kWordOffset);
        SkRange<size_t> freshWord = fresh->getWordBoundary(kWordOffset);
        REPORTER_ASSERT(reporter,
                        word == freshWord,
                        "%s: word [%zu, %zu) vs [%zu, %zu)",
                        c.name,
                        word.start,
                        word.end,
                        freshWord.start,
                        freshWord.end);
        int glyphs = visit_glyphs(paragraph.get());
        int freshGlyphs = visit_glyphs(fresh.get());
        REPORTER_ASSERT(reporter,
                        glyphs == freshGlyphs,
                        "%s: %d vs %d glyphs",
                        c.name,
                        glyphs,
                        freshGlyphs);
        REPORTER_ASSERT(reporter,
                        paragraph->getHeight() == fresh->getHeight(),
                        "%s: height %g vs %g",
                        c.name,
                        paragraph->getHeight(),
                        fresh->getHeight());
    }
}

// Paragraphs that get their shaped runs from ParagraphCache share the glyph data of the runs.
// Justification of one of them must not change the others.
DEF_TEST(SkParagraph_CacheSharedGlyphData, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)
    fontCollection->disableFontFallback();
    // The reference does not use the cache
    sk_sp<ResourceFontCollection> referenceFonts = sk_make_sp<ResourceFontCollection>();
    referenceFonts->disableFontFallback();
    referenceFonts->getParagraphCache()->turnOn(false);

    int found = 0;
    fontCollection->getParagraphCache()->setChecker(
            [&found](ParagraphImpl*, const char* event, bool) {
                found += strcmp(event, "foundParagraph") == 0;
            });

    auto build = [&](sk_sp<FontCollection> fonts, TextAlign align) {
        TextStyle style;
        style.setFontFamilies({SkString("Roboto")});
        style.setFontSize(20);
        style.setColor(SK_ColorBLACK);
        ParagraphStyle paragraphStyle;
        paragraphStyle.setTextStyle(style);
        paragraphStyle.setTextAlign(align);
        ParagraphBuilderImpl builder(paragraphStyle, fonts, get_unicode());
        builder.pushStyle(style);
        builder.addText("The quick brown fox jumps over the lazy dog and runs far away");
        auto paragraph = builder.Build();
        paragraph->layout(200);
        return paragraph;
    };
    auto boxes = [](Paragraph* paragraph) {
        std::vector<SkRect> rects;
        for (auto& box :
             paragraph->getRectsForRange(0, 62, RectHeightStyle::kTight, RectWidthStyle::kTight)) {
            rects.push_back(box.rect);
        }
        return rects;
    };

    auto referenceLeft = boxes(build(referenceFonts, TextAlign::kLeft).get());
    auto referenceJustified = boxes(build(referenceFonts, TextAlign::kJustify).get());
    REPORTER_ASSERT(reporter, referenceLeft != referenceJustified);

    auto justified = build(fontCollection, TextAlign::kJustify);
    REPORTER_ASSERT(reporter, found == 0);
    auto left = build(fontCollection, TextAlign::kLeft);
    REPORTER_ASSERT(reporter, found == 1);
    REPORTER_ASSERT(reporter, boxes(justified.get()) == referenceJustified);
    REPORTER_ASSERT(reporter, boxes(left.get()) == referenceLeft);

    // The runs of the paragraph that was shaped first are gone, the others still have the data
    justified.reset();
    auto again = build(fontCollection, TextAlign::kJustify);
    REPORTER_ASSERT(reporter, found == 2);
    REPORTER_ASSERT(reporter, boxes(again.get()) == referenceJustified);
    REPORTER_ASSERT(reporter, boxes(left.get()) == referenceLeft);
    fontCollection->getParagraphCache()->setChecker([](ParagraphImpl*, const char*, bool) {});
}

// A paragraph with a NaN style value must hit the cache like any other: SkLRUCache finds the
// entry it evicts by key equality, so a key unequal to itself crashed on eviction
DEF_TEST(SkParagraph_CacheKeyWithNaNStyleValue, reporter) {
    struct Styles {
        ParagraphStyle paragraph;
        TextStyle text;
        std::optional<PlaceholderStyle> placeholder;
    };
    struct Case {
        const char* name;
        void (*poison)(Styles&, SkScalar nan);
    };
    const Case kCases[] = {
            {"font size", [](Styles& s, SkScalar nan) { s.text.setFontSize(nan); }},
            {"height",
             [](Styles& s, SkScalar nan) {
                 s.text.setHeightOverride(true);
                 s.text.setHeight(nan);
             }},
            {"letter spacing", [](Styles& s, SkScalar nan) { s.text.setLetterSpacing(nan); }},
            {"word spacing", [](Styles& s, SkScalar nan) { s.text.setWordSpacing(nan); }},
            {"baseline shift", [](Styles& s, SkScalar nan) { s.text.setBaselineShift(nan); }},
            {"font variation",
             [](Styles& s, SkScalar nan) {
                 const SkFontArguments::VariationPosition::Coordinate coordinate = {
                         SkSetFourByteTag('w', 'g', 'h', 't'), nan};
                 s.text.setFontArguments(
                         SkFontArguments().setVariationDesignPosition({&coordinate, 1}));
             }},
            {"strut font size",
             [](Styles& s, SkScalar nan) {
                 StrutStyle strut;
                 strut.setStrutEnabled(true);
                 strut.setFontSize(nan);
                 s.paragraph.setStrutStyle(strut);
             }},
            // StrutStyle::operator== compares the values of a disabled strut too
            {"disabled strut leading",
             [](Styles& s, SkScalar nan) {
                 StrutStyle strut;
                 strut.setLeading(nan);
                 s.paragraph.setStrutStyle(strut);
             }},
            {"placeholder width",
             [](Styles& s, SkScalar nan) {
                 s.placeholder = PlaceholderStyle(nan,
                                                  10,
                                                  PlaceholderAlignment::kBaseline,
                                                  TextBaseline::kAlphabetic,
                                                  0);
             }},
            {"placeholder baseline offset",
             [](Styles& s, SkScalar nan) {
                 s.placeholder = PlaceholderStyle(10,
                                                  10,
                                                  PlaceholderAlignment::kBaseline,
                                                  TextBaseline::kAlphabetic,
                                                  nan);
             }},
    };

    auto fonts = sk_make_sp<FontCollection>();
    auto build = [&](const Styles& styles, const char* text) {
        ParagraphBuilderImpl builder(styles.paragraph, fonts, get_unicode());
        builder.pushStyle(styles.text);
        builder.addText(text);
        if (styles.placeholder) {
            builder.addPlaceholder(*styles.placeholder);
        }
        builder.pop();
        return builder.Build();
    };
    constexpr int kCacheSize = 128;  // ParagraphCache::Cache::kMaxEntries
    for (const Case& c : kCases) {
        skiatest::ReporterContext context(reporter, SkString(c.name));
        ParagraphCache cache;
        Styles poisoned;
        c.poison(poisoned, SK_ScalarNaN);
        auto paragraph = build(poisoned, "text");
        cache.updateParagraph(static_cast<ParagraphImpl*>(paragraph.get()));
        REPORTER_ASSERT(reporter, cache.count() == 1, "got %d entries", cache.count());

        // 0/0 on x86 gives a NaN with the sign bit set, so the bits differ from SK_ScalarNaN
        Styles samePoison;
        c.poison(samePoison, -SK_ScalarNaN);
        auto same = build(samePoison, "text");
        REPORTER_ASSERT(reporter, cache.findParagraph(static_cast<ParagraphImpl*>(same.get())));
        cache.updateParagraph(static_cast<ParagraphImpl*>(same.get()));
        REPORTER_ASSERT(reporter, cache.count() == 1, "got %d entries", cache.count());

        // The poisoned entry is the oldest one, so it is evicted first
        for (int i = 0; i < kCacheSize; ++i) {
            auto filler = build(Styles(), SkStringPrintf("filler %d", i).c_str());
            cache.updateParagraph(static_cast<ParagraphImpl*>(filler.get()));
        }
        REPORTER_ASSERT(reporter, cache.count() == kCacheSize, "got %d entries", cache.count());
    }
}

// FaceCache and VariationCache are hash maps keyed by FontArguments: a NaN axis value must find
// its own entry instead of cloning a new typeface (and adding an entry) on every lookup
UNIX_ONLY_TEST(SkParagraph_FontCollectionCachesNaNVariation, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)
    auto find = [&](SkScalar nan) {
        const SkFontArguments::VariationPosition::Coordinate coordinate = {
                SkSetFourByteTag('w', 'g', 'h', 't'), nan};
        FontArguments args(SkFontArguments().setVariationDesignPosition({&coordinate, 1}));
        return fontCollection->findTypefaces({SkString("Roboto")}, SkFontStyle(), args);
    };
    auto first = find(SK_ScalarNaN);
    // The sign bit gives a NaN with other bits, as 0/0 does on x86
    auto second = find(-SK_ScalarNaN);
    REPORTER_ASSERT(reporter, first.size() == 1, "got %zu typefaces", first.size());
    REPORTER_ASSERT(reporter, second.size() == 1, "got %zu typefaces", second.size());
    if (first.size() != 1 || second.size() != 1) {
        return;
    }
    REPORTER_ASSERT(reporter, first[0]->uniqueID() == second[0]->uniqueID(),
                    "got typefaces %u and %u", first[0]->uniqueID(), second[0]->uniqueID());
}

namespace {
// Lays out text in the base style with one span restyled by styleSpan (no span if empty)
std::unique_ptr<Paragraph> layoutWithSpan(sk_sp<FontCollection> fonts,
                                          const TextStyle& base,
                                          const char* text,
                                          TextRange span,
                                          void (*styleSpan)(TextStyle&)) {
    ParagraphStyle paragraphStyle;
    paragraphStyle.turnHintingOff();
    ParagraphBuilderImpl builder(paragraphStyle, fonts, get_unicode());
    builder.pushStyle(base);
    if (span.empty()) {
        builder.addText(text, strlen(text));
    } else {
        TextStyle spanStyle = base;
        styleSpan(spanStyle);
        builder.addText(text, span.start);
        builder.pushStyle(spanStyle);
        builder.addText(text + span.start, span.width());
        builder.pop();
        builder.addText(text + span.end, strlen(text) - span.end);
    }
    builder.pop();
    auto paragraph = builder.Build();
    paragraph->layout(1000);
    return paragraph;
}

std::vector<SkRect> textBoxes(Paragraph* paragraph, size_t textLength) {
    std::vector<SkRect> rects;
    for (auto& box : paragraph->getRectsForRange(
                 0, textLength, RectHeightStyle::kTight, RectWidthStyle::kTight)) {
        rects.push_back(box.rect);
    }
    return rects;
}

struct SpanChange {
    const char* fName;
    TextRange fFirst;
    TextRange fSecond;
    void (*fStyle)(TextStyle&);
};

// Adds every ParagraphCache hit of fonts to *found
void countCacheHits(const sk_sp<FontCollection>& fonts, int* found) {
    fonts->getParagraphCache()->setChecker([found](ParagraphImpl*, const char* event, bool) {
        *found += strcmp(event, "foundParagraph") == 0;
    });
}

// Lays out "Hello world" with the first span of change and then with its second span in a fresh
// font collection; returns how many of the two layouts hit ParagraphCache
int cacheHits(const SpanChange& change) {
    TextStyle base;
    base.setFontFamilies({SkString("Roboto")});
    base.setFontSize(20);
    base.setColor(SK_ColorBLACK);
    const char* text = "Hello world";
    int found = 0;
    auto fonts = sk_make_sp<ResourceFontCollection>();
    fonts->disableFontFallback();
    countCacheHits(fonts, &found);
    layoutWithSpan(fonts, base, text, change.fFirst, change.fStyle);
    layoutWithSpan(fonts, base, text, change.fSecond, change.fStyle);
    return found;
}
}  // namespace

// flutter#197244: a paragraph that differs from a cached one only in the ranges of paint-only
// styles (background, color, decoration, shadow) must hit ParagraphCache and not be shaped again
UNIX_ONLY_TEST(SkParagraph_CacheHitsWhenOnlyPaintRangesChange, reporter) {
    const SpanChange kCases[] = {
            {"background moves",
             {0, 5},
             {6, 11},
             [](TextStyle& s) { s.setBackgroundColor(SkPaint(SkColors::kYellow)); }},
            {"background added",
             EMPTY_RANGE,
             {3, 8},
             [](TextStyle& s) { s.setBackgroundColor(SkPaint(SkColors::kYellow)); }},
            {"color moves", {0, 5}, {6, 11}, [](TextStyle& s) { s.setColor(SK_ColorRED); }},
            {"decoration added",
             EMPTY_RANGE,
             {6, 11},
             [](TextStyle& s) { s.setDecoration(TextDecoration::kUnderline); }},
            {"shadow added",
             EMPTY_RANGE,
             {0, 5},
             [](TextStyle& s) { s.addShadow(TextShadow(SK_ColorRED, {1, 1}, 1)); }},
    };
    SKIP_IF_FONTS_NOT_FOUND(reporter, sk_make_sp<ResourceFontCollection>())
    for (const SpanChange& c : kCases) {
        skiatest::ReporterContext context(reporter, SkString(c.fName));
        int found = cacheHits(c);
        REPORTER_ASSERT(reporter, found == 1, "got %d cache hits", found);
    }
}

// flutter#197244: styles that change shaping or spacing on a range must still miss
// ParagraphCache
UNIX_ONLY_TEST(SkParagraph_CacheMissesWhenShapingRangesChange, reporter) {
    const SpanChange kCases[] = {
            {"font size", EMPTY_RANGE, {6, 11}, [](TextStyle& s) { s.setFontSize(30); }},
            {"letter spacing", EMPTY_RANGE, {6, 11}, [](TextStyle& s) { s.setLetterSpacing(4); }},
            // Starts at the space so the spacing applies, next to a block without it
            {"word spacing", EMPTY_RANGE, {5, 11}, [](TextStyle& s) { s.setWordSpacing(4); }},
            {"font feature",
             EMPTY_RANGE,
             {6, 11},
             [](TextStyle& s) { s.addFontFeature(SkString("liga"), 0); }},
    };
    SKIP_IF_FONTS_NOT_FOUND(reporter, sk_make_sp<ResourceFontCollection>())
    for (const SpanChange& c : kCases) {
        skiatest::ReporterContext context(reporter, SkString(c.fName));
        int found = cacheHits(c);
        REPORTER_ASSERT(reporter, found == 0, "got %d cache hits", found);
    }
}

// flutter#197244: a paint-only range must not move glyphs: letter-spaced text gets the same
// boxes with or without a background span, fresh or from a cache filled by the other variant
UNIX_ONLY_TEST(SkParagraph_PaintOnlyRangeKeepsLetterSpacedLayout, reporter) {
    struct Script {
        const char* fName;
        const char* fText;
        const char* fFamily;
    };
    const Script kScripts[] = {
            {"latin", "Hello world", "Roboto"},
            // Cursive scripts get no letter spacing between glyphs, only the half spacing shift
            {"arabic",
             "\xD8\xB3\xD9\x84\xD8\xA7\xD9\x85 \xD8\xB9\xD9\x84\xD9\x8A\xD9\x83\xD9\x85",
             "Noto Naskh Arabic"},
            // Non-cursive RTL; without spaces the Roboto .notdef glyphs stay one Hebrew run
            {"hebrew", "\u05D0\u05D1\u05D2\u05D3\u05D4\u05D5", "Roboto"},
    };
    auto background = [](TextStyle& s) { s.setBackgroundColor(SkPaint(SkColors::kYellow)); };
    for (const Script& script : kScripts) {
        skiatest::ReporterContext context(reporter, SkString(script.fName));
        int found = 0;
        auto fonts = sk_make_sp<ResourceFontCollection>();
        SKIP_IF_FONTS_NOT_FOUND(reporter, fonts)
        fonts->disableFontFallback();
        countCacheHits(fonts, &found);
        auto reference = sk_make_sp<ResourceFontCollection>();
        reference->disableFontFallback();
        reference->getParagraphCache()->turnOn(false);

        TextStyle base;
        base.setFontFamilies({SkString(script.fFamily)});
        base.setFontSize(20);
        base.setColor(SK_ColorBLACK);
        base.setLetterSpacing(4);
        const size_t length = strlen(script.fText);
        const TextRange span = {0, length / 2};

        auto plain = textBoxes(
                layoutWithSpan(reference, base, script.fText, EMPTY_RANGE, background).get(),
                length);
        auto spanned = textBoxes(
                layoutWithSpan(reference, base, script.fText, span, background).get(), length);
        REPORTER_ASSERT(reporter, !plain.empty());
        REPORTER_ASSERT(reporter,
                        plain == spanned,
                        "left %g vs %g",
                        plain.empty() ? 0.0f : plain[0].fLeft,
                        spanned.empty() ? 0.0f : spanned[0].fLeft);

        // Either order of filling the cache must give the fresh layout, from a cache hit
        auto cachedPlain = layoutWithSpan(fonts, base, script.fText, EMPTY_RANGE, background);
        auto cachedSpanned = layoutWithSpan(fonts, base, script.fText, span, background);
        REPORTER_ASSERT(reporter, found == 1, "got %d cache hits", found);
        REPORTER_ASSERT(reporter, textBoxes(cachedSpanned.get(), length) == spanned);
        fonts->getParagraphCache()->reset();
        cachedSpanned = layoutWithSpan(fonts, base, script.fText, span, background);
        cachedPlain = layoutWithSpan(fonts, base, script.fText, EMPTY_RANGE, background);
        REPORTER_ASSERT(reporter, found == 2, "got %d cache hits", found);
        REPORTER_ASSERT(reporter, textBoxes(cachedPlain.get(), length) == plain);
    }
}
