/*
 * Copyright 2026 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */
#include "include/core/SkBitmap.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkFontMgr.h"
#include "include/core/SkFontStyle.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPath.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkScalar.h"
#include "include/core/SkString.h"
#include "include/core/SkTypes.h"
#include "modules/skparagraph/include/DartTypes.h"
#include "modules/skparagraph/include/FontCollection.h"
#include "modules/skparagraph/include/Paragraph.h"
#include "modules/skparagraph/include/ParagraphStyle.h"
#include "modules/skparagraph/include/TextStyle.h"
#include "modules/skparagraph/include/TypefaceFontProvider.h"
#include "modules/skparagraph/src/ParagraphBuilderImpl.h"
#include "modules/skparagraph/src/ParagraphImpl.h"
#include "modules/skparagraph/src/Run.h"
#include "modules/skparagraph/src/TextLine.h"
#include "modules/skparagraph/tests/SkParagraphTestUtils.h"
#include "src/core/SkUTF.h"
#include "tests/Test.h"
#include "tools/Resources.h"
#include "tools/fonts/FontToolUtils.h"

#include <string.h>
#include <array>
#include <string>
#include <utility>
#include <vector>

using namespace skia::textlayout;
using namespace skia::textlayout::test;

UNIX_ONLY_TEST(SkParagraph_LeadingSpaceRTL, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>(true);
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)
    TestCanvas canvas("SkParagraph_LeadingSpaceRTL.png");

    const char* text = " leading space";
    const size_t len = strlen(text);

    ParagraphStyle paragraph_style;
    paragraph_style.setMaxLines(14);
    paragraph_style.setTextAlign(TextAlign::kJustify);
    paragraph_style.setTextDirection(TextDirection::kRtl);
    paragraph_style.turnHintingOff();
    ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());

    TextStyle text_style;
    text_style.setFontFamilies({SkString("Ahem")});
    text_style.setFontSize(26);
    text_style.setColor(SK_ColorBLACK);
    builder.pushStyle(text_style);
    builder.addText(text, len);
    builder.pop();

    auto paragraph = builder.Build();
    paragraph->layout(TestCanvasWidth - 100);
    paragraph->paint(canvas.get(), 0, 0);

    SkPaint paint;
    paint.setStyle(SkPaint::kStroke_Style);
    paint.setAntiAlias(true);
    paint.setStrokeWidth(1);

    // Tests for GetRectsForRange()
    RectHeightStyle rect_height_style = RectHeightStyle::kMax;
    RectWidthStyle rect_width_style = RectWidthStyle::kTight;
    paint.setColor(SK_ColorRED);
    auto boxes = paragraph->getRectsForRange(0, 100, rect_height_style, rect_width_style);
    for (size_t i = 0; i < boxes.size(); ++i) {
        canvas.get()->drawRect(boxes[i].rect, paint);
    }
    REPORTER_ASSERT(reporter, boxes.size() == 2ull);
}

// Checked: disabled for TxtLib
UNIX_ONLY_TEST(SkParagraph_ArabicParagraph, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)
    TestCanvas canvas("SkParagraph_ArabicParagraph.png");
    const char* text =
            "من أسر وإعلان الخاصّة وهولندا،, عل قائمة الضغوط بالمطالبة تلك. الصفحة "
            "بمباركة التقليدية قام عن. تصفح";
    const size_t len = strlen(text);

    ParagraphStyle paragraph_style;
    paragraph_style.setMaxLines(14);
    paragraph_style.setTextAlign(TextAlign::kJustify);
    paragraph_style.turnHintingOff();
    ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());

    auto decoration = (TextDecoration)(TextDecoration::kUnderline | TextDecoration::kOverline |
                                       TextDecoration::kLineThrough);

    TextStyle text_style;
    text_style.setFontFamilies({SkString("Katibeh")});
    text_style.setFontSize(35);
    text_style.setColor(SK_ColorBLACK);
    text_style.setLetterSpacing(2);
    text_style.setDecoration(decoration);
    text_style.setDecorationColor(SK_ColorBLACK);
    text_style.setDecorationStyle(TextDecorationStyle::kSolid);
    builder.pushStyle(text_style);
    builder.addText(text, len);
    builder.pop();

    auto paragraph = builder.Build();
    paragraph->layout(TestCanvasWidth - 100);
    paragraph->paint(canvas.get(), 0, 0);

    REPORTER_ASSERT(reporter, paragraph->unresolvedGlyphs() == 0);

    auto impl = static_cast<ParagraphImpl*>(paragraph.get());

    REPORTER_ASSERT(reporter, impl->runs().size() == 1);
    REPORTER_ASSERT(reporter, impl->lines().size() == 2);
    REPORTER_ASSERT(reporter, impl->styles().size() == 1);
    if (impl->styles().size() >= 1) {
        REPORTER_ASSERT(reporter, impl->styles()[0].fStyle.equals(text_style));
    }
}

// Checked DIFF+
// This test shows now 2 boxes for [36:40) range:
// [36:38) for arabic text and [38:39) for the last space
// that has default paragraph direction (LTR) and is placed at the end of the paragraph
UNIX_ONLY_TEST(SkParagraph_ArabicRectsLTRLeftAlignParagraph, reporter) {

    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)
    TestCanvas canvas("SkParagraph_ArabicRectsLTRLeftAlignParagraph.png");
    const char* text = "Helloبمباركة التقليدية قام عن. تصفح يد ";
    const size_t len = strlen(text);

    ParagraphStyle paragraph_style;
    paragraph_style.turnHintingOff();
    paragraph_style.setMaxLines(14);
    paragraph_style.setTextAlign(TextAlign::kLeft);
    paragraph_style.setTextDirection(TextDirection::kLtr);
    ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());

    TextStyle text_style;
    text_style.setFontFamilies({SkString("Noto Naskh Arabic")});
    text_style.setFontSize(26);
    text_style.setWordSpacing(5);
    text_style.setColor(SK_ColorBLACK);
    text_style.setDecoration(TextDecoration::kUnderline);
    text_style.setDecorationColor(SK_ColorBLACK);
    builder.pushStyle(text_style);
    builder.addText(text, len);
    builder.pop();

    auto paragraph = builder.Build();
    paragraph->layout(TestCanvasWidth - 100);

    auto impl = static_cast<ParagraphImpl*>(paragraph.get());
    REPORTER_ASSERT(reporter, impl->runs().size() == 3);

    paragraph->paint(canvas.get(), 0, 0);

    RectHeightStyle rect_height_style = RectHeightStyle::kMax;
    RectWidthStyle rect_width_style = RectWidthStyle::kTight;
    // There are 39 codepoints: [0:39); asking for [36:40) would give the same as for [36:39)
    std::vector<TextBox> boxes =
            paragraph->getRectsForRange(36, 40, rect_height_style, rect_width_style);
    canvas.drawRects(SK_ColorRED, boxes);

    REPORTER_ASSERT(reporter, boxes.size() == 2ull);
    if (boxes.size() >= 2) {
        REPORTER_ASSERT(
                reporter,
                SkScalarNearlyEqual(boxes[0].rect.left(), 65.65f, EPSILON100));  // DIFF: 89.40625
        REPORTER_ASSERT(reporter, SkScalarNearlyEqual(boxes[0].rect.top(), -0.27f, EPSILON100));
        REPORTER_ASSERT(
                reporter,
                SkScalarNearlyEqual(boxes[0].rect.right(), 86.89f, EPSILON100));  // DIFF: 121.87891
        REPORTER_ASSERT(reporter, SkScalarNearlyEqual(boxes[0].rect.bottom(), 44.0f, EPSILON100));
    }
}

// Checked DIFF+
UNIX_ONLY_TEST(SkParagraph_ArabicRectsLTRRightAlignParagraph, reporter) {

    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)
    TestCanvas canvas("SkParagraph_ArabicRectsLTRRightAlignParagraph.png");
    const char* text = "Helloبمباركة التقليدية قام عن. تصفح يد ";
    const size_t len = strlen(text);

    ParagraphStyle paragraph_style;
    paragraph_style.turnHintingOff();
    paragraph_style.setMaxLines(14);
    paragraph_style.setTextAlign(TextAlign::kRight);
    paragraph_style.setTextDirection(TextDirection::kLtr);
    ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());

    TextStyle text_style;
    text_style.setFontFamilies({SkString("Noto Naskh Arabic")});
    text_style.setFontSize(26);
    text_style.setWordSpacing(5);
    text_style.setColor(SK_ColorBLACK);
    text_style.setDecoration(TextDecoration::kUnderline);
    text_style.setDecorationColor(SK_ColorBLACK);
    builder.pushStyle(text_style);
    builder.addText(text, len);
    builder.pop();

    auto paragraph = builder.Build();
    paragraph->layout(TestCanvasWidth - 100);

    auto impl = static_cast<ParagraphImpl*>(paragraph.get());
    REPORTER_ASSERT(reporter, impl->runs().size() == 3);

    paragraph->paint(canvas.get(), 0, 0);

    RectHeightStyle rect_height_style = RectHeightStyle::kMax;
    RectWidthStyle rect_width_style = RectWidthStyle::kTight;
    std::vector<TextBox> boxes =
            paragraph->getRectsForRange(36, 40, rect_height_style, rect_width_style);
    canvas.drawRects(SK_ColorRED, boxes);

    REPORTER_ASSERT(reporter, boxes.size() == 2ull);  // DIFF
    if (boxes.size() >= 2) {
        REPORTER_ASSERT(reporter,
                        SkScalarNearlyEqual(boxes[0].rect.left(), 561.1f, EPSILON100));  // DIFF
        REPORTER_ASSERT(reporter, SkScalarNearlyEqual(boxes[0].rect.top(), -0.27f, EPSILON100));
        REPORTER_ASSERT(reporter,
                        SkScalarNearlyEqual(boxes[0].rect.right(), 582.34f, EPSILON100));  // DIFF
        REPORTER_ASSERT(reporter, SkScalarNearlyEqual(boxes[0].rect.bottom(), 44, EPSILON100));
    }
}

UNIX_ONLY_TEST(SkParagraph_Bidi1, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)
    fontCollection->setDefaultFontManager(ToolUtils::TestFontMgr());
    fontCollection->enableFontFallback();
    TestCanvas canvas("SkParagraph_Bidi1.png");

    std::u16string abc = u"\u202Dabc";
    std::u16string DEF = u"\u202EDEF";
    std::u16string ghi = u"\u202Dghi";
    std::u16string JKL = u"\u202EJKL";
    std::u16string mno = u"\u202Dmno";

    std::u16string abcDEFghiJKLmno = u"\u202Dabc\u202EDEF\u202Dghi\u202EJKL\u202Dmno";

    ParagraphStyle paragraph_style;
    ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());

    TextStyle text_style;
    text_style.setFontFamilies({SkString("sans-serif")});
    text_style.setFontSize(40);

    text_style.setColor(SK_ColorCYAN);
    text_style.setFontStyle(SkFontStyle(
            SkFontStyle::kThin_Weight, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant));
    builder.pushStyle(text_style);
    builder.addText(abc);

    text_style.setColor(SK_ColorGREEN);
    text_style.setFontStyle(SkFontStyle(
            SkFontStyle::kLight_Weight, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant));
    builder.pushStyle(text_style);
    builder.addText(DEF);

    text_style.setColor(SK_ColorYELLOW);
    text_style.setFontStyle(SkFontStyle(
            SkFontStyle::kNormal_Weight, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant));
    builder.pushStyle(text_style);
    builder.addText(ghi);

    text_style.setColor(SK_ColorMAGENTA);
    text_style.setFontStyle(SkFontStyle(
            SkFontStyle::kMedium_Weight, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant));
    builder.pushStyle(text_style);
    builder.addText(JKL);

    text_style.setColor(SK_ColorBLUE);
    text_style.setFontStyle(SkFontStyle(
            SkFontStyle::kBlack_Weight, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant));
    builder.pushStyle(text_style);
    builder.addText(mno);

    auto paragraph = builder.Build();
    paragraph->layout(400);
    paragraph->paint(canvas.get(), 0, 0);
}

UNIX_ONLY_TEST(SkParagraph_Bidi2, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)
    fontCollection->setDefaultFontManager(ToolUtils::TestFontMgr());
    fontCollection->enableFontFallback();
    TestCanvas canvas("SkParagraph_Bidi2.png");

    std::u16string abcD = u"\u202Dabc\u202ED";
    std::u16string EFgh = u"EF\u202Dgh";
    std::u16string iJKLmno = u"i\u202EJKL\u202Dmno";

    std::u16string abcDEFghiJKLmno = u"\u202Dabc\u202EDEF\u202Dghi\u202EJKL\u202Dmno";

    ParagraphStyle paragraph_style;
    TextStyle text_style;
    text_style.setFontFamilies({SkString("sans-serif")});
    text_style.setFontSize(40);
    text_style.setColor(SK_ColorBLACK);
    {
        ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());
        builder.pushStyle(text_style);
        builder.addText(abcD);
        builder.pushStyle(text_style);
        builder.addText(EFgh);
        builder.pushStyle(text_style);
        builder.addText(iJKLmno);
        auto paragraph = builder.Build();
        paragraph->layout(360);
        paragraph->paint(canvas.get(), 0, 0);
    }
    canvas.get()->translate(0, 400);
    {
        ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());
        builder.pushStyle(text_style);
        builder.addText(abcDEFghiJKLmno);
        auto paragraph = builder.Build();
        paragraph->layout(360);
        paragraph->paint(canvas.get(), 0, 0);
    }
}

UNIX_ONLY_TEST(SkParagraph_FontResolutionInRTL, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>(true);
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)
    TestCanvas canvas("SkParagraph_FontResolutionInRTL.png");
    const char* text = " אאא בּבּבּבּ אאאא בּבּ אאא בּבּבּ אאאאא בּבּבּבּ אאאא בּבּבּבּבּ ";
    const size_t len = strlen(text);

    ParagraphStyle paragraph_style;
    paragraph_style.setMaxLines(14);
    paragraph_style.setTextAlign(TextAlign::kRight);
    paragraph_style.setTextDirection(TextDirection::kRtl);
    paragraph_style.turnHintingOff();
    ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());

    TextStyle text_style;
    text_style.setFontFamilies({SkString("Ahem")});
    text_style.setFontSize(26);
    text_style.setColor(SK_ColorBLACK);
    builder.pushStyle(text_style);
    builder.addText(text, len);
    builder.pop();

    auto paragraph = builder.Build();
    paragraph->layout(TestCanvasWidth);
    paragraph->paint(canvas.get(), 0, 0);

    auto impl = static_cast<ParagraphImpl*>(paragraph.get());
    REPORTER_ASSERT(reporter, impl->runs().size() == (10 + 11));
}

UNIX_ONLY_TEST(SkParagraph_FontResolutionInLTR, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>(true);
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)
    TestCanvas canvas("SkParagraph_FontResolutionInLTR.png");
    auto text = u"abc \u01A2 \u01A2 def";

    ParagraphStyle paragraph_style;
    paragraph_style.setMaxLines(14);
    paragraph_style.turnHintingOff();
    ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());

    TextStyle text_style;
    text_style.setFontFamilies({SkString("Roboto")});
    text_style.setFontSize(26);
    text_style.setColor(SK_ColorBLACK);
    builder.pushStyle(text_style);
    builder.addText(text);
    builder.pop();

    auto paragraph = builder.Build();
    paragraph->layout(TestCanvasWidth);
    paragraph->paint(canvas.get(), 0, 0);

    auto impl = static_cast<ParagraphImpl*>(paragraph.get());
    REPORTER_ASSERT(reporter, impl->runs().size() == 5);
    if (impl->runs().size() >= 5) {
        REPORTER_ASSERT(reporter, impl->runs()[0].textRange().width() == 4);  // "abc "
        REPORTER_ASSERT(reporter, impl->runs()[1].textRange().width() == 2);  // "{unresolved}"
        REPORTER_ASSERT(reporter, impl->runs()[2].textRange().width() == 1);  // " "
        REPORTER_ASSERT(reporter, impl->runs()[3].textRange().width() == 2);  // "{unresolved}"
        REPORTER_ASSERT(reporter, impl->runs()[4].textRange().width() == 4);  // " def"
    }
}

UNIX_ONLY_TEST(SkParagraph_RTL_With_Styles, reporter) {

    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)

    TestCanvas canvas("SkParagraph_RTL_With_Styles.png");

    SkPaint whiteSpaces;
    whiteSpaces.setColor(SK_ColorLTGRAY);

    SkPaint breakingSpace;
    breakingSpace.setColor(SK_ColorYELLOW);

    SkPaint text;
    text.setColor(SK_ColorWHITE);

    const char* arabic = "قففغغغغقففغغغغقففغغغ";

    ParagraphStyle paragraph_style;
    paragraph_style.setTextAlign(TextAlign::kRight);
    TextStyle text_style;
    text_style.setColor(SK_ColorBLACK);
    text_style.setFontFamilies({SkString("Roboto")});

    paragraph_style.setTextDirection(TextDirection::kRtl);
    paragraph_style.setTextAlign(TextAlign::kRight);
    text_style.setFontSize(20);
    ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());
    text_style.setBackgroundColor(whiteSpaces);
    builder.pushStyle(text_style);
    builder.addText("   ");
    text_style.setBackgroundColor(text);
    builder.pushStyle(text_style);
    builder.addText(arabic);

    auto paragraph = builder.Build();
    paragraph->layout(300);
    paragraph->paint(canvas.get(), 0, 0);
}

UNIX_ONLY_TEST(SkParagraph_RTLGlyphPositions, reporter) {

    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)

    TestCanvas canvas("SkParagraph_RTLGlyphPositions.png");
    ParagraphStyle paragraph_style;
    paragraph_style.setTextDirection(TextDirection::kRtl);
    ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());
    TextStyle text_style;
    text_style.setFontFamilies({SkString("Roboto")});
    text_style.setFontSize(20);
    text_style.setColor(SK_ColorBLACK);
    builder.pushStyle(text_style);
    builder.addText("אאאא");
    builder.pop();
    auto paragraph = builder.Build();
    paragraph->layout(500);
    paragraph->paint(canvas.get(), 0, 0);

    std::vector<std::pair<SkScalar, PositionWithAffinity>> checks = {
            std::make_pair(550, PositionWithAffinity(0, Affinity::kDownstream)),
            std::make_pair(500, PositionWithAffinity(0, Affinity::kDownstream)),
            std::make_pair(494, PositionWithAffinity(1, Affinity::kUpstream)),
            std::make_pair(488, PositionWithAffinity(1, Affinity::kDownstream)),
            std::make_pair(485, PositionWithAffinity(2, Affinity::kUpstream)),
            std::make_pair(480, PositionWithAffinity(2, Affinity::kDownstream)),
            std::make_pair(475, PositionWithAffinity(3, Affinity::kUpstream)),
            std::make_pair(471, PositionWithAffinity(3, Affinity::kDownstream)),
            std::make_pair(467, PositionWithAffinity(4, Affinity::kUpstream)),
            std::make_pair(0, PositionWithAffinity(4, Affinity::kUpstream)),
    };

    for (auto check : checks) {
        auto pos = paragraph->getGlyphPositionAtCoordinate(check.first, 0);
        REPORTER_ASSERT(reporter, pos.affinity == check.second.affinity);
        REPORTER_ASSERT(reporter, pos.position == check.second.position);
    }
}

UNIX_ONLY_TEST(SkParagraph_LTRGlyphPositionsForTrailingSpaces, reporter) {

    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)

    TestCanvas canvas("SkParagraph_LTRGlyphPositionsForTrailingSpaces.png");

    ParagraphStyle paragraph_style;
    TextStyle text_style;
    text_style.setFontFamilies({SkString("Ahem")});
    text_style.setFontSize(10);
    text_style.setColor(SK_ColorBLACK);

    auto test = [&](const char* text) {
        auto str = straight(text);
        ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());
        builder.pushStyle(text_style);
        builder.addText(str);
        builder.pop();
        SkPaint gray;
        gray.setColor(SK_ColorGRAY);
        auto paragraph = builder.Build();
        paragraph->layout(100);
        canvas.get()->translate(0, 20);
        canvas.get()->drawRect(
                SkRect::MakeXYWH(0, 0, paragraph->getMaxIntrinsicWidth(), paragraph->getHeight()),
                gray);
        paragraph->paint(canvas.get(), 0, 0);
        canvas.get()->translate(0, paragraph->getHeight());

        for (size_t i = 0; i < str.size(); ++i) {
            auto res = paragraph->getGlyphPositionAtCoordinate(i * 10, 2);
            // There is a hidden codepoint at the beginning (to make it symmetric to RTL)
            REPORTER_ASSERT(reporter, res.position == SkToInt(i) + (i > 0 ? 1 : 0));
            // The ending looks slightly different...
            REPORTER_ASSERT(
                    reporter,
                    res.affinity == (res.position == SkToInt(str.size()) ? Affinity::kUpstream
                                                                         : Affinity::kDownstream));
        }
    };

    test("    ");
    test("hello               ");
}

UNIX_ONLY_TEST(SkParagraph_RTLGlyphPositionsForTrailingSpaces, reporter) {

    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)

    TestCanvas canvas("SkParagraph_RTLGlyphPositionsForTrailingSpaces.png");

    ParagraphStyle paragraph_style;
    paragraph_style.setTextDirection(TextDirection::kRtl);
    paragraph_style.setTextAlign(TextAlign::kRight);
    TextStyle text_style;
    text_style.setFontFamilies({SkString("Ahem")});
    text_style.setFontSize(10);
    text_style.setColor(SK_ColorBLACK);
    canvas.get()->translate(200, 0);

    auto test = [&](const char* text, int whitespaces) {
        auto str = mirror(text);
        ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());
        builder.pushStyle(text_style);
        builder.addText(str);
        builder.pop();
        SkPaint gray;
        gray.setColor(SK_ColorGRAY);
        auto paragraph = builder.Build();
        paragraph->layout(100);
        canvas.get()->translate(0, 20);
        auto res = paragraph->getRectsForRange(
                0, str.size(), RectHeightStyle::kTight, RectWidthStyle::kTight);
        bool even = true;
        for (auto& r : res) {
            if (even) {
                gray.setColor(SK_ColorGRAY);
            } else {
                gray.setColor(SK_ColorLTGRAY);
            }
            even = !even;
            canvas.get()->drawRect(r.rect, gray);
        }
        gray.setColor(SK_ColorRED);
        canvas.get()->drawRect(SkRect::MakeXYWH(0, 0, 1, paragraph->getHeight()), gray);
        paragraph->paint(canvas.get(), 0, 0);
        canvas.get()->translate(0, paragraph->getHeight());

        for (int i = 0; i < SkToInt(str.size()); ++i) {
            // Additional 1.0f to make sure the offset is not too close to the
            // edge of glyphs.
            auto pointX = (whitespaces + i) * 10.0f + 1.0f;
            auto pos = paragraph->getGlyphPositionAtCoordinate(pointX, 2);
            // At the beginning there is a control codepoint that makes the string RTL
            REPORTER_ASSERT(
                    reporter,
                    (pos.position + i) ==
                            SkToInt(str.size()) - (pos.affinity == Affinity::kDownstream ? 1 : 0));
        }
    };

    test("    ", 6);
    test("               hello", -10);
}

UNIX_ONLY_TEST(SkParagraph_RTLFollowedByLTR, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)

    TestCanvas canvas("SkParagraph_RTLFollowedByLTR.png");
    canvas.get()->translate(100, 100);

    TextStyle text_style;
    text_style.setFontFamilies({SkString("Ahem")});
    text_style.setFontSize(10);
    text_style.setColor(SK_ColorBLACK);

    ParagraphStyle paragraph_style;
    paragraph_style.setTextStyle(text_style);
    paragraph_style.setTextDirection(TextDirection::kLtr);
    ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());
    builder.pushStyle(text_style);
    builder.addText(u"\u05D0\u05D0\u05D0ABC");
    auto paragraph = builder.Build();
    paragraph->layout(100);
    paragraph->paint(canvas.get(), 0, 0);

    auto boxes = paragraph->getRectsForRange(
            0, paragraph->getMaxWidth(), RectHeightStyle::kTight, RectWidthStyle::kTight);
    REPORTER_ASSERT(reporter, boxes.size() == 2);
    REPORTER_ASSERT(
            reporter,
            boxes[0].direction == TextDirection::kRtl && boxes[1].direction == TextDirection::kLtr);
    REPORTER_ASSERT(reporter, SkScalarNearlyEqual(boxes[0].rect.fLeft, 0.0f));
    REPORTER_ASSERT(reporter, SkScalarNearlyEqual(boxes[0].rect.fRight, boxes[1].rect.fLeft));
    REPORTER_ASSERT(reporter,
                    SkScalarNearlyEqual(boxes[1].rect.fRight, paragraph->getMaxIntrinsicWidth()));

    std::vector<std::pair<SkScalar, PositionWithAffinity>> checks = {
            std::make_pair(-10, PositionWithAffinity(3, Affinity::kUpstream)),
            std::make_pair(0, PositionWithAffinity(3, Affinity::kUpstream)),
            std::make_pair(5, PositionWithAffinity(2, Affinity::kDownstream)),
            std::make_pair(10, PositionWithAffinity(2, Affinity::kUpstream)),
            std::make_pair(15, PositionWithAffinity(1, Affinity::kDownstream)),
            std::make_pair(20, PositionWithAffinity(1, Affinity::kUpstream)),
            std::make_pair(25, PositionWithAffinity(0, Affinity::kDownstream)),
            std::make_pair(30, PositionWithAffinity(3, Affinity::kDownstream)),
            std::make_pair(35, PositionWithAffinity(4, Affinity::kUpstream)),
            std::make_pair(40, PositionWithAffinity(4, Affinity::kDownstream)),
            std::make_pair(45, PositionWithAffinity(5, Affinity::kUpstream)),
            std::make_pair(50, PositionWithAffinity(5, Affinity::kDownstream)),
            std::make_pair(55, PositionWithAffinity(6, Affinity::kUpstream)),
            std::make_pair(60, PositionWithAffinity(6, Affinity::kUpstream)),
    };

    for (auto check : checks) {
        auto pos = paragraph->getGlyphPositionAtCoordinate(check.first, 0);
        REPORTER_ASSERT(reporter, pos.affinity == check.second.affinity);
        REPORTER_ASSERT(reporter, pos.position == check.second.position);
    }
}

UNIX_ONLY_TEST(SkParagraph_NonMonotonicGlyphsLTR, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)
    NEED_SYSTEM_FONTS(fontCollection)

    TestCanvas canvas("SkParagraph_NonMonotonicGlyphsLTR.png");
    std::u16string text =
            u"\u0068\u0301\u0350\u0312\u0357\u030C\u0369\u0305\u036C\u0304\u0310\u033F\u0366\u0350"
            u" ";
    /*
            u"\u0343\u0364\u0369\u0311\u0309\u030E\u0365\u031B\u0340\u0337\u0335\u035E\u0334\u0328"
            u"\u0360\u0360\u0315\u035F\u0340\u0340\u0362\u0360\u0322\u031B\u031B\u0337\u0340\u031E"
            u"\u031F\u032A\u0331\u0345\u032F\u0332\u032E\u0333\u0353\u0320\u0345\u031C\u031F\u033C"
            u"\u0325\u0355\u032C\u0325\u033Aa\u0307\u0312\u034B\u0308\u0312\u0346\u0313\u0346\u0304"
            u"\u0307\u0344\u0305\u0342\u0368\u0346\u036A\u035B\u030F\u0365\u0307\u0340\u0328\u0322"
            u"\u0361\u0489\u034F\u0328\u0334\u035F\u0335\u0362\u0489\u0360\u0358\u035E\u0360\u035D"
            u"\u0341\u0337\u0337\u032E\u0326\u032D\u0359\u0318\u033C\u032F\u0333\u035A\u034D\u0319"
            u"\u031C\u0353\u033C\u0345\u0359\u0331\u033B\u0331\u033C";
            */

    TextStyle text_style;
    text_style.setFontSize(14);
    text_style.setFontFamilies({SkString("Roboto")});
    text_style.setColor(SK_ColorBLACK);

    ParagraphStyle paragraph_style;
    paragraph_style.setTextStyle(text_style);
    ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());

    builder.pushStyle(text_style);
    builder.addText(text);
    auto paragraph = builder.Build();
    paragraph->layout(SK_ScalarInfinity);

    paragraph->layout(paragraph->getMinIntrinsicWidth() + 1);
    auto impl = static_cast<ParagraphImpl*>(paragraph.get());
    REPORTER_ASSERT(reporter, impl->runs().size() > 1);  // It's not the simple case
    bool hasNonMonotonicPlacement = false;
    for (auto& run : impl->runs()) {
        for (auto& offset : run.offsets()) {
            if (offset.fX < 0) {
                hasNonMonotonicPlacement = true;
            }
        }
        if (hasNonMonotonicPlacement) {
            break;
        }
    }
    REPORTER_ASSERT(reporter, hasNonMonotonicPlacement);  // There are non-monotonic placement
    REPORTER_ASSERT(reporter, impl->lineNumber() == 1);   // But it's still one line
    paragraph->paint(canvas.get(), 0, 0);
}

UNIX_ONLY_TEST(SkParagraph_NonMonotonicGlyphsRTL, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)
    NEED_SYSTEM_FONTS(fontCollection)

    TestCanvas canvas("SkParagraph_NonMonotonicGlyphsRTL.png");
    const char* text = "ٱلْرَّحْمَـانُ";
    const size_t len = strlen(text);

    TextStyle text_style;
    text_style.setFontSize(14);
    text_style.setColor(SK_ColorBLACK);

    ParagraphStyle paragraph_style;
    paragraph_style.setTextStyle(text_style);
    ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());

    builder.pushStyle(text_style);
    builder.addText(text, len);
    auto paragraph = builder.Build();
    paragraph->layout(SK_ScalarInfinity);

    paragraph->layout(paragraph->getMinIntrinsicWidth() + 1);
    auto impl = static_cast<ParagraphImpl*>(paragraph.get());
    bool hasNonMonotonicPlacement = false;
    for (auto& run : impl->runs()) {
        for (auto& offset : run.offsets()) {
            if (offset.fX < 0) {
                hasNonMonotonicPlacement = true;
            }
        }
        if (hasNonMonotonicPlacement) {
            break;
        }
    }
    REPORTER_ASSERT(reporter, impl->lineNumber() == 1);  // But it's still one line
    paragraph->paint(canvas.get(), 0, 0);
}

// Arabic Ligature case should be painted into multi styles but queried as a single glyph
UNIX_ONLY_TEST(SkParagraph_MultiStyle_Arabic, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>(true);
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)

    TestCanvas canvas("SkParagraph_MultiStyle_Arabic.png");

    canvas.get()->drawColor(SK_ColorWHITE);

    TextStyle text_style;
    text_style.setFontFamilies({SkString("Noto Naskh Arabic")});
    text_style.setFontSize(50);
    text_style.setColor(SK_ColorBLACK);
    ParagraphStyle paragraph_style;
    paragraph_style.setTextStyle(text_style);
    paragraph_style.setTextDirection(TextDirection::kRtl);
    ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());
    text_style.setColor(SK_ColorBLUE);
    builder.pushStyle(text_style);
    builder.addText("ك");
    text_style.setColor(SK_ColorRED);
    builder.pushStyle(text_style);
    builder.addText("ِّ");
    text_style.setColor(SK_ColorBLUE);
    builder.pushStyle(text_style);
    builder.addText("ـ");
    auto paragraph = builder.Build();
    paragraph->layout(TestCanvasWidth);
    paragraph->paint(canvas.get(), 0, 0);

    auto width = paragraph->getLongestLine();
    auto height = paragraph->getHeight();

    // Positioning is align with the grapheme
    auto f1Pos =
            paragraph->getGlyphPositionAtCoordinate(TestCanvasWidth - width * 5 / 6, height / 2);
    auto f2Pos = paragraph->getGlyphPositionAtCoordinate(TestCanvasWidth - width / 3, height / 2);
    auto iPos = paragraph->getGlyphPositionAtCoordinate(TestCanvasWidth - width / 6, height / 2);
    REPORTER_ASSERT(reporter, f1Pos.position == 4 && f1Pos.affinity == Affinity::kUpstream);
    REPORTER_ASSERT(reporter, f2Pos.position == 1 && f2Pos.affinity == Affinity::kUpstream);
    REPORTER_ASSERT(reporter, iPos.position == 0 && iPos.affinity == Affinity::kDownstream);

    // Bounding boxes around a part of a grapheme are empty
    auto f1 = paragraph->getRectsForRange(0, 1, RectHeightStyle::kTight, RectWidthStyle::kTight);
    REPORTER_ASSERT(reporter, f1.size() == 0);

    auto f2 = paragraph->getRectsForRange(1, 2, RectHeightStyle::kTight, RectWidthStyle::kTight);
    REPORTER_ASSERT(reporter, f2.size() == 0);

    auto fi = paragraph->getRectsForRange(2, 3, RectHeightStyle::kTight, RectWidthStyle::kTight);
    REPORTER_ASSERT(reporter, fi.size() == 0);
}

// Fonts missing U+0020 (abc.ttf) combined with BiDi default-ignorable controls
// produce both 0-glyph runs and merged clusters when shaped by HarfBuzz
UNIX_ONLY_TEST(SkParagraph_ReproNoSpaceBidiCrash, reporter) {
    sk_sp<SkFontMgr> mgr = ToolUtils::TestFontMgr();
    auto noSpaceTypeface = mgr->makeFromStream(GetResourceAsStream("fonts/abc/abc.ttf"), {});
    auto robotoTypeface = mgr->makeFromStream(GetResourceAsStream("fonts/Roboto-Regular.ttf"), {});
    if (!noSpaceTypeface || !robotoTypeface) {
        return;
    }

    auto checkParagraph = [&](const char* text, bool enableFallback, bool expectAllResolved) {
        auto fontCollection = sk_make_sp<FontCollection>();
        auto fontProvider = sk_make_sp<TypefaceFontProvider>();
        fontProvider->registerTypeface(noSpaceTypeface, SkString("NoSpaceFont"));
        fontProvider->registerTypeface(robotoTypeface, SkString("Roboto"));
        fontCollection->setAssetFontManager(fontProvider);
        fontCollection->setDefaultFontManager(mgr);
        if (enableFallback) {
            fontCollection->enableFontFallback();
        } else {
            fontCollection->disableFontFallback();
        }

        ParagraphStyle paragraphStyle;
        paragraphStyle.setTextDirection(TextDirection::kRtl);
        ParagraphBuilderImpl builder(paragraphStyle, fontCollection, get_unicode());

        TextStyle style;
        style.setFontFamilies({SkString("NoSpaceFont"), SkString("Roboto")});
        style.setFontSize(20.0f);
        builder.pushStyle(style);
        size_t len = strlen(text);
        builder.addText(text, len);
        builder.pop();

        auto paragraph = builder.Build();
        paragraph->layout(300.0f);

        auto* impl = static_cast<ParagraphImpl*>(paragraph.get());
        REPORTER_ASSERT(reporter, impl->lines().size() == 1);

        SkBitmap bm;
        bm.allocN32Pixels(300, 100);
        SkCanvas canvas(bm);
        paragraph->paint(&canvas, 0, 0);

        auto rects = paragraph->getRectsForRange(
                0, len, RectHeightStyle::kTight, RectWidthStyle::kTight);
        REPORTER_ASSERT(reporter, !rects.empty());

        paragraph->getGlyphPositionAtCoordinate(10.0f, 10.0f);
        for (size_t i = 0; i < len; ++i) {
            Paragraph::GlyphClusterInfo clusterInfo;
            REPORTER_ASSERT(reporter, paragraph->getGlyphClusterAt(i, &clusterInfo));
            if (impl->lines().front().width() > 0) {
                REPORTER_ASSERT(reporter,
                                paragraph->getClosestGlyphClusterAt(10.0f, 10.0f, &clusterInfo));
            }
        }

        int visitedRuns = 0;
        paragraph->visit([&](int, const Paragraph::VisitorInfo* info) {
            if (info) {
                visitedRuns++;
                if (expectAllResolved && info->font.getTypeface() == robotoTypeface.get()) {
                    for (int i = 0; i < info->count; ++i) {
                        REPORTER_ASSERT(reporter, info->glyphs[i] != 0);
                    }
                }
            }
        });
        int extendedVisitedRuns = 0;
        paragraph->extendedVisit([&](int, const Paragraph::ExtendedVisitorInfo* info) {
            if (info) {
                extendedVisitedRuns++;
            }
        });
        REPORTER_ASSERT(reporter, visitedRuns == extendedVisitedRuns);

        SkPath path;
        paragraph->getPath(0, &path);

        auto unresolved = impl->unresolvedCodepoints();
        REPORTER_ASSERT(reporter, unresolved.find(0x200E) == unresolved.end());
        REPORTER_ASSERT(reporter, unresolved.find(0x2068) == unresolved.end());
        REPORTER_ASSERT(reporter, unresolved.find(0x2069) == unresolved.end());
        REPORTER_ASSERT(reporter, unresolved.find(0x0020) == unresolved.end());
        if (expectAllResolved) {
            REPORTER_ASSERT(reporter, impl->unresolvedGlyphs() == 0);
        }
        return paragraph;
    };

    const char* flutterReproText = "أنت \u200e\u2068@wren\u2069 هنا";
    auto p1 = checkParagraph(flutterReproText, true, false);
    REPORTER_ASSERT(reporter, p1->getFontAt(21).getTypeface() == robotoTypeface.get());
    auto p2 = checkParagraph(flutterReproText, false, false);
    REPORTER_ASSERT(reporter, p2->getFontAt(21).getTypeface() == robotoTypeface.get());

    checkParagraph("\u200e\u2068abc\u2069 a", true, true);
    checkParagraph("\u200e", true, true);
    checkParagraph("\u200e\u2068", false, true);
}

static bool isBidiControl(SkUnichar u) {
    return u == 0x200E || u == 0x200F || (u >= 0x202A && u <= 0x202E) ||
           (u >= 0x2066 && u <= 0x2069);
}

// Checks that the control at UTF-8 offset start / UTF-16 offset utf16 is a zero-width glyph
// cluster and grapheme holding only BiDi controls (zero-width splitting kept visible neighbors out)
static void checkBidiControlCluster(skiatest::Reporter* reporter,
                                    Paragraph* p,
                                    const char* text,
                                    size_t start,
                                    size_t utf16,
                                    size_t units16) {
    Paragraph::GlyphClusterInfo ci{};
    REPORTER_ASSERT(reporter, p->getGlyphClusterAt(start, &ci));
    REPORTER_ASSERT(reporter, ci.fBounds.width() == 0, "got %g", ci.fBounds.width());
    const char* cp = text + ci.fClusterTextRange.start;
    const char* cpEnd = text + ci.fClusterTextRange.end;
    while (cp < cpEnd) {
        SkUnichar cu = SkUTF::NextUTF8(&cp, cpEnd);
        REPORTER_ASSERT(reporter, isBidiControl(cu), "got U+%04X", static_cast<unsigned>(cu));
    }
    Paragraph::GlyphInfo gi{};
    REPORTER_ASSERT(reporter, p->getGlyphInfoAtUTF16Offset(utf16, &gi));
    auto g = gi.fGraphemeClusterTextRange;
    REPORTER_ASSERT(reporter,
                    g == TextRange(utf16, utf16 + units16),
                    "got [%zu, %zu) expected [%zu, %zu)",
                    g.start,
                    g.end,
                    utf16,
                    utf16 + units16);
    REPORTER_ASSERT(reporter,
                    gi.fGraphemeLayoutBounds.width() == 0,
                    "got %g",
                    gi.fGraphemeLayoutBounds.width());
}

// Lays out text and checks that every UTF-8 code unit maps to a line, every BiDi control is a
// zero-width control-only cluster, and the paragraph paints nothing when expectBlank is set
static void checkBidiControlGaps(skiatest::Reporter* reporter,
                                 sk_sp<FontCollection> fonts,
                                 const std::vector<SkString>& families,
                                 const char* text,
                                 bool expectBlank) {
    skiatest::ReporterContext ctx(reporter, SkString(text));
    ParagraphBuilderImpl builder(ParagraphStyle(), std::move(fonts), get_unicode());
    TextStyle style;
    style.setFontFamilies(families);
    style.setFontSize(14.0f);
    style.setColor(SK_ColorBLACK);
    builder.pushStyle(style);
    builder.addText(text);
    builder.pop();
    auto p = builder.Build();
    p->layout(400.0f);

    const char* ptr = text;
    const char* end = text + strlen(text);
    size_t utf16 = 0;
    int controls = 0;
    for (size_t start = 0; ptr < end; start = ptr - text) {
        SkUnichar u = SkUTF::NextUTF8(&ptr, end);
        size_t nextByte = ptr - text;
        // Verify every UTF-8 code unit (visible chars and continuation bytes) stays mapped
        for (size_t byte = start; byte < nextByte; ++byte) {
            int line = p->getLineNumberAt(byte);
            REPORTER_ASSERT(reporter, line >= 0, "at byte %zu got %d", byte, line);
        }
        size_t units16 = SkUTF::ToUTF16(u);
        if (isBidiControl(u)) {
            ++controls;
            checkBidiControlCluster(reporter, p.get(), text, start, utf16, units16);
        }
        utf16 += units16;
    }
    REPORTER_ASSERT(reporter, controls > 0, "got %d", controls);

    SkBitmap bm;
    bm.allocN32Pixels(expectBlank ? 100 : 400, 40);
    bm.eraseColor(SK_ColorTRANSPARENT);
    SkCanvas canvas(bm);
    p->paint(&canvas, 0, 0);
    if (expectBlank) {
        int nonZero = 0;
        for (int y = 0; y < bm.height(); ++y) {
            for (int x = 0; x < bm.width(); ++x) {
                nonZero += bm.getColor(x, y) != SK_ColorTRANSPARENT;
            }
        }
        REPORTER_ASSERT(reporter, nonZero == 0, "got %d", nonZero);
    }
}

// Ref: flutter#107006 — BiDi controls produce zero-width control-only clusters (even with
// space-less abc.ttf as primary font) and control-only text paints blank
DEF_TEST(SkParagraph_BidiControlGaps, reporter) {
    sk_sp<SkFontMgr> mgr = ToolUtils::TestFontMgr();
    auto noSpace = mgr->makeFromStream(GetResourceAsStream("fonts/abc/abc.ttf"), {});
    auto roboto = mgr->makeFromStream(GetResourceAsStream("fonts/Roboto-Regular.ttf"), {});
    auto provider = sk_make_sp<TypefaceFontProvider>();
    std::vector<SkString> families;
    if (noSpace && roboto) {
        provider->registerTypeface(std::move(noSpace), SkString("NoSpaceFont"));
        provider->registerTypeface(std::move(roboto), SkString("Roboto"));
        families = {SkString("NoSpaceFont"), SkString("Roboto")};
    } else {
        // Under --nonativeFonts or an empty native SkFontMgr, keep running with
        // the built-in portable typeface instead of returning 0 lines
        provider->registerTypeface(ToolUtils::DefaultPortableTypeface(), SkString("Portable"));
        families = {SkString("Portable")};
    }
    auto fonts = sk_make_sp<FontCollection>();
    fonts->setAssetFontManager(std::move(provider));
    fonts->disableFontFallback();

    struct Case {
        const char* text;
        bool expectBlank;
    };
    constexpr std::array<Case, 11> kCases = {{
            {"abc abc\u202B\u202E ABC CBA\u202C abc \u202E BAC\u202C\u202C cab", false},
            {"\u200e", true},
            {"a\u200e", false},
            {"a\u202c", false},
            {"\u202a\u202c", true},
            {"\u200eabc", false},
            {"\u202dabc\u202c", false},
            {"\u202eabc\u202c", false},
            {"\u202e\u200eabc\u202c", false},
            {"\u2066abc\u2069", false},
            {"a \u2067b\u2069 c", false},
    }};
    for (const Case& c : kCases) {
        checkBidiControlGaps(reporter, fonts, families, c.text, c.expectBlank);
    }
}

// Verify that a BiDi isolate starting a styled block with a space-less primary font
// preserves a 0-width cluster for the isolate and does not trap during style measurement
DEF_TEST(SkParagraph_BidiIsolateStyledBlockNoSpaceFont, reporter) {
    sk_sp<SkFontMgr> mgr = ToolUtils::TestFontMgr();
    auto noSpaceTypeface = mgr->makeFromStream(GetResourceAsStream("fonts/abc/abc.ttf"), {});
    auto robotoTypeface = mgr->makeFromStream(GetResourceAsStream("fonts/Roboto-Regular.ttf"), {});
    if (!noSpaceTypeface || !robotoTypeface) {
        return;
    }

    auto fontCollection = sk_make_sp<FontCollection>();
    auto fontProvider = sk_make_sp<TypefaceFontProvider>();
    fontProvider->registerTypeface(noSpaceTypeface, SkString("NoSpaceFont"));
    fontProvider->registerTypeface(robotoTypeface, SkString("Roboto"));
    fontCollection->setAssetFontManager(fontProvider);
    fontCollection->setDefaultFontManager(mgr);
    fontCollection->enableFontFallback();

    ParagraphStyle paragraphStyle;
    paragraphStyle.setTextDirection(TextDirection::kRtl);
    ParagraphBuilderImpl builder(paragraphStyle, fontCollection, get_unicode());

    TextStyle baseStyle;
    baseStyle.setFontFamilies({SkString("NoSpaceFont"), SkString("Roboto")});
    baseStyle.setFontSize(20.0f);
    SkPaint fg;
    fg.setColor(SK_ColorBLACK);
    baseStyle.setForegroundPaint(fg);

    TextStyle boldStyle = baseStyle;
    boldStyle.setFontStyle(SkFontStyle::Bold());

    builder.pushStyle(baseStyle);
    builder.addText("أنت ");
    builder.pushStyle(boldStyle);
    builder.addText("\u206680\u00A0\u2013\u00A083\u2069 abc");
    builder.pop();
    builder.addText(" هنا");
    builder.pop();

    auto paragraph = builder.Build();
    paragraph->layout(300.0f);

    auto* impl = static_cast<ParagraphImpl*>(paragraph.get());
    for (size_t i = 0; i <= impl->text().size(); ++i) {
        REPORTER_ASSERT(reporter, impl->clusterIndex(i) != EMPTY_INDEX);
    }

    // U+2066 at the start of the bold block ([7:10)) gets RTL bidiLevel 1 while "80..."
    // gets LTR bidiLevel 2, producing a 0-glyph run in NoSpaceFont that must map to [7:10)
    const auto& isolateCluster = impl->cluster(impl->clusterIndex(7));
    REPORTER_ASSERT(reporter, isolateCluster.textRange() == TextRange(7, 10));
    REPORTER_ASSERT(reporter, isolateCluster.size() == 0);
    REPORTER_ASSERT(reporter, isolateCluster.width() == 0.0f);

    // Space after U+2069 (offset 24) must fall back to Roboto while "abc" (offset 25) uses abc.ttf
    REPORTER_ASSERT(reporter, paragraph->getFontAt(24).getTypeface() == robotoTypeface.get());
    REPORTER_ASSERT(reporter, paragraph->getFontAt(25).getTypeface() == noSpaceTypeface.get());

    SkBitmap bm;
    bm.allocN32Pixels(300, 100);
    SkCanvas canvas(bm);
    paragraph->paint(&canvas, 0, 0);

    auto rects = paragraph->getRectsForRange(
            0, impl->text().size(), RectHeightStyle::kTight, RectWidthStyle::kTight);
    REPORTER_ASSERT(reporter, !rects.empty());
}

// SK_IGNORE_TRAILING_SPACES_AT_VISUAL_END keeps the old placement these tests check against
#ifndef SK_IGNORE_TRAILING_SPACES_AT_VISUAL_END
static std::unique_ptr<Paragraph> layoutMixedDirections(
        sk_sp<ResourceFontCollection> fontCollection, TextDirection direction, SkScalar width) {
    ParagraphStyle paragraphStyle;
    paragraphStyle.setTextDirection(direction);
    paragraphStyle.turnHintingOff();
    paragraphStyle.setApplyRoundingHack(false);
    TextStyle textStyle;
    // Noto Naskh Arabic first, so the spaces and the Arabic letters shape into one run
    textStyle.setFontFamilies({SkString("Noto Naskh Arabic"), SkString("Roboto")});
    textStyle.setFontSize(15);
    textStyle.setColor(SK_ColorBLACK);
    ParagraphBuilderImpl builder(paragraphStyle, fontCollection, get_unicode());
    builder.pushStyle(textStyle);
    builder.addText("Hello world دار ورد زاد and more english words دور رواد here ok");
    auto paragraph = builder.Build();
    paragraph->layout(width);
    return paragraph;
}

// Checks that every painted glyph starts inside the box of its code unit, and that the
// trailing whitespace of every line sits at the visual end of the line in the paragraph
// direction (UAX#9 L1), where a hit inside its box returns it
static void checkTrailingSpacesAtLineEnd(skiatest::Reporter* reporter, Paragraph* paragraph) {
    auto impl = static_cast<ParagraphImpl*>(paragraph);
    impl->ensureUTF16Mapping();
    auto boxOf = [&](size_t utf16Index) {
        auto boxes = paragraph->getRectsForRange(
                utf16Index, utf16Index + 1, RectHeightStyle::kTight, RectWidthStyle::kTight);
        return boxes.size() == 1 ? boxes[0] : TextBox(SkRect::MakeEmpty(), TextDirection::kLtr);
    };

    paragraph->visit([&](int, const Paragraph::VisitorInfo* info) {
        if (info == nullptr) {
            return;
        }
        for (int g = 0; g < info->count; ++g) {
            auto utf16Index = impl->getUTF16Index(info->utf8Starts[g]);
            auto x = info->origin.fX + info->positions[g].fX;
            auto box = boxOf(utf16Index).rect;
            REPORTER_ASSERT(reporter,
                            box.fLeft - EPSILON100 <= x && x <= box.fRight + EPSILON100,
                            "glyph of %zu at %f, box [%f, %f)",
                            utf16Index,
                            x,
                            box.fLeft,
                            box.fRight);
        }
    });

    bool ltr = impl->paragraphStyle().getTextDirection() == TextDirection::kLtr;
    for (auto& line : impl->lines()) {
        SkScalar lineStart = line.offset().fX;
        SkScalar lineEnd = lineStart + line.width();
        for (auto i = impl->getUTF16Index(line.trimmedText().end);
             i < impl->getUTF16Index(line.textWithNewlines().end);
             ++i) {
            auto box = boxOf(i);
            if (box.rect.width() < 1) {
                REPORTER_ASSERT(reporter, false, "no box for the trailing space %zu", i);
                continue;
            }
            if (ltr) {
                REPORTER_ASSERT(reporter,
                                box.rect.fLeft >= lineEnd - EPSILON100,
                                "trailing space %zu at [%f, %f), line ends at %f",
                                i,
                                box.rect.fLeft,
                                box.rect.fRight,
                                lineEnd);
            } else {
                REPORTER_ASSERT(reporter,
                                box.rect.fRight <= lineStart + EPSILON100,
                                "trailing space %zu at [%f, %f), line starts at %f",
                                i,
                                box.rect.fLeft,
                                box.rect.fRight,
                                lineStart);
            }

            auto y = box.rect.centerY();
            auto left = paragraph->getGlyphPositionAtCoordinate(
                    box.rect.fLeft + box.rect.width() / 4, y);
            auto right = paragraph->getGlyphPositionAtCoordinate(
                    box.rect.fRight - box.rect.width() / 4, y);
            bool boxLtr = box.direction == TextDirection::kLtr;
            auto start = boxLtr ? left : right;
            auto end = boxLtr ? right : left;
            REPORTER_ASSERT(reporter,
                            start.position == SkToS32(i) && start.affinity == kDownstream,
                            "hit at the start of %zu returns %d",
                            i,
                            start.position);
            REPORTER_ASSERT(reporter,
                            end.position == SkToS32(i + 1) && end.affinity == kUpstream,
                            "hit at the end of %zu returns %d",
                            i,
                            end.position);
        }
    }
}

// The trailing space of a line that ends with an RTL run got the box of the space before
// that run, inside the line
DEF_TEST(SkParagraph_TrailingSpaceOfRtlRunInLtrParagraph, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>(true);
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)
    for (SkScalar width : {110, 140, 180}) {
        auto paragraph = layoutMixedDirections(fontCollection, TextDirection::kLtr, width);
        checkTrailingSpacesAtLineEnd(reporter, paragraph.get());
    }
}

// The trailing space of a line that ends with an LTR run got a box in the middle of the
// line, which moved the boxes of all the runs drawn after it
DEF_TEST(SkParagraph_TrailingSpaceOfLtrRunInRtlParagraph, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>(true);
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)
    for (SkScalar width : {110, 140, 180}) {
        auto paragraph = layoutMixedDirections(fontCollection, TextDirection::kRtl, width);
        checkTrailingSpacesAtLineEnd(reporter, paragraph.get());
    }
}

static SkScalar measureLineWidth(sk_sp<ResourceFontCollection> fontCollection,
                                 TextDirection direction,
                                 const char* text) {
    ParagraphStyle paragraphStyle;
    paragraphStyle.setTextDirection(direction);
    paragraphStyle.turnHintingOff();
    paragraphStyle.setApplyRoundingHack(false);
    TextStyle textStyle;
    textStyle.setFontFamilies({SkString("Noto Naskh Arabic"), SkString("Roboto")});
    textStyle.setFontSize(15);
    ParagraphBuilderImpl builder(paragraphStyle, fontCollection, get_unicode());
    builder.pushStyle(textStyle);
    builder.addText(text);
    auto paragraph = builder.Build();
    paragraph->layout(1000);
    return paragraph->getLongestLine();
}

static void checkOrderedLineEndSpaces(skiatest::Reporter* reporter, Paragraph* paragraph) {
    auto impl = static_cast<ParagraphImpl*>(paragraph);
    impl->ensureUTF16Mapping();
    const TextDirection dir = impl->paragraphStyle().getTextDirection();
    const bool ltr = dir == TextDirection::kLtr;

    paragraph->visit([&](int, const Paragraph::VisitorInfo* info) {
        if (info == nullptr) {
            return;
        }
        for (int g = 0; g < info->count; ++g) {
            auto utf16Index = impl->getUTF16Index(info->utf8Starts[g]);
            auto x = info->origin.fX + info->positions[g].fX;
            auto boxes = paragraph->getRectsForRange(
                    utf16Index, utf16Index + 1, RectHeightStyle::kTight, RectWidthStyle::kTight);
            REPORTER_ASSERT(reporter, boxes.size() == 1);
            if (boxes.size() == 1) {
                REPORTER_ASSERT(reporter,
                                boxes[0].rect.fLeft - EPSILON100 <= x &&
                                        x <= boxes[0].rect.fRight + EPSILON100,
                                "glyph of %zu at %f outside [%f, %f)",
                                utf16Index,
                                x,
                                boxes[0].rect.fLeft,
                                boxes[0].rect.fRight);
            }
        }
    });

    REPORTER_ASSERT(reporter, !impl->lines().empty());
    {
        auto& line = impl->lines().front();
        const size_t trimEnd = impl->getUTF16Index(line.trimmedText().end);
        const size_t fullEnd = impl->getUTF16Index(line.textWithNewlines().end);
        REPORTER_ASSERT(reporter, trimEnd < fullEnd && !line.isLastLine());
        if (trimEnd < fullEnd && !line.isLastLine()) {
            SkScalar edge = ltr ? (line.offset().fX + line.width()) : line.offset().fX;
            SkScalar y = 0;
            for (size_t i = trimEnd; i < fullEnd; ++i) {
                auto boxes = paragraph->getRectsForRange(
                        i, i + 1, RectHeightStyle::kTight, RectWidthStyle::kTight);
                REPORTER_ASSERT(reporter, boxes.size() == 1, "missing box for %zu", i);
                if (boxes.size() != 1) {
                    continue;
                }
                const auto& box = boxes[0];
                y = box.rect.centerY();
                REPORTER_ASSERT(reporter,
                                box.direction == dir,
                                "space %zu direction %d != paragraph direction %d",
                                i,
                                static_cast<int>(box.direction),
                                static_cast<int>(dir));
                REPORTER_ASSERT(reporter, box.rect.width() > 0, "empty box for %zu", i);
                if (ltr) {
                    REPORTER_ASSERT(reporter,
                                    box.rect.fLeft >= edge - EPSILON100,
                                    "space %zu at [%f, %f) overlaps before %f",
                                    i,
                                    box.rect.fLeft,
                                    box.rect.fRight,
                                    edge);
                    edge = box.rect.fRight;
                } else {
                    REPORTER_ASSERT(reporter,
                                    box.rect.fRight <= edge + EPSILON100,
                                    "space %zu at [%f, %f) overlaps after %f",
                                    i,
                                    box.rect.fLeft,
                                    box.rect.fRight,
                                    edge);
                    edge = box.rect.fLeft;
                }

                auto leftHit = paragraph->getGlyphPositionAtCoordinate(
                        box.rect.fLeft + box.rect.width() / 4, y);
                auto rightHit = paragraph->getGlyphPositionAtCoordinate(
                        box.rect.fRight - box.rect.width() / 4, y);
                auto startHit = ltr ? leftHit : rightHit;
                auto endHit = ltr ? rightHit : leftHit;
                REPORTER_ASSERT(reporter,
                                startHit.position == SkToS32(i) && startHit.affinity == kDownstream,
                                "start hit of %zu returned {%d, %d}",
                                i,
                                startHit.position,
                                static_cast<int>(startHit.affinity));
                REPORTER_ASSERT(reporter,
                                endHit.position == SkToS32(i + 1) && endHit.affinity == kUpstream,
                                "end hit of %zu returned {%d, %d}",
                                i,
                                endHit.position,
                                static_cast<int>(endHit.affinity));
            }

            // Clicking past the visual end of a soft-wrapped line lands after its last space
            auto marginHit = paragraph->getGlyphPositionAtCoordinate(ltr ? 1000.0f : -1000.0f, y);
            REPORTER_ASSERT(
                    reporter,
                    marginHit.position == SkToS32(fullEnd) && marginHit.affinity == kUpstream,
                    "margin hit past line end returned {%d, %d}, expected {%zu, kUpstream}",
                    marginHit.position,
                    static_cast<int>(marginHit.affinity),
                    fullEnd);
        }
    }
}

// UAX#9 L1 resets all trailing whitespace at a soft line break to the paragraph direction,
// preserving logical progression across multiple spaces, RectWidthStyle::kMax, and margin hits
DEF_TEST(SkParagraph_TrailingSpacesDirectionAndOrder, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>(true);
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)

    {
        SkScalar width =
                measureLineWidth(fontCollection, TextDirection::kLtr, "وردزادروادوردزادرواد") +
                1.0f;
        ParagraphStyle paragraphStyle;
        paragraphStyle.setTextDirection(TextDirection::kLtr);
        paragraphStyle.turnHintingOff();
        paragraphStyle.setApplyRoundingHack(false);
        TextStyle textStyle;
        textStyle.setFontFamilies({SkString("Noto Naskh Arabic"), SkString("Roboto")});
        textStyle.setFontSize(15);
        ParagraphBuilderImpl builder(paragraphStyle, fontCollection, get_unicode());
        builder.pushStyle(textStyle);
        builder.addText("Hello دار  وردزادروادوردزادرواد");
        auto paragraph = builder.Build();
        paragraph->layout(width);
        auto impl = static_cast<ParagraphImpl*>(paragraph.get());
        REPORTER_ASSERT(reporter, impl->lines().size() >= 2);
        checkOrderedLineEndSpaces(reporter, paragraph.get());

        size_t line0End = impl->getUTF16Index(impl->lines().front().textWithNewlines().end);
        auto maxBoxes = paragraph->getRectsForRange(
                0, line0End, RectHeightStyle::kTight, RectWidthStyle::kMax);
        REPORTER_ASSERT(reporter, !maxBoxes.empty());
        if (!maxBoxes.empty()) {
            REPORTER_ASSERT(reporter,
                            SkScalarNearlyEqual(maxBoxes.back().rect.fRight,
                                                impl->widthWithTrailingSpaces(),
                                                EPSILON100),
                            "RectWidthStyle::kMax right %f != widthWithTrailingSpaces %f",
                            maxBoxes.back().rect.fRight,
                            impl->widthWithTrailingSpaces());
        }
    }

    {
        SkScalar width = measureLineWidth(fontCollection, TextDirection::kRtl, "دار Hello") + 1.0f;
        ParagraphStyle paragraphStyle;
        paragraphStyle.setTextDirection(TextDirection::kRtl);
        paragraphStyle.turnHintingOff();
        paragraphStyle.setApplyRoundingHack(false);
        TextStyle textStyle;
        textStyle.setFontFamilies({SkString("Noto Naskh Arabic"), SkString("Roboto")});
        textStyle.setFontSize(15);
        ParagraphBuilderImpl builder(paragraphStyle, fontCollection, get_unicode());
        builder.pushStyle(textStyle);
        builder.addText("دار Hello  supercalifragilistic");
        auto paragraph = builder.Build();
        paragraph->layout(width);
        auto impl = static_cast<ParagraphImpl*>(paragraph.get());
        REPORTER_ASSERT(reporter, impl->lines().size() >= 2);
        checkOrderedLineEndSpaces(reporter, paragraph.get());
    }
}

// Trailing whitespace spanning multiple styled runs or segment separators (\t) must advance
// monotonically at the visual line end without clamping to zero width or double-shifting runs
DEF_TEST(SkParagraph_TrailingSpacesAcrossMultipleRuns, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>(true);
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)

    for (TextDirection dir : {TextDirection::kLtr, TextDirection::kRtl}) {
        const bool ltr = dir == TextDirection::kLtr;
        SkScalar width =
                measureLineWidth(fontCollection, dir, ltr ? "Hello دار" : "دار Hello") + 1.0f;

        // Two opposite-direction runs with different font sizes in trailing whitespace
        {
            ParagraphStyle paragraphStyle;
            paragraphStyle.setTextDirection(dir);
            paragraphStyle.turnHintingOff();
            paragraphStyle.setApplyRoundingHack(false);
            TextStyle style15;
            style15.setFontFamilies({SkString("Noto Naskh Arabic"), SkString("Roboto")});
            style15.setFontSize(15);
            TextStyle style25 = style15;
            style25.setFontSize(25);

            ParagraphBuilderImpl builder(paragraphStyle, fontCollection, get_unicode());
            builder.pushStyle(style15);
            builder.addText(ltr ? "Hello دار " : "دار Hello ");
            builder.pushStyle(style25);
            builder.addText(ltr ? " ورد" : " world");
            auto paragraph = builder.Build();
            paragraph->layout(width);
            auto impl = static_cast<ParagraphImpl*>(paragraph.get());
            REPORTER_ASSERT(reporter, impl->lines().size() >= 2);
            checkOrderedLineEndSpaces(reporter, paragraph.get());
        }

        // Segment separator (\t) resets preceding spaces to paragraph level while trailing space
        // after \t keeps opposite-direction level before line breaking
        {
            ParagraphStyle paragraphStyle;
            paragraphStyle.setTextDirection(dir);
            paragraphStyle.turnHintingOff();
            paragraphStyle.setApplyRoundingHack(false);
            TextStyle style15;
            style15.setFontFamilies({SkString("Noto Naskh Arabic"), SkString("Roboto")});
            style15.setFontSize(15);

            ParagraphBuilderImpl builder(paragraphStyle, fontCollection, get_unicode());
            builder.pushStyle(style15);
            builder.addText(ltr ? "Hello دار \t ورد" : "دار Hello \t world");
            auto paragraph = builder.Build();
            paragraph->layout(width);
            auto impl = static_cast<ParagraphImpl*>(paragraph.get());
            REPORTER_ASSERT(reporter, impl->lines().size() >= 2);
            checkOrderedLineEndSpaces(reporter, paragraph.get());

            const auto& line0 = impl->lines().front();
            size_t line0End = impl->getUTF16Index(line0.textWithNewlines().end);
            auto rangeBoxes = paragraph->getRectsForRange(
                    0, line0End, RectHeightStyle::kTight, RectWidthStyle::kTight);
            REPORTER_ASSERT(reporter, !rangeBoxes.empty());
            SkScalar lineEnd = line0.offset().fX + line0.width();
            SkScalar lineStart = line0.offset().fX;
            bool sawTrailingBox = false;
            for (const auto& box : rangeBoxes) {
                REPORTER_ASSERT(reporter, box.rect.width() > 0);
                if (ltr && box.rect.fLeft >= lineEnd - EPSILON100) {
                    sawTrailingBox = true;
                } else if (!ltr && box.rect.fRight <= lineStart + EPSILON100) {
                    sawTrailingBox = true;
                }
            }
            REPORTER_ASSERT(reporter, sawTrailingBox);
        }
    }
}

#endif  // SK_IGNORE_TRAILING_SPACES_AT_VISUAL_END
