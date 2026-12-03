/*
 * Copyright 2026 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */
#include "include/core/SkBitmap.h"
#include "include/core/SkBlendMode.h"
#include "include/core/SkBlurTypes.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkColorFilter.h"
#include "include/core/SkFontMgr.h"
#include "include/core/SkFontStyle.h"
#include "include/core/SkImageFilter.h"
#include "include/core/SkMaskFilter.h"
#include "include/core/SkMatrix.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPath.h"
#include "include/core/SkPoint.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkScalar.h"
#include "include/core/SkShader.h"
#include "include/core/SkSpan.h"
#include "include/core/SkString.h"
#include "include/core/SkTypes.h"
#include "include/effects/SkDiscretePathEffect.h"
#include "include/effects/SkGradient.h"
#include "include/effects/SkImageFilters.h"
#include "modules/skparagraph/include/DartTypes.h"
#include "modules/skparagraph/include/FontCollection.h"
#include "modules/skparagraph/include/Metrics.h"
#include "modules/skparagraph/include/Paragraph.h"
#include "modules/skparagraph/include/ParagraphPainter.h"
#include "modules/skparagraph/include/ParagraphStyle.h"
#include "modules/skparagraph/include/TextShadow.h"
#include "modules/skparagraph/include/TextStyle.h"
#include "modules/skparagraph/src/ParagraphBuilderImpl.h"
#include "modules/skparagraph/src/ParagraphImpl.h"
#include "modules/skparagraph/src/Run.h"
#include "modules/skparagraph/src/TextLine.h"
#include "modules/skparagraph/tests/SkParagraphTestUtils.h"
#include "tests/Test.h"
#include "tools/fonts/FontToolUtils.h"

#include <string.h>
#include <cstdlib>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

using namespace skia::textlayout;
using namespace skia::textlayout::test;

UNIX_ONLY_TEST(SkParagraph_SimpleRedParagraph, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)
    const char* text = "I am RED";
    const size_t len = strlen(text);

    ParagraphStyle paragraph_style;
    paragraph_style.turnHintingOff();
    ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());

    TextStyle text_style;
    text_style.setFontFamilies({SkString("Roboto")});
    text_style.setColor(SK_ColorRED);
    builder.pushStyle(text_style);
    builder.addText(text, len);
    builder.pop();

    auto paragraph = builder.Build();
    paragraph->layout(TestCanvasWidth);
    REPORTER_ASSERT(reporter, paragraph->unresolvedGlyphs() == 0);

    auto impl = static_cast<ParagraphImpl*>(paragraph.get());
    REPORTER_ASSERT(reporter, impl->runs().size() == 1);
    REPORTER_ASSERT(reporter, impl->styles().size() == 1);  // paragraph style does not count
    REPORTER_ASSERT(reporter, impl->styles()[0].fStyle.equals(text_style));

    size_t index = 0;
    for (auto& line : impl->lines()) {
        line.scanStyles(StyleType::kDecorations,
                        [reporter, &index](TextRange textRange,
                                           const TextStyle& style,
                                           const TextLine::ClipContext& context) {
                            REPORTER_ASSERT(reporter, index == 0);
                            REPORTER_ASSERT(reporter, style.getColor() == SK_ColorRED);
                            ++index;
                            return true;
                        });
    }
}

// Checked: DIFF+ (Space between 1 & 2 style blocks)
UNIX_ONLY_TEST(SkParagraph_RainbowParagraph, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    TestCanvas canvas("SkParagraph_RainbowParagraph.png");
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)
    const char* text1 = "Red Roboto";               // [0:10)
    const char* text2 = "big Greeen Default";       // [10:28)
    const char* text3 = "Defcolor Homemade Apple";  // [28:51)
    const char* text4 = "Small Blue Roboto";        // [51:68)
    const char* text41 = "Small Blue ";
    const char* text5 =
            "Continue Last Style With lots of words to check if it overlaps "
            "properly or not";  // [68:)
    const char* text42 =
            "Roboto"
            "Continue Last Style With lots of words to check if it overlaps "
            "properly or not";

    ParagraphStyle paragraph_style;
    paragraph_style.turnHintingOff();
    paragraph_style.setTextAlign(TextAlign::kLeft);
    paragraph_style.setMaxLines(2);
    ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());

    TextStyle text_style1;
    text_style1.setFontFamilies({SkString("Roboto")});

    text_style1.setColor(SK_ColorRED);
    builder.pushStyle(text_style1);
    builder.addText(text1, strlen(text1));

    TextStyle text_style2;
    text_style2.setFontFamilies({SkString("Roboto")});
    text_style2.setFontSize(50);
    text_style2.setFontStyle(SkFontStyle(
            SkFontStyle::kMedium_Weight, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant));
    text_style2.setLetterSpacing(10);
    text_style2.setDecorationColor(SK_ColorBLACK);
    text_style2.setDecoration((TextDecoration)(TextDecoration::kUnderline |
                                               TextDecoration::kOverline |
                                               TextDecoration::kLineThrough));
    text_style2.setWordSpacing(30);
    text_style2.setColor(SK_ColorGREEN);
    builder.pushStyle(text_style2);
    builder.addText(text2, strlen(text2));

    TextStyle text_style3;
    text_style3.setFontFamilies({SkString("Homemade Apple")});
    text_style3.setColor(SK_ColorBLACK);
    builder.pushStyle(text_style3);
    builder.addText(text3, strlen(text3));

    TextStyle text_style4;
    text_style4.setFontFamilies({SkString("Roboto")});
    text_style4.setFontSize(14);
    text_style4.setDecorationColor(SK_ColorBLACK);
    text_style4.setDecoration((TextDecoration)(TextDecoration::kUnderline |
                                               TextDecoration::kOverline |
                                               TextDecoration::kLineThrough));
    text_style4.setColor(SK_ColorBLUE);
    builder.pushStyle(text_style4);
    builder.addText(text4, strlen(text4));

    builder.addText(text5, strlen(text5));
    builder.pop();

    auto paragraph = builder.Build();
    paragraph->layout(1000);
    paragraph->paint(canvas.get(), 0, 0);

    REPORTER_ASSERT(reporter, paragraph->unresolvedGlyphs() == 0);

    auto impl = static_cast<ParagraphImpl*>(paragraph.get());
    REPORTER_ASSERT(reporter, impl->runs().size() == 4);
    REPORTER_ASSERT(reporter, impl->styles().size() == 4);
    REPORTER_ASSERT(reporter, impl->lines().size() == 2);

    auto rects = paragraph->getRectsForRange(
            0, impl->text().size(), RectHeightStyle::kMax, RectWidthStyle::kTight);
    canvas.drawRects(SK_ColorMAGENTA, rects);

    size_t index = 0;
    impl->lines()[0].scanStyles(
            StyleType::kAllAttributes,
            [&](TextRange textRange, const TextStyle& style, const TextLine::ClipContext& context) {
                switch (index) {
                    case 0:
                        REPORTER_ASSERT(reporter, style.equals(text_style1));
                        REPORTER_ASSERT(reporter, equal(impl->text().data(), textRange, text1));
                        break;
                    case 1:
                        REPORTER_ASSERT(reporter, style.equals(text_style2));
                        REPORTER_ASSERT(reporter, equal(impl->text().data(), textRange, text2));
                        break;
                    case 2:
                        REPORTER_ASSERT(reporter, style.equals(text_style3));
                        REPORTER_ASSERT(reporter, equal(impl->text().data(), textRange, text3));
                        break;
                    case 3:
                        REPORTER_ASSERT(reporter, style.equals(text_style4));
                        REPORTER_ASSERT(reporter, equal(impl->text().data(), textRange, text41));
                        break;
                    default:
                        REPORTER_ASSERT(reporter, false);
                        break;
                }
                ++index;
                return true;
            });
    impl->lines()[1].scanStyles(
            StyleType::kAllAttributes,
            [&](TextRange textRange, const TextStyle& style, const TextLine::ClipContext& context) {
                switch (index) {
                    case 4:
                        REPORTER_ASSERT(reporter, style.equals(text_style4));
                        REPORTER_ASSERT(reporter, equal(impl->text().data(), textRange, text42));
                        break;
                    default:
                        REPORTER_ASSERT(reporter, false);
                        break;
                }
                ++index;
                return true;
            });
    REPORTER_ASSERT(reporter, index == 5);
}

UNIX_ONLY_TEST(SkParagraph_BoldParagraph, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)
    TestCanvas canvas("SkParagraph_BoldParagraph.png");
    const char* text = "This is Red max bold text!";
    const size_t len = strlen(text);

    ParagraphStyle paragraph_style;
    paragraph_style.turnHintingOff();
    ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());

    TextStyle text_style;
    text_style.setFontFamilies({SkString("Roboto")});
    text_style.setColor(SK_ColorRED);
    text_style.setFontSize(60);
    text_style.setLetterSpacing(0);
    text_style.setFontStyle(SkFontStyle(
            SkFontStyle::kBlack_Weight, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant));
    builder.pushStyle(text_style);
    builder.addText(text, len);
    builder.pop();

    auto paragraph = builder.Build();
    paragraph->layout(VeryLongCanvasWidth);
    paragraph->paint(canvas.get(), 10.0, 60.0);

    REPORTER_ASSERT(reporter, paragraph->unresolvedGlyphs() == 0);

    auto impl = static_cast<ParagraphImpl*>(paragraph.get());

    REPORTER_ASSERT(reporter, impl->runs().size() == 1);
    REPORTER_ASSERT(reporter, impl->styles().size() == 1);
    REPORTER_ASSERT(reporter, impl->lines().size() == 1);

    size_t index = 0;
    impl->lines()[0].scanStyles(
            StyleType::kAllAttributes,
            [&](TextRange textRange, const TextStyle& style, const TextLine::ClipContext& context) {
                REPORTER_ASSERT(reporter, style.equals(text_style));
                REPORTER_ASSERT(reporter, equal(impl->text().data(), textRange, text));
                ++index;
                return true;
            });
    REPORTER_ASSERT(reporter, index == 1);
}

UNIX_ONLY_TEST(SkParagraph_DecorationsParagraph, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)
    TestCanvas canvas("SkParagraph_DecorationsParagraph.png");
    const char* text1 = "This text should be";
    const char* text2 = " decorated even when";
    const char* text3 = " wrapped around to";
    const char* text4 = " the next line.";
    const char* text5 = " Otherwise, bad things happen.";

    ParagraphStyle paragraph_style;
    paragraph_style.setMaxLines(14);
    paragraph_style.setTextAlign(TextAlign::kLeft);
    paragraph_style.turnHintingOff();
    ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());

    TextStyle text_style;
    text_style.setFontFamilies({SkString("Roboto")});
    text_style.setFontSize(26);
    text_style.setLetterSpacing(0);
    text_style.setWordSpacing(5);
    text_style.setColor(SK_ColorBLACK);
    text_style.setHeight(2);
    text_style.setDecoration(TextDecoration::kUnderline);
    text_style.setDecorationColor(SK_ColorBLACK);
    text_style.setDecoration((TextDecoration)(TextDecoration::kUnderline |
                                              TextDecoration::kOverline |
                                              TextDecoration::kLineThrough));
    text_style.setDecorationStyle(TextDecorationStyle::kSolid);
    text_style.setDecorationColor(SK_ColorBLACK);
    text_style.setDecorationThicknessMultiplier(2.0);
    builder.pushStyle(text_style);
    builder.addText(text1, strlen(text1));

    text_style.setDecorationStyle(TextDecorationStyle::kDouble);
    text_style.setDecorationColor(SK_ColorBLUE);
    text_style.setDecorationThicknessMultiplier(1.0);
    builder.pushStyle(text_style);
    builder.addText(text2, strlen(text2));

    text_style.setDecorationStyle(TextDecorationStyle::kDotted);
    text_style.setDecorationColor(SK_ColorBLACK);
    builder.pushStyle(text_style);
    builder.addText(text3, strlen(text3));

    text_style.setDecorationStyle(TextDecorationStyle::kDashed);
    text_style.setDecorationColor(SK_ColorBLACK);
    text_style.setDecorationThicknessMultiplier(3.0);
    builder.pushStyle(text_style);
    builder.addText(text4, strlen(text4));

    text_style.setDecorationStyle(TextDecorationStyle::kWavy);
    text_style.setDecorationColor(SK_ColorRED);
    text_style.setDecorationThicknessMultiplier(1.0);
    builder.pushStyle(text_style);
    builder.addText(text5, strlen(text5));
    builder.pop();

    auto paragraph = builder.Build();
    paragraph->layout(TestCanvasWidth - 100);
    paragraph->paint(canvas.get(), 0, 0);

    auto impl = static_cast<ParagraphImpl*>(paragraph.get());

    size_t index = 0;
    for (auto& line : impl->lines()) {
        line.scanStyles(
                StyleType::kDecorations,
                [&](TextRange textRange,
                    const TextStyle& style,
                    const TextLine::ClipContext& context) {
                    auto decoration = (TextDecoration)(TextDecoration::kUnderline |
                                                       TextDecoration::kOverline |
                                                       TextDecoration::kLineThrough);
                    REPORTER_ASSERT(reporter, style.getDecorationType() == decoration);
                    switch (index) {
                        case 0:
                            REPORTER_ASSERT(
                                    reporter,
                                    style.getDecorationStyle() == TextDecorationStyle::kSolid);
                            REPORTER_ASSERT(reporter, style.getDecorationColor() == SK_ColorBLACK);
                            REPORTER_ASSERT(reporter,
                                            style.getDecorationThicknessMultiplier() == 2.0);
                            break;
                        case 1:  // The style appears on 2 lines so it has 2 pieces
                            REPORTER_ASSERT(
                                    reporter,
                                    style.getDecorationStyle() == TextDecorationStyle::kDouble);
                            REPORTER_ASSERT(reporter, style.getDecorationColor() == SK_ColorBLUE);
                            REPORTER_ASSERT(reporter,
                                            style.getDecorationThicknessMultiplier() == 1.0);
                            break;
                        case 2:
                            REPORTER_ASSERT(
                                    reporter,
                                    style.getDecorationStyle() == TextDecorationStyle::kDotted);
                            REPORTER_ASSERT(reporter, style.getDecorationColor() == SK_ColorBLACK);
                            REPORTER_ASSERT(reporter,
                                            style.getDecorationThicknessMultiplier() == 1.0);
                            break;
                        case 3:
                        case 4:
                            REPORTER_ASSERT(
                                    reporter,
                                    style.getDecorationStyle() == TextDecorationStyle::kDashed);
                            REPORTER_ASSERT(reporter, style.getDecorationColor() == SK_ColorBLACK);
                            REPORTER_ASSERT(reporter,
                                            style.getDecorationThicknessMultiplier() == 3.0);
                            break;
                        case 5:
                            REPORTER_ASSERT(
                                    reporter,
                                    style.getDecorationStyle() == TextDecorationStyle::kWavy);
                            REPORTER_ASSERT(reporter, style.getDecorationColor() == SK_ColorRED);
                            REPORTER_ASSERT(reporter,
                                            style.getDecorationThicknessMultiplier() == 1.0);
                            break;
                        default:
                            REPORTER_ASSERT(reporter, false);
                            break;
                    }
                    ++index;
                    return true;
                });
    }
}

namespace {
// Records glyphs and decoration paths in absolute coordinates so the test can check where
// the drawn underline is interrupted against where the drawn glyphs actually are. Also records
// the paint of every decoration, with the translation of the painter it is drawn under
class GapsRecordingPainter final : public ParagraphPainter {
public:
    struct Blob {
        sk_sp<SkTextBlob> fBlob;
        SkPoint fOrigin;
    };
    struct Path {
        SkPath fPath;
        SkPoint fOrigin;
        SkPaint fPaint;
    };
    struct Decoration {
        SkPaint fPaint;
        SkPoint fOrigin;
    };
    std::vector<Blob> fBlobs;
    std::vector<Path> fPaths;
    std::vector<SkRect> fFilledRects;
    std::vector<Decoration> fDecorations;

    void drawTextBlob(const sk_sp<SkTextBlob>& blob,
                      SkScalar x,
                      SkScalar y,
                      const SkPaintOrID&) override {
        fBlobs.push_back({blob, fOrigin + SkPoint::Make(x, y)});
    }
    void drawTextShadow(const sk_sp<SkTextBlob>&, SkScalar, SkScalar, SkColor, SkScalar) override {}
    void drawRect(const SkRect&, const SkPaintOrID&) override {}
    void drawFilledRect(const SkRect& rect, const DecorationStyle& decorStyle) override {
        fFilledRects.push_back(rect.makeOffset(fOrigin));
        fDecorations.push_back({decorStyle.skPaint(), fOrigin});
    }
    void drawPath(const SkPath& path, const DecorationStyle& decorStyle) override {
        fPaths.push_back({path, fOrigin, decorStyle.skPaint()});
        fDecorations.push_back({decorStyle.skPaint(), fOrigin});
    }
    void drawLine(
            SkScalar, SkScalar, SkScalar, SkScalar, const DecorationStyle& decorStyle) override {
        fDecorations.push_back({decorStyle.skPaint(), fOrigin});
    }
    void clipRect(const SkRect&) override {}
    void translate(SkScalar dx, SkScalar dy) override { fOrigin += SkPoint::Make(dx, dy); }
    void save() override { fStack.push_back(fOrigin); }
    void restore() override {
        fOrigin = fStack.back();
        fStack.pop_back();
    }

    std::unique_ptr<Paragraph> paintUnderlineGaps(const char* text,
                                                  SkScalar baselineShift = 0.0f,
                                                  SkScalar height = 0.0f,
                                                  bool halfLeading = false) {
        auto fontCollection = sk_make_sp<FontCollection>();
        fontCollection->setDefaultFontManager(ToolUtils::TestFontMgr());
        ParagraphStyle paragraphStyle;
        TextStyle textStyle;
        textStyle.setFontSize(50.0f);
        textStyle.setColor(SK_ColorBLACK);
        textStyle.setDecoration(TextDecoration::kUnderline);
        textStyle.setDecorationMode(TextDecorationMode::kGaps);
        textStyle.setDecorationStyle(TextDecorationStyle::kSolid);
        textStyle.setBaselineShift(baselineShift);
        textStyle.setHeightOverride(height != 0);
        textStyle.setHeight(height);
        textStyle.setHalfLeading(halfLeading);

        ParagraphBuilderImpl builder(paragraphStyle, fontCollection, get_unicode());
        builder.pushStyle(textStyle);
        builder.addText(text);
        builder.pop();
        auto paragraph = builder.Build();
        paragraph->layout(1000.0f);
        paragraph->paint(this, 0, 0);
        return paragraph;
    }

private:
    SkPoint fOrigin = {0, 0};
    std::vector<SkPoint> fStack;
};
}  // namespace

// Underline gaps must hug the drawn glyphs regardless of baselineShift or height
DEF_TEST(SkParagraph_UnderlineGapsFollowDrawnGlyphs, reporter) {
    auto check = [&](SkScalar baselineShift, SkScalar height, bool halfLeading) {
        GapsRecordingPainter painter;
        painter.paintUnderlineGaps("gjpqy", baselineShift, height, halfLeading);
        REPORTER_ASSERT(reporter, painter.fBlobs.size() == 1);
        REPORTER_ASSERT(reporter, painter.fPaths.size() == 1);
        if (painter.fBlobs.size() != 1 || painter.fPaths.size() != 1) {
            return;
        }
        const auto& blob = painter.fBlobs[0];
        const auto& path = painter.fPaths[0];
        SkSpan<const SkPoint> points = path.fPath.points();
        // Without any gap the path holds only its two end points
        REPORTER_ASSERT(reporter, points.size() > 2);
        if (points.size() <= 2) {
            return;
        }

        // Decorations::calculateGaps() intersects glyphs with [top, top + thickness]
        // and keeps the underline one thickness (halo) away from every intersection
        const SkScalar thickness = path.fPaint.getStrokeWidth();
        const SkScalar top = path.fOrigin.fY + points[0].fY - blob.fOrigin.fY;
        const SkScalar bounds[2] = {top, top + thickness};
        int count = blob.fBlob->getIntercepts(bounds, nullptr, &path.fPaint);
        std::vector<SkScalar> intercepts(count);
        blob.fBlob->getIntercepts(bounds, intercepts.data(), &path.fPaint);
        REPORTER_ASSERT(reporter, count > 0);

        for (size_t i = 1; i + 1 < points.size(); ++i) {
            const SkScalar x = path.fOrigin.fX + points[i].fX - blob.fOrigin.fX;
            bool hugsGlyph = false;
            for (int j = 0; j < count; ++j) {
                const SkScalar edge = intercepts[j] + (j % 2 == 0 ? -thickness : thickness);
                hugsGlyph |= SkScalarNearlyEqual(x, edge, EPSILON100);
            }
            REPORTER_ASSERT(reporter,
                            hugsGlyph,
                            "shift=%g height=%g halfLeading=%d gap edge %g",
                            baselineShift,
                            height,
                            halfLeading,
                            x);
        }
    };
    check(0.0f, 0.0f, false);
    check(-12.0f, 0.0f, false);
    check(12.0f, 0.0f, false);
    check(0.0f, 2.0f, false);
    check(0.0f, 2.0f, true);
}

// An underline in gaps mode that no glyph crosses must still be drawn in full
DEF_TEST(SkParagraph_UnderlineGapsWithoutIntersections, reporter) {
    GapsRecordingPainter painter;
    auto paragraph = painter.paintUnderlineGaps("aaa");
    REPORTER_ASSERT(reporter, painter.fPaths.size() == 1);
    if (painter.fPaths.size() != 1) {
        return;
    }
    SkSpan<const SkPoint> points = painter.fPaths[0].fPath.points();
    REPORTER_ASSERT(reporter, points.size() == 2);
    if (points.size() != 2) {
        return;
    }
    REPORTER_ASSERT(reporter,
                    SkScalarNearlyEqual(
                            points[1].fX - points[0].fX, paragraph->getLongestLine(), EPSILON100));
}

// Overline, underline, and line-through must shift vertically by exactly baselineShift,
// maintaining a constant offset from the drawn glyphs
DEF_TEST(SkParagraph_DecorationsFollowBaselineShift, reporter) {
    auto fontCollection = sk_make_sp<FontCollection>();
    fontCollection->setDefaultFontManager(ToolUtils::TestFontMgr());

    auto measure = [&](TextDecoration decoration, SkScalar baselineShift, SkScalar height) {
        ParagraphStyle paragraphStyle;
        TextStyle unshiftedStyle;
        unshiftedStyle.setFontSize(50.0f);
        unshiftedStyle.setHeightOverride(height != 0);
        unshiftedStyle.setHeight(height);

        TextStyle shiftedStyle = unshiftedStyle;
        shiftedStyle.setColor(SK_ColorBLACK);
        shiftedStyle.setDecoration(decoration);
        shiftedStyle.setDecorationStyle(TextDecorationStyle::kSolid);
        shiftedStyle.setBaselineShift(baselineShift);

        ParagraphBuilderImpl builder(paragraphStyle, fontCollection, get_unicode());
        builder.pushStyle(unshiftedStyle);
        builder.addText("Anchor ");
        builder.pushStyle(shiftedStyle);
        builder.addText("Shifted");
        builder.pop();
        builder.pop();
        auto paragraph = builder.Build();
        paragraph->layout(1000.0f);

        GapsRecordingPainter painter;
        paragraph->paint(&painter, 0, 0);
        REPORTER_ASSERT(reporter, painter.fBlobs.size() == 2);
        REPORTER_ASSERT(reporter, painter.fFilledRects.size() == 1);
        if (painter.fBlobs.size() != 2 || painter.fFilledRects.size() != 1) {
            return 0.0f;
        }
        return painter.fFilledRects[0].centerY() - painter.fBlobs[1].fOrigin.fY;
    };

    for (auto decoration :
         {TextDecoration::kUnderline, TextDecoration::kOverline, TextDecoration::kLineThrough}) {
        for (SkScalar height : {0.0f, 2.0f}) {
            const SkScalar baseOffset = measure(decoration, 0.0f, height);
            for (SkScalar shift : {-15.0f, 15.0f}) {
                const SkScalar shiftedOffset = measure(decoration, shift, height);
                REPORTER_ASSERT(reporter,
                                SkScalarNearlyEqual(shiftedOffset, baseOffset, 1.0f),
                                "decoration=%d height=%g shift=%g expected=%g got=%g",
                                static_cast<int>(decoration),
                                height,
                                shift,
                                baseOffset,
                                shiftedOffset);
            }
        }
    }
}

UNIX_ONLY_TEST(SkParagraph_ItalicsParagraph, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)
    TestCanvas canvas("SkParagraph_ItalicsParagraph.png");
    const char* text1 = "No italic ";
    const char* text2 = "Yes Italic ";
    const char* text3 = "No Italic again.";

    ParagraphStyle paragraph_style;
    paragraph_style.turnHintingOff();
    ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());

    TextStyle text_style;
    text_style.setFontFamilies({SkString("Roboto")});
    text_style.setFontSize(10);
    text_style.setColor(SK_ColorRED);
    builder.pushStyle(text_style);
    builder.addText(text1, strlen(text1));

    text_style.setFontStyle(SkFontStyle(
            SkFontStyle::kNormal_Weight, SkFontStyle::kNormal_Width, SkFontStyle::kItalic_Slant));
    builder.pushStyle(text_style);
    builder.addText(text2, strlen(text2));
    builder.pop();
    builder.addText(text3, strlen(text3));

    auto paragraph = builder.Build();
    paragraph->layout(TestCanvasWidth);
    paragraph->paint(canvas.get(), 0, 0);

    auto impl = static_cast<ParagraphImpl*>(paragraph.get());

    REPORTER_ASSERT(reporter, impl->runs().size() == 3);
    REPORTER_ASSERT(reporter, impl->styles().size() == 3);
    REPORTER_ASSERT(reporter, impl->lines().size() == 1);
    auto& line = impl->lines()[0];
    size_t index = 0;
    line.scanStyles(
            StyleType::kForeground,
            [&](TextRange textRange, const TextStyle& style, const TextLine::ClipContext& context) {
                switch (index) {
                    case 0:
                        REPORTER_ASSERT(
                                reporter,
                                style.getFontStyle().slant() == SkFontStyle::kUpright_Slant);
                        break;
                    case 1:
                        REPORTER_ASSERT(reporter,
                                        style.getFontStyle().slant() == SkFontStyle::kItalic_Slant);
                        break;
                    case 2:
                        REPORTER_ASSERT(
                                reporter,
                                style.getFontStyle().slant() == SkFontStyle::kUpright_Slant);
                        break;
                    default:
                        REPORTER_ASSERT(reporter, false);
                        break;
                }
                ++index;
                return true;
            });
}

// Checked: NO DIFF
UNIX_ONLY_TEST(SkParagraph_UnderlineShiftParagraph, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)
    TestCanvas canvas("SkParagraph_UnderlineShiftParagraph.png");
    const char* text1 = "fluttser ";
    const char* text2 = "mdje";
    const char* text3 = "fluttser mdje";

    ParagraphStyle paragraph_style;
    paragraph_style.turnHintingOff();
    paragraph_style.setTextAlign(TextAlign::kLeft);
    paragraph_style.setMaxLines(2);
    ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());

    TextStyle text_style;
    text_style.setFontFamilies({SkString("Roboto")});
    text_style.setColor(SK_ColorBLACK);
    builder.pushStyle(text_style);
    builder.addText(text1, strlen(text1));
    text_style.setDecoration(TextDecoration::kUnderline);
    text_style.setDecorationColor(SK_ColorBLACK);
    builder.pushStyle(text_style);
    builder.addText(text2, strlen(text2));
    builder.pop();

    auto paragraph = builder.Build();
    paragraph->layout(TestCanvasWidth);
    paragraph->paint(canvas.get(), 0, 0);

    auto impl = static_cast<ParagraphImpl*>(paragraph.get());

    ParagraphBuilderImpl builder1(paragraph_style, fontCollection, get_unicode());
    text_style.setDecoration(TextDecoration::kNoDecoration);
    builder1.pushStyle(text_style);
    builder1.addText(text3, strlen(text3));
    builder1.pop();

    auto paragraph1 = builder1.Build();
    paragraph1->layout(TestCanvasWidth);
    paragraph1->paint(canvas.get(), 0, 25);

    auto impl1 = static_cast<ParagraphImpl*>(paragraph1.get());

    REPORTER_ASSERT(reporter, impl->lines().size() == 1);
    REPORTER_ASSERT(reporter, impl1->lines().size() == 1);

    auto rect = paragraph->getRectsForRange(0, 12, RectHeightStyle::kMax, RectWidthStyle::kTight)
                        .front()
                        .rect;
    auto rect1 = paragraph1->getRectsForRange(0, 12, RectHeightStyle::kMax, RectWidthStyle::kTight)
                         .front()
                         .rect;
    REPORTER_ASSERT(reporter, rect.fLeft == rect1.fLeft);
    REPORTER_ASSERT(reporter, rect.fRight == rect1.fRight);

    for (size_t i = 0; i < 12; ++i) {
        // Not all ranges produce a rectangle ("fl" goes into one cluster so [0:1) is empty)
        auto r1 = paragraph->getRectsForRange(
                i, i + 1, RectHeightStyle::kMax, RectWidthStyle::kTight);
        auto r2 = paragraph1->getRectsForRange(
                i, i + 1, RectHeightStyle::kMax, RectWidthStyle::kTight);

        REPORTER_ASSERT(reporter, r1.size() == r2.size());
        if (!r1.empty() && !r2.empty()) {
            REPORTER_ASSERT(reporter, r1.front().rect.fLeft == r2.front().rect.fLeft);
            REPORTER_ASSERT(reporter, r1.front().rect.fRight == r2.front().rect.fRight);
        }
    }
}

// Checked: NO DIFF
UNIX_ONLY_TEST(SkParagraph_SimpleShadow, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)
    TestCanvas canvas("SkParagraph_SimpleShadow.png");
    const char* text = "Hello World Text Dialog";
    const size_t len = strlen(text);

    ParagraphStyle paragraph_style;
    paragraph_style.turnHintingOff();
    ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());

    TextStyle text_style;
    text_style.setFontFamilies({SkString("Roboto")});
    text_style.setColor(SK_ColorBLACK);
    text_style.addShadow(TextShadow(SK_ColorBLACK, SkPoint::Make(2.0f, 2.0f), 1.0));
    builder.pushStyle(text_style);
    builder.addText(text, len);

    auto paragraph = builder.Build();
    paragraph->layout(TestCanvasWidth);
    paragraph->paint(canvas.get(), 10.0, 15.0);

    auto impl = static_cast<ParagraphImpl*>(paragraph.get());

    REPORTER_ASSERT(reporter, impl->runs().size() == 1);
    REPORTER_ASSERT(reporter, impl->styles().size() == 1);
    size_t index = 0;
    for (auto& line : impl->lines()) {
        line.scanStyles(StyleType::kShadow,
                        [&](TextRange textRange,
                            const TextStyle& style,
                            const TextLine::ClipContext& context) {
                            REPORTER_ASSERT(reporter, index == 0 && style.equals(text_style));
                            ++index;
                            return true;
                        });
    }
}

// Checked: NO DIFF
UNIX_ONLY_TEST(SkParagraph_ComplexShadow, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)
    TestCanvas canvas("SkParagraph_ComplexShadow.png");
    const char* text = "Text Chunk ";
    const size_t len = strlen(text);

    ParagraphStyle paragraph_style;
    paragraph_style.turnHintingOff();
    ParagraphBuilderImpl builder(paragraph_style, fontCollection, get_unicode());

    TextStyle text_style;
    text_style.setFontFamilies({SkString("Roboto")});
    text_style.setColor(SK_ColorBLACK);
    text_style.addShadow(TextShadow(SK_ColorBLACK, SkPoint::Make(2.0f, 2.0f), 1.0f));
    builder.pushStyle(text_style);
    builder.addText(text, len);

    text_style.addShadow(TextShadow(SK_ColorRED, SkPoint::Make(2.0f, 2.0f), 5.0f));
    text_style.addShadow(TextShadow(SK_ColorGREEN, SkPoint::Make(10.0f, -5.0f), 3.0f));
    builder.pushStyle(text_style);
    builder.addText(text, len);
    builder.pop();

    builder.addText(text, len);

    text_style.addShadow(TextShadow(SK_ColorRED, SkPoint::Make(0.0f, 1.0f), 0.0f));
    builder.pushStyle(text_style);
    builder.addText(text, len);
    builder.pop();

    builder.addText(text, len);

    auto paragraph = builder.Build();
    paragraph->layout(TestCanvasWidth);
    paragraph->paint(canvas.get(), 10.0, 15.0);

    auto impl = static_cast<ParagraphImpl*>(paragraph.get());

    size_t index = 0;
    for (auto& line : impl->lines()) {
        line.scanStyles(StyleType::kShadow,
                        [&](TextRange textRange,
                            const TextStyle& style,
                            const TextLine::ClipContext& context) {
                            ++index;
                            switch (index) {
                                case 1:
                                    REPORTER_ASSERT(reporter, style.getShadowNumber() == 1);
                                    break;
                                case 2:
                                    REPORTER_ASSERT(reporter, style.getShadowNumber() == 3);
                                    break;
                                case 3:
                                    REPORTER_ASSERT(reporter, style.getShadowNumber() == 1);
                                    break;
                                case 4:
                                    REPORTER_ASSERT(reporter, style.getShadowNumber() == 4);
                                    REPORTER_ASSERT(reporter, style.equals(text_style));
                                    break;
                                case 5:
                                    REPORTER_ASSERT(reporter, style.getShadowNumber() == 1);
                                    break;
                                default:
                                    REPORTER_ASSERT(reporter, false);
                            }
                            return true;
                        });
    }
}

namespace {
// The color a recorded decoration paints at a point of the canvas the paragraph is painted on
SkColor color_at(const GapsRecordingPainter::Decoration& decoration, SkPoint point) {
    SkBitmap bitmap;
    bitmap.allocN32Pixels(1, 1);
    bitmap.eraseColor(SK_ColorTRANSPARENT);
    SkCanvas canvas(bitmap);
    canvas.translate(decoration.fOrigin.fX - point.fX, decoration.fOrigin.fY - point.fY);
    canvas.drawPaint(decoration.fPaint);
    return bitmap.getColor(0, 0);
}
}  // namespace

// Without a decoration color, decorations must be painted with the shader of the text, lined up
// with the text wherever the paragraph is painted
DEF_TEST(SkParagraph_DecorationsUseForegroundShader, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)
    const char* text = "Hello";
    const size_t len = strlen(text);

    // One color left of kStopX and another right of it, in the coordinates of the canvas
    constexpr SkScalar kStopX = 100;
    auto makeForeground = [&](SkColor4f left, SkColor4f right, U8CPU alpha = 0xFF) {
        const SkColor4f colors[] = {left, left, right, right};
        const float positions[] = {0, 0.5f, 0.5f, 1};
        const SkPoint points[] = {{0, 0}, {2 * kStopX, 0}};
        SkPaint foreground;
        foreground.setShader(SkShaders::LinearGradient(
                points, SkGradient(SkGradient::Colors(colors, positions, SkTileMode::kClamp), {})));
        foreground.setAlpha(alpha);
        return foreground;
    };

    auto build = [&](SkColor decorationColor) {
        ParagraphStyle paragraphStyle;
        TextStyle textStyle;
        textStyle.setFontFamilies({SkString("Roboto")});
        textStyle.setFontSize(50.0f);
        textStyle.setForegroundPaint(makeForeground(SkColors::kRed, SkColors::kGreen));
        textStyle.setDecoration(TextDecoration::kUnderline);
        textStyle.setDecorationStyle(TextDecorationStyle::kSolid);
        textStyle.setDecorationMode(TextDecorationMode::kThrough);
        textStyle.setDecorationColor(decorationColor);

        ParagraphBuilderImpl builder(paragraphStyle, fontCollection, get_unicode());
        builder.pushStyle(textStyle);
        builder.addText(text, len);
        builder.pop();
        auto paragraph = builder.Build();
        paragraph->layout(TestCanvasWidth);
        REPORTER_ASSERT(reporter, paragraph->unresolvedGlyphs() == 0);
        return paragraph;
    };

    // The paragraph is painted away from the origin, so that the shader lines up with the text
    // only if the decoration undoes the translation of the painter
    auto check = [&](Paragraph* paragraph, SkColor expectedLeft, SkColor expectedRight) {
        GapsRecordingPainter painter;
        paragraph->paint(&painter, 30, 20);
        REPORTER_ASSERT(reporter, painter.fDecorations.size() == 1);
        if (painter.fDecorations.size() != 1) {
            return;
        }
        for (auto [x, expected] :
             {std::pair{kStopX - 8, expectedLeft}, std::pair{kStopX + 8, expectedRight}}) {
            SkColor color = color_at(painter.fDecorations[0], {x, 0});
            REPORTER_ASSERT(
                    reporter, color == expected, "x=%g expected=%08x got=%08x", x, expected, color);
        }
    };

    auto shaded = build(SK_ColorTRANSPARENT);
    check(shaded.get(), SK_ColorRED, SK_ColorGREEN);

    // Updating the foreground updates the decorations too
    shaded->updateForegroundPaint(0, len, makeForeground(SkColors::kBlue, SkColors::kYellow));
    shaded->markDirty();
    shaded->layout(TestCanvasWidth);
    check(shaded.get(), SK_ColorBLUE, SK_ColorYELLOW);

    // The alpha of the foreground applies to the decorations, as it does to the text
    shaded->updateForegroundPaint(0, len, makeForeground(SkColors::kRed, SkColors::kGreen, 0x80));
    shaded->markDirty();
    shaded->layout(TestCanvasWidth);
    check(shaded.get(), SkColorSetA(SK_ColorRED, 0x80), SkColorSetA(SK_ColorGREEN, 0x80));

    // A decoration color wins over the shader
    auto colored = build(SK_ColorBLUE);
    check(colored.get(), SK_ColorBLUE, SK_ColorBLUE);
}

// Without a decoration color, decorations must be painted with the color of a foreground paint
// without a shader too, but with the color of the style when the foreground is a paint ID
DEF_TEST(SkParagraph_DecorationsUseForegroundColor, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)

    auto check = [&](const std::function<void(TextStyle&)>& setForeground, SkColor expected) {
        ParagraphStyle paragraphStyle;
        TextStyle textStyle;
        textStyle.setFontFamilies({SkString("Roboto")});
        textStyle.setFontSize(50.0f);
        textStyle.setDecoration(TextDecoration::kUnderline);
        textStyle.setDecorationStyle(TextDecorationStyle::kSolid);
        textStyle.setDecorationMode(TextDecorationMode::kThrough);
        setForeground(textStyle);

        ParagraphBuilderImpl builder(paragraphStyle, fontCollection, get_unicode());
        builder.pushStyle(textStyle);
        builder.addText("Hello");
        builder.pop();
        auto paragraph = builder.Build();
        paragraph->layout(TestCanvasWidth);
        REPORTER_ASSERT(reporter, paragraph->unresolvedGlyphs() == 0);

        GapsRecordingPainter painter;
        paragraph->paint(&painter, 0, 0);
        REPORTER_ASSERT(reporter, painter.fDecorations.size() == 1);
        if (painter.fDecorations.size() != 1) {
            return;
        }
        REPORTER_ASSERT(reporter, painter.fDecorations[0].fPaint.getShader() == nullptr);
        SkColor color = color_at(painter.fDecorations[0], {0, 0});
        REPORTER_ASSERT(reporter, color == expected, "expected=%08x got=%08x", expected, color);
    };

    auto setForegroundColor = [](TextStyle& style, SkColor color) {
        SkPaint foreground;
        foreground.setColor(color);
        style.setForegroundPaint(foreground);
    };

    // The color of the style is ignored, as it is for the text
    check(
            [&](TextStyle& style) {
                style.setColor(SK_ColorGREEN);
                setForegroundColor(style, SK_ColorRED);
            },
            SK_ColorRED);

    // The alpha of the foreground applies too
    check([&](TextStyle& style) { setForegroundColor(style, SkColorSetA(SK_ColorRED, 0x80)); },
          SkColorSetA(SK_ColorRED, 0x80));

    // A decoration color wins over the foreground paint
    check(
            [&](TextStyle& style) {
                setForegroundColor(style, SK_ColorRED);
                style.setDecorationColor(SK_ColorBLUE);
            },
            SK_ColorBLUE);

    // Only the painter can resolve a paint ID
    check(
            [](TextStyle& style) {
                style.setColor(SK_ColorGREEN);
                style.setForegroundPaintID(0);
            },
            SK_ColorGREEN);
}

// Without a decoration color, decorations must be painted with everything in the foreground paint
// but its style, stroke and path effect, which only fit the glyphs
DEF_TEST(SkParagraph_DecorationsUseForegroundEffects, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)

    SkPaint foreground;
    foreground.setColor(SK_ColorRED);
    foreground.setColorFilter(SkColorFilters::Blend(SK_ColorGREEN, SkBlendMode::kSrcIn));
    foreground.setBlendMode(SkBlendMode::kMultiply);
    foreground.setMaskFilter(SkMaskFilter::MakeBlur(kNormal_SkBlurStyle, 2.0f));
    foreground.setImageFilter(SkImageFilters::Offset(3, 4, nullptr));
    foreground.setDither(true);
    foreground.setStyle(SkPaint::kStroke_Style);
    foreground.setStrokeWidth(10.0f);
    foreground.setStrokeCap(SkPaint::kRound_Cap);
    foreground.setStrokeJoin(SkPaint::kRound_Join);
    foreground.setPathEffect(SkDiscretePathEffect::Make(5.0f, 2.0f));

    ParagraphStyle paragraphStyle;
    TextStyle textStyle;
    textStyle.setFontFamilies({SkString("Roboto")});
    textStyle.setFontSize(50.0f);
    textStyle.setForegroundPaint(foreground);
    textStyle.setDecoration(TextDecoration::kUnderline);
    textStyle.setDecorationStyle(TextDecorationStyle::kSolid);
    textStyle.setDecorationMode(TextDecorationMode::kThrough);

    ParagraphBuilderImpl builder(paragraphStyle, fontCollection, get_unicode());
    builder.pushStyle(textStyle);
    builder.addText("Hello");
    builder.pop();
    auto paragraph = builder.Build();
    paragraph->layout(TestCanvasWidth);
    REPORTER_ASSERT(reporter, paragraph->unresolvedGlyphs() == 0);

    GapsRecordingPainter painter;
    paragraph->paint(&painter, 0, 0);
    REPORTER_ASSERT(reporter, painter.fDecorations.size() == 1);
    if (painter.fDecorations.size() != 1) {
        return;
    }
    const SkPaint& paint = painter.fDecorations[0].fPaint;
    REPORTER_ASSERT(reporter, paint.getColor() == SK_ColorRED);
    REPORTER_ASSERT(reporter, paint.getColorFilter() == foreground.getColorFilter());
    REPORTER_ASSERT(reporter, paint.asBlendMode() == SkBlendMode::kMultiply);
    REPORTER_ASSERT(reporter, paint.getMaskFilter() == foreground.getMaskFilter());
    // Moved to line up with the text
    REPORTER_ASSERT(reporter, paint.getImageFilter() != nullptr);
    REPORTER_ASSERT(reporter, paint.isDither());

    // The decoration's own
    REPORTER_ASSERT(reporter, paint.getStyle() == SkPaint::kStroke_Style);
    REPORTER_ASSERT(reporter, paint.getStrokeWidth() != foreground.getStrokeWidth());
    REPORTER_ASSERT(reporter, paint.getStrokeCap() == SkPaint::kDefault_Cap);
    REPORTER_ASSERT(reporter, paint.getStrokeJoin() == SkPaint::kDefault_Join);
    REPORTER_ASSERT(reporter, paint.getPathEffect() == nullptr);
    REPORTER_ASSERT(reporter, paint.isAntiAlias());
}

// An image filter of the foreground must apply to the decorations in the coordinates it applies to
// the text in, wherever the paragraph is painted
DEF_TEST(SkParagraph_DecorationsLineUpWithTheForegroundImageFilter, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)

    // Crops everything right of kCropX, in the coordinates of the canvas
    constexpr int kCropX = 100;
    SkPaint foreground;
    foreground.setColor(SK_ColorRED);
    foreground.setImageFilter(
            SkImageFilters::Offset(0, 0, nullptr, SkRect::MakeLTRB(0, 0, kCropX, 1000)));

    ParagraphStyle paragraphStyle;
    TextStyle textStyle;
    textStyle.setFontFamilies({SkString("Roboto")});
    textStyle.setFontSize(50.0f);
    textStyle.setForegroundPaint(foreground);
    textStyle.setDecoration(TextDecoration::kUnderline);
    textStyle.setDecorationStyle(TextDecorationStyle::kSolid);
    textStyle.setDecorationMode(TextDecorationMode::kThrough);
    textStyle.setDecorationThicknessMultiplier(3.0f);

    ParagraphBuilderImpl builder(paragraphStyle, fontCollection, get_unicode());
    builder.pushStyle(textStyle);
    // No descenders, so only the underline is painted below the baseline
    builder.addText("Hello");
    builder.pop();
    auto paragraph = builder.Build();
    paragraph->layout(TestCanvasWidth);
    REPORTER_ASSERT(reporter, paragraph->unresolvedGlyphs() == 0);
    REPORTER_ASSERT(reporter, paragraph->getMaxIntrinsicWidth() > kCropX);
    std::vector<LineMetrics> metrics;
    paragraph->getLineMetrics(metrics);
    REPORTER_ASSERT(reporter, metrics.size() == 1);
    if (metrics.size() != 1) {
        return;
    }

    // Painted away from the origin, so that the crop lines up with the text only if the
    // decorations undo the translation of the painter
    constexpr SkPoint kOrigin = {30, 20};
    SkBitmap bitmap;
    bitmap.allocN32Pixels(300, 150);
    bitmap.eraseColor(SK_ColorTRANSPARENT);
    SkCanvas canvas(bitmap);
    paragraph->paint(&canvas, kOrigin.fX, kOrigin.fY);

    auto paintedBelowBaseline = [&](int x) {
        int top = SkScalarCeilToInt(kOrigin.fY + metrics[0].fBaseline) + 2;
        for (int y = top; y < bitmap.height(); ++y) {
            if (SkColorGetA(bitmap.getColor(x, y)) != 0) {
                return true;
            }
        }
        return false;
    };
    REPORTER_ASSERT(reporter, paintedBelowBaseline(kCropX - 8));
    REPORTER_ASSERT(reporter, !paintedBelowBaseline(kCropX + 8));
}

// Adjacent spans that differ only in how the text is painted must each paint their decorations
// like their own text, even though their decorations are otherwise the same
DEF_TEST(SkParagraph_DecorationsOfAdjacentSpansUseTheirOwnForeground, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)

    auto shaderForeground = [](SkColor4f color) {
        const SkColor4f colors[] = {color, color};
        const SkPoint points[] = {{0, 0}, {100, 0}};
        SkPaint foreground;
        foreground.setShader(SkShaders::LinearGradient(
                points, SkGradient(SkGradient::Colors(colors, SkTileMode::kClamp), {})));
        return foreground;
    };

    auto check = [&](const std::function<void(TextStyle&, bool second)>& setForeground,
                     SkColor expectedFirst,
                     SkColor expectedSecond) {
        ParagraphStyle paragraphStyle;
        ParagraphBuilderImpl builder(paragraphStyle, fontCollection, get_unicode());
        for (bool second : {false, true}) {
            TextStyle textStyle;
            textStyle.setFontFamilies({SkString("Roboto")});
            textStyle.setFontSize(50.0f);
            textStyle.setDecoration(TextDecoration::kUnderline);
            textStyle.setDecorationStyle(TextDecorationStyle::kSolid);
            textStyle.setDecorationMode(TextDecorationMode::kThrough);
            setForeground(textStyle, second);
            builder.pushStyle(textStyle);
            builder.addText(second ? "World" : "Hello");
            builder.pop();
        }
        auto paragraph = builder.Build();
        paragraph->layout(TestCanvasWidth);
        REPORTER_ASSERT(reporter, paragraph->unresolvedGlyphs() == 0);

        GapsRecordingPainter painter;
        paragraph->paint(&painter, 0, 0);
        REPORTER_ASSERT(reporter, painter.fDecorations.size() == 2);
        if (painter.fDecorations.size() != 2) {
            return;
        }
        SkColor first = color_at(painter.fDecorations[0], {0, 0});
        SkColor second = color_at(painter.fDecorations[1], {0, 0});
        REPORTER_ASSERT(
                reporter, first == expectedFirst, "expected=%08x got=%08x", expectedFirst, first);
        REPORTER_ASSERT(reporter,
                        second == expectedSecond,
                        "expected=%08x got=%08x",
                        expectedSecond,
                        second);
    };

    // Foreground paints with different shaders
    check(
            [&](TextStyle& style, bool second) {
                style.setForegroundPaint(
                        shaderForeground(second ? SkColors::kGreen : SkColors::kRed));
            },
            SK_ColorRED,
            SK_ColorGREEN);

    // Different colors and no foreground paint
    check([](TextStyle& style,
             bool second) { style.setColor(second ? SK_ColorGREEN : SK_ColorRED); },
          SK_ColorRED,
          SK_ColorGREEN);

    // Foreground paints with different colors and no shader
    check(
            [](TextStyle& style, bool second) {
                SkPaint foreground;
                foreground.setColor(second ? SK_ColorGREEN : SK_ColorRED);
                style.setForegroundPaint(foreground);
            },
            SK_ColorRED,
            SK_ColorGREEN);

    // Different colors and the same paint ID, which decorations are not painted with
    check(
            [](TextStyle& style, bool second) {
                style.setColor(second ? SK_ColorGREEN : SK_ColorRED);
                style.setForegroundPaintID(0);
            },
            SK_ColorRED,
            SK_ColorGREEN);
}

// Style blocks are merged for painting decorations when their decorations would be painted the
// same, which depends on the foreground only when the decorations have no color of their own
DEF_TEST(SkParagraph_DecorationsMergedOnlyWhenPaintedTheSame, reporter) {
    auto style = [](TextDecoration decoration, SkColor decorationColor, SkColor color) {
        TextStyle textStyle;
        textStyle.setColor(color);
        textStyle.setDecoration(decoration);
        textStyle.setDecorationColor(decorationColor);
        return textStyle;
    };
    auto match = [](const TextStyle& a, const TextStyle& b) {
        return a.matchOneAttribute(StyleType::kDecorations, b);
    };

    // Nothing to paint, so the foregrounds don't matter
    REPORTER_ASSERT(
            reporter,
            match(style(TextDecoration::kNoDecoration, SK_ColorTRANSPARENT, SK_ColorRED),
                  style(TextDecoration::kNoDecoration, SK_ColorTRANSPARENT, SK_ColorGREEN)));

    // Painted like the text, which differs
    REPORTER_ASSERT(reporter,
                    !match(style(TextDecoration::kUnderline, SK_ColorTRANSPARENT, SK_ColorRED),
                           style(TextDecoration::kUnderline, SK_ColorTRANSPARENT, SK_ColorGREEN)));

    // Painted like the text, which is the same
    REPORTER_ASSERT(reporter,
                    match(style(TextDecoration::kUnderline, SK_ColorTRANSPARENT, SK_ColorRED),
                          style(TextDecoration::kUnderline, SK_ColorTRANSPARENT, SK_ColorRED)));

    // Painted with their own color, so the foregrounds don't matter
    REPORTER_ASSERT(reporter,
                    match(style(TextDecoration::kUnderline, SK_ColorBLUE, SK_ColorRED),
                          style(TextDecoration::kUnderline, SK_ColorBLUE, SK_ColorGREEN)));

    // Different decorations
    REPORTER_ASSERT(reporter,
                    !match(style(TextDecoration::kUnderline, SK_ColorBLUE, SK_ColorRED),
                           style(TextDecoration::kLineThrough, SK_ColorBLUE, SK_ColorRED)));

    auto withForegroundPaint = [](TextStyle textStyle, SkColor color) {
        SkPaint foreground;
        foreground.setColor(color);
        textStyle.setForegroundPaint(foreground);
        return textStyle;
    };
    auto withForegroundPaintID = [](TextStyle textStyle, ParagraphPainter::PaintID paintID) {
        textStyle.setForegroundPaintID(paintID);
        return textStyle;
    };
    const TextStyle red = style(TextDecoration::kUnderline, SK_ColorTRANSPARENT, SK_ColorRED);
    const TextStyle green = style(TextDecoration::kUnderline, SK_ColorTRANSPARENT, SK_ColorGREEN);

    // Painted like the text, whose foreground paints differ
    REPORTER_ASSERT(
            reporter,
            !match(withForegroundPaint(red, SK_ColorRED), withForegroundPaint(red, SK_ColorGREEN)));

    // Painted like the text, whose foreground paints are the same, whatever the colors
    REPORTER_ASSERT(reporter,
                    match(withForegroundPaint(red, SK_ColorBLUE),
                          withForegroundPaint(green, SK_ColorBLUE)));

    // Painted with the foreground paint, and with the color
    REPORTER_ASSERT(reporter, !match(withForegroundPaint(red, SK_ColorRED), red));

    // Painted with the color whatever the paint IDs
    REPORTER_ASSERT(reporter, match(withForegroundPaintID(red, 0), withForegroundPaintID(red, 1)));
    REPORTER_ASSERT(reporter, match(withForegroundPaintID(red, 0), red));
    REPORTER_ASSERT(reporter,
                    !match(withForegroundPaintID(red, 0), withForegroundPaintID(green, 0)));
}

// Decorations must line up with the shader of the text whatever their type, style and mode, on
// every line, with a baseline shift, under a transformed canvas, and with a shader that has a local
// matrix of its own
DEF_TEST(SkParagraph_DecorationsLineUpWithTheForegroundShader, reporter) {
    sk_sp<ResourceFontCollection> fontCollection = sk_make_sp<ResourceFontCollection>();
    SKIP_IF_FONTS_NOT_FOUND(reporter, fontCollection)

    // Changes color quickly in both directions, so that any misalignment changes the color
    SkPaint foreground;
    {
        const SkColor4f colors[] = {SkColors::kRed, SkColors::kBlue};
        const SkPoint points[] = {{0, 0}, {40, 40}};
        SkMatrix localMatrix = SkMatrix::RotateDeg(30, {50, 20});
        localMatrix.postTranslate(7, 11);
        foreground.setShader(SkShaders::LinearGradient(
                points,
                SkGradient(SkGradient::Colors(colors, SkTileMode::kMirror), {}),
                &localMatrix));
    }

    for (TextDecoration type :
         {TextDecoration::kUnderline, TextDecoration::kOverline, TextDecoration::kLineThrough}) {
        for (TextDecorationStyle style : {TextDecorationStyle::kSolid,
                                          TextDecorationStyle::kDouble,
                                          TextDecorationStyle::kDotted,
                                          TextDecorationStyle::kDashed,
                                          TextDecorationStyle::kWavy}) {
            for (TextDecorationMode mode :
                 {TextDecorationMode::kGaps, TextDecorationMode::kThrough}) {
                for (bool transformCanvas : {false, true}) {
                    ParagraphStyle paragraphStyle;
                    ParagraphBuilderImpl builder(paragraphStyle, fontCollection, get_unicode());
                    // Wraps, so that later lines don't start at the start of their run
                    for (auto [spanText, baselineShift] :
                         {std::pair{"Hello World jumpy ", 0.0f},
                          std::pair{"Quick brown fox jumps over gypsy", 6.0f}}) {
                        TextStyle textStyle;
                        textStyle.setFontFamilies({SkString("Roboto")});
                        textStyle.setFontSize(30.0f);
                        textStyle.setForegroundPaint(foreground);
                        textStyle.setDecoration(type);
                        textStyle.setDecorationStyle(style);
                        textStyle.setDecorationMode(mode);
                        textStyle.setDecorationThicknessMultiplier(2.0f);
                        textStyle.setBaselineShift(baselineShift);
                        builder.pushStyle(textStyle);
                        builder.addText(spanText);
                        builder.pop();
                    }
                    auto paragraph = builder.Build();
                    paragraph->layout(260.0f);
                    REPORTER_ASSERT(reporter, paragraph->unresolvedGlyphs() == 0);
                    REPORTER_ASSERT(reporter, paragraph->lineNumber() > 1);

                    auto prepare = [&](SkCanvas& canvas) {
                        if (transformCanvas) {
                            canvas.translate(5, 3);
                            canvas.scale(1.25f, 1.25f);
                        }
                    };
                    SkBitmap bitmap;
                    bitmap.allocN32Pixels(420, 320);
                    bitmap.eraseColor(SK_ColorTRANSPARENT);
                    // What the shader paints at every pixel
                    SkBitmap expected;
                    expected.allocN32Pixels(420, 320);
                    {
                        SkCanvas canvas(bitmap);
                        prepare(canvas);
                        paragraph->paint(&canvas, 17, 23);
                        SkCanvas expectedCanvas(expected);
                        prepare(expectedCanvas);
                        expectedCanvas.drawPaint(foreground);
                    }

                    // Glyphs and decorations alike. Antialiased edges are skipped, because
                    // unpremultiplying them is imprecise
                    int painted = 0;
                    int mismatched = 0;
                    SkIPoint firstMismatch = {-1, -1};
                    for (int y = 0; y < bitmap.height(); ++y) {
                        for (int x = 0; x < bitmap.width(); ++x) {
                            SkColor color = bitmap.getColor(x, y);
                            if (SkColorGetA(color) < 0xA0) {
                                continue;
                            }
                            ++painted;
                            SkColor expectedColor = expected.getColor(x, y);
                            int difference = std::abs((int)SkColorGetR(color) -
                                                      (int)SkColorGetR(expectedColor)) +
                                             std::abs((int)SkColorGetB(color) -
                                                      (int)SkColorGetB(expectedColor));
                            if (difference > 12 && mismatched++ == 0) {
                                firstMismatch = {x, y};
                            }
                        }
                    }
                    REPORTER_ASSERT(reporter, painted > 0);
                    REPORTER_ASSERT(reporter,
                                    mismatched == 0,
                                    "type=%d style=%d mode=%d transformed=%d: %d of %d pixels "
                                    "mismatched, the first at (%d, %d)",
                                    (int)type,
                                    (int)style,
                                    (int)mode,
                                    transformCanvas,
                                    mismatched,
                                    painted,
                                    firstMismatch.fX,
                                    firstMismatch.fY);
                }
            }
        }
    }
}
