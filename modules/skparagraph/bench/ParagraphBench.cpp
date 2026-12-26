// Copyright 2019 Google LLC
// Use of this source code is governed by a BSD-style license that can be found in the LICENSE file.

#include "bench/Benchmark.h"

#if !defined(SK_BUILD_FOR_ANDROID_FRAMEWORK) && !defined(SK_BUILD_FOR_GOOGLE3)

#include "include/core/SkColor.h"
#include "include/core/SkData.h"
#include "include/core/SkFontStyle.h"
#include "include/core/SkScalar.h"
#include "include/core/SkString.h"
#include "include/core/SkTypeface.h"
#include "include/core/SkTypes.h"
#include "include/utils/SkNoDrawCanvas.h"
#include "modules/skparagraph/include/Paragraph.h"
#include "modules/skparagraph/include/ParagraphBuilder.h"
#include "modules/skparagraph/include/ParagraphCache.h"
#include "modules/skparagraph/include/ParagraphStyle.h"
#include "modules/skparagraph/include/TextStyle.h"
#include "modules/skparagraph/utils/TestFontCollection.h"
#include "modules/skunicode/include/SkUnicode_icu.h"
#include "tools/Resources.h"

#include <cstddef>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace skia::textlayout;

namespace {

constexpr SkScalar kDefaultWidth = 300;
constexpr size_t kUnlimitedLines = std::numeric_limits<size_t>::max();

bool is_ascii_alpha(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }

// Inserts UTF-8 U+00AD (\xC2\xAD) at the midpoint of ASCII words of 6 or more letters so
// TextWrapper breaks inside long words and TextLine::justify exercises Cluster::isSoftHyphen
// without enabling fRenderSoftHyphens (which would add HarfBuzz shaping to warm relayout)
std::string insert_soft_hyphens(std::string_view src) {
    std::string out;
    out.reserve(src.size() + src.size() / 6);
    size_t i = 0;
    while (i < src.size()) {
        if (!is_ascii_alpha(src[i])) {
            out.push_back(src[i]);
            ++i;
            continue;
        }
        size_t start = i;
        while (i < src.size() && is_ascii_alpha(src[i])) {
            ++i;
        }
        size_t len = i - start;
        if (len >= 6) {
            size_t mid = len / 2;
            out.append(src, start, mid);
            out.append("\xC2\xAD", 2);
            out.append(src, start + mid, len - mid);
        } else {
            out.append(src, start, len);
        }
    }
    return out;
}

enum class SoftHyphens { kNo, kInsert };

// Loads resources/text/english.txt by explicit byte length without strlen, optionally inserts
// U+00AD soft hyphens, and repeats the unit until both copies and minBytes are satisfied; returns
// nullopt when the resource file is absent
std::optional<std::string> load_english_text(size_t minBytes, int copies, SoftHyphens hyphens) {
    sk_sp<SkData> data = GetResourceAsData("text/english.txt");
    if (!data) {
        return std::nullopt;
    }
    SkASSERT_RELEASE(data->size() > 0);
    std::string unit(static_cast<const char*>(data->data()), data->size());
    while (!unit.empty() && (unit.back() == '\n' || unit.back() == ' ')) {
        unit.pop_back();
    }
    SkASSERT_RELEASE(!unit.empty());
    if (hyphens == SoftHyphens::kInsert) {
        unit = insert_soft_hyphens(unit);
    }
    std::string text = unit;
    for (int i = 1; i < copies || text.size() < minBytes; ++i) {
        text.push_back(' ');
        text.append(unit);
    }
    return text;
}

// Builds a Roboto TextStyle backed by resources/fonts/Roboto-Regular.ttf with opaque ink
TextStyle make_text_style(SkScalar fontSize = 16) {
    TextStyle style;
    style.setFontFamilies({SkString("Roboto")});
    style.setFontSize(fontSize);
    style.setColor(SK_ColorBLACK);
    return style;
}

// Builds a ParagraphStyle with hinting off so layout metrics do not depend on hinting settings
ParagraphStyle make_paragraph_style(const TextStyle& textStyle) {
    ParagraphStyle style;
    style.turnHintingOff();
    style.setTextStyle(textStyle);
    return style;
}

// Builds a single-style paragraph from UTF-8 text passed by explicit byte length
std::unique_ptr<Paragraph> build_single_style_paragraph(std::string_view text,
                                                        const ParagraphStyle& paraStyle,
                                                        const TextStyle& textStyle,
                                                        const sk_sp<FontCollection>& fonts,
                                                        const sk_sp<SkUnicode>& unicode) {
    auto builder = ParagraphBuilder::make(paraStyle, fonts, unicode);
    builder->pushStyle(textStyle);
    builder->addText(text.data(), text.size());
    builder->pop();
    return builder->Build();
}

// Shared hermetic environment for SkParagraph CPU benchmarks using repository fonts and ICU
struct ParagraphBenchBase : public Benchmark {
    // Skips rendering configs and runs where icudtl.dat or font resources were unavailable in setup
    bool isSuitableFor(Backend backend) override {
        return backend == Backend::kNonRendering && fParagraph != nullptr;
    }

    // Initializes ICU and Roboto-Regular.ttf from resources/fonts with explicit ParagraphCache
    // state; returns false when icudtl.dat or font resources are absent because nanobench runs
    // delayedSetup before isSuitableFor
    bool initEnv(bool enableCache) {
        fUnicode = SkUnicodes::ICU::Make();
        if (!fUnicode) {
            return false;
        }
        fFonts = sk_make_sp<TestFontCollection>(
                GetResourcePath("fonts").c_str(), /*testOnly=*/false, /*loadFonts=*/false);
        if (!fFonts->addFontFromFile("Roboto-Regular.ttf")) {
            return false;
        }
        std::vector<sk_sp<SkTypeface>> faces =
                fFonts->findTypefaces({SkString("Roboto")}, SkFontStyle());
        SkASSERT_RELEASE(!faces.empty());
        // findTypefaces falls back to the first registered face instead of returning nothing
        SkString family;
        faces.front()->getFamilyName(&family);
        SkASSERT_RELEASE(family.equals("Roboto"));
        fFonts->getParagraphCache()->turnOn(enableCache);
        return true;
    }

    sk_sp<TestFontCollection> fFonts;
    sk_sp<SkUnicode> fUnicode;
    std::unique_ptr<Paragraph> fParagraph;
};

// Base class for warm relayout benchmarks that measure markDirty + layout(fWidth) on a cached
// shaped paragraph
struct WarmRelayoutBase : public ParagraphBenchBase {
    explicit WarmRelayoutBase(SkScalar width = kDefaultWidth) : fWidth(width) {}

    // Measures warm relayout from the cached shaped paragraph without reshaping
    void onDraw(int loops, SkCanvas*) final {
        while (loops-- > 0) {
            fParagraph->markDirty();
            fParagraph->layout(fWidth);
        }
    }

    SkScalar fWidth;
};

struct WarmRelayoutSpec {
    const char* name;
    SkScalar width = kDefaultWidth;
    size_t minLines = 1;
    size_t maxLines = kUnlimitedLines;
    TextAlign align = TextAlign::kLeft;
    size_t styleMaxLines = kUnlimitedLines;
    SoftHyphens softHyphens = SoftHyphens::kNo;
    size_t minBytes = 0;
    int copies = 1;
    const char* literal = nullptr;
};

// Configurable single-style warm relayout benchmark across prose sizes, widths, justify, and
// ellipsis modes
struct WarmRelayoutBench final : public WarmRelayoutBase {
    explicit WarmRelayoutBench(WarmRelayoutSpec spec) : WarmRelayoutBase(spec.width), fSpec(spec) {}

    const char* onGetName() override { return fSpec.name; }

    // Builds and lays out the paragraph once to populate ParagraphCache and assert workload bounds
    void onDelayedSetup() override {
        if (!this->initEnv(/*enableCache=*/true)) {
            return;
        }
        std::optional<std::string> text =
                fSpec.literal ? std::optional<std::string>(fSpec.literal)
                              : load_english_text(fSpec.minBytes, fSpec.copies, fSpec.softHyphens);
        if (!text) {
            return;
        }
        TextStyle textStyle = make_text_style();
        ParagraphStyle paraStyle = make_paragraph_style(textStyle);
        paraStyle.setTextAlign(fSpec.align);
        if (fSpec.styleMaxLines != kUnlimitedLines) {
            paraStyle.setMaxLines(fSpec.styleMaxLines);
            paraStyle.setEllipsis(std::u16string(u"\u2026"));
        }
        fParagraph = build_single_style_paragraph(*text, paraStyle, textStyle, fFonts, fUnicode);
        fParagraph->layout(fWidth);
        SkASSERT_RELEASE(fParagraph->lineNumber() >= fSpec.minLines);
        SkASSERT_RELEASE(fParagraph->lineNumber() <= fSpec.maxLines);
        SkASSERT_RELEASE(fParagraph->unresolvedGlyphs() == 0);
        if (fSpec.styleMaxLines != kUnlimitedLines) {
            SkASSERT_RELEASE(fParagraph->didExceedMaxLines());
        }
    }

    WarmRelayoutSpec fSpec;
};

// Measures width-sweep relayout across 91 widths without markDirty so shaped runs stay resident on
// ParagraphImpl (Flutter txt_benchmarks RelayoutManyWidths_Latin)
struct ParagraphLongResizeBench final : public ParagraphBenchBase {
    const char* onGetName() override { return "paragraph_long_resize"; }

    // Builds and lays out >=2 KB of English prose once so subsequent layouts only re-wrap lines
    void onDelayedSetup() override {
        if (!this->initEnv(/*enableCache=*/true)) {
            return;
        }
        std::optional<std::string> text =
                load_english_text(/*minBytes=*/2000, /*copies=*/1, SoftHyphens::kNo);
        if (!text) {
            return;
        }
        TextStyle textStyle = make_text_style();
        fParagraph = build_single_style_paragraph(
                *text, make_paragraph_style(textStyle), textStyle, fFonts, fUnicode);
        fParagraph->layout(kDefaultWidth);
        SkASSERT_RELEASE(fParagraph->lineNumber() >= 30);
        SkASSERT_RELEASE(fParagraph->unresolvedGlyphs() == 0);
    }

    // Sweeps widths 100..1000 step 10 without markDirty; fOldWidth=1000 at loop end forces
    // re-breaking at w=100 on the next iteration
    void onDraw(int loops, SkCanvas*) override {
        while (loops-- > 0) {
            for (int w = 100; w <= 1000; w += 10) {
                fParagraph->layout(SkIntToScalar(w));
            }
        }
    }
};

// Measures warm relayout across 1000 distinct style blocks to exercise ParagraphImpl::findAllBlocks
// per line (Flutter txt_benchmarks ManyStylesLayout)
struct ParagraphManyStylesRelayoutBench final : public WarmRelayoutBase {
    const char* onGetName() override { return "paragraph_many_styles_relayout"; }

    // Alternates two colors across 1000 balanced pushStyle/pop blocks so adjacent blocks stay
    // distinct (a.fStyle != b.fStyle) while equalsByFonts stays true (1 shaped run)
    void onDelayedSetup() override {
        if (!this->initEnv(/*enableCache=*/true)) {
            return;
        }
        constexpr char kChunk[] = "vry shrt ";
        TextStyle styleA = make_text_style();
        TextStyle styleB = styleA;
        styleB.setColor(SK_ColorDKGRAY);
        auto builder = ParagraphBuilder::make(make_paragraph_style(styleA), fFonts, fUnicode);
        for (int i = 0; i < 1000; ++i) {
            builder->pushStyle(i % 2 == 0 ? styleA : styleB);
            builder->addText(kChunk, sizeof(kChunk) - 1);
            builder->pop();
        }
        fParagraph = builder->Build();
        fParagraph->layout(fWidth);
        SkASSERT_RELEASE(fParagraph->lineNumber() >= 100);
        SkASSERT_RELEASE(fParagraph->unresolvedGlyphs() == 0);
    }
};

// Pins ParagraphCache hit restore cost when non-space codepoints are unresolved
struct ParagraphCacheHitUnresolvedBench final : public WarmRelayoutBase {
    const char* onGetName() override { return "paragraph_cache_hit_unresolved"; }

    // Populates ParagraphCache once with 205 Roboto spaces and 819 unresolved PUA code units
    void onDelayedSetup() override {
        if (!this->initEnv(/*enableCache=*/true)) {
            return;
        }
        std::u16string text;
        text.reserve(1024);
        for (char16_t i = 0; i < 1024; ++i) {
            text.push_back(i % 5 == 0 ? u' ' : static_cast<char16_t>(0xE000 + i));
        }
        TextStyle textStyle = make_text_style();
        auto builder = ParagraphBuilder::make(make_paragraph_style(textStyle), fFonts, fUnicode);
        builder->pushStyle(textStyle);
        builder->addText(text);
        builder->pop();
        fParagraph = builder->Build();
        fParagraph->layout(fWidth);
        SkASSERT_RELEASE(fParagraph->lineNumber() > 1);
        SkASSERT_RELEASE(fParagraph->unresolvedGlyphs() == 819);
    }
};

// Base class for cold benchmarks that measure ParagraphBuilder + first layout with ParagraphCache
// disabled while keeping typeface tables warm
struct ColdLayoutBase : public ParagraphBenchBase {
    virtual void buildAndLayout() = 0;

    // Measures uncached build, SkUnicode analysis, HarfBuzz shaping, and line breaking
    void onDraw(int loops, SkCanvas*) final {
        while (loops-- > 0) {
            this->buildAndLayout();
        }
    }
};

// Measures uncached build, SkUnicode code-unit analysis, HarfBuzz shaping, and line breaking on
// ~1.4 KB of English prose
struct ParagraphLongColdBench final : public ColdLayoutBase {
    const char* onGetName() override { return "paragraph_long_cold"; }

    // Prebuilds input text and styles, disables ParagraphCache, and warms typeface glyph tables
    void onDelayedSetup() override {
        if (!this->initEnv(/*enableCache=*/false)) {
            return;
        }
        std::optional<std::string> text =
                load_english_text(/*minBytes=*/0, /*copies=*/2, SoftHyphens::kNo);
        if (!text) {
            return;
        }
        fText = std::move(*text);
        fTextStyle = make_text_style();
        fParaStyle = make_paragraph_style(fTextStyle);
        this->buildAndLayout();
        SkASSERT_RELEASE(fParagraph->lineNumber() >= 20);
        SkASSERT_RELEASE(fParagraph->unresolvedGlyphs() == 0);
    }

    // Builds and lays out a fresh paragraph from prebuilt UTF-8 text and styles
    void buildAndLayout() override {
        fParagraph = build_single_style_paragraph(fText, fParaStyle, fTextStyle, fFonts, fUnicode);
        fParagraph->layout(kDefaultWidth);
    }

    std::string fText;
    TextStyle fTextStyle;
    ParagraphStyle fParaStyle;
};

// Measures cold OneLineShaper run splitting across 40 alternating 16pt/12pt style runs at
// width 650
struct ParagraphStyleRunsColdBench final : public ColdLayoutBase {
    static constexpr SkScalar kWidth = 650;
    static constexpr int kChunks = 40;

    const char* onGetName() override { return "paragraph_style_runs_cold"; }

    // Prebuilds alternating 16pt and 12pt Roboto styles so OneLineShaper cannot coalesce adjacent
    // runs when only Roboto-Regular.ttf is registered
    void onDelayedSetup() override {
        if (!this->initEnv(/*enableCache=*/false)) {
            return;
        }
        fStyleLarge = make_text_style(16);
        fStyleSmall = make_text_style(12);
        fParaStyle = make_paragraph_style(fStyleLarge);
        this->buildAndLayout();
        SkASSERT_RELEASE(fParagraph->lineNumber() >= 5);
        SkASSERT_RELEASE(fParagraph->unresolvedGlyphs() == 0);
    }

    // Pushes kChunks alternating-size runs and performs uncached shaping and layout
    void buildAndLayout() override {
        constexpr char kChunk[] = "## heading **bold** text ";
        auto builder = ParagraphBuilder::make(fParaStyle, fFonts, fUnicode);
        for (int i = 0; i < kChunks; ++i) {
            builder->pushStyle(i % 2 == 0 ? fStyleLarge : fStyleSmall);
            builder->addText(kChunk, sizeof(kChunk) - 1);
            builder->pop();
        }
        fParagraph = builder->Build();
        fParagraph->layout(kWidth);
    }

    TextStyle fStyleLarge;
    TextStyle fStyleSmall;
    ParagraphStyle fParaStyle;
};

// Measures cold shaping region segmentation across 200 inline placeholders
struct ParagraphPlaceholdersColdBench final : public ColdLayoutBase {
    static constexpr int kPlaceholders = 200;

    const char* onGetName() override { return "paragraph_placeholders_cold"; }

    // Prebuilds text and placeholder styles, disables ParagraphCache, and verifies all 200 boxes
    void onDelayedSetup() override {
        if (!this->initEnv(/*enableCache=*/false)) {
            return;
        }
        fTextStyle = make_text_style();
        fParaStyle = make_paragraph_style(fTextStyle);
        fPlaceholder = PlaceholderStyle(
                20, 14, PlaceholderAlignment::kBaseline, TextBaseline::kAlphabetic, 0);
        this->buildAndLayout();
        SkASSERT_RELEASE(fParagraph->lineNumber() >= 20);
        SkASSERT_RELEASE(fParagraph->getRectsForPlaceholders().size() == kPlaceholders);
        SkASSERT_RELEASE(fParagraph->unresolvedGlyphs() == 0);
    }

    // Builds 200 text+placeholder pairs and performs uncached shaping and line wrapping
    void buildAndLayout() override {
        constexpr char kChunk[] = "word and ";
        auto builder = ParagraphBuilder::make(fParaStyle, fFonts, fUnicode);
        builder->pushStyle(fTextStyle);
        for (int i = 0; i < kPlaceholders; ++i) {
            builder->addText(kChunk, sizeof(kChunk) - 1);
            builder->addPlaceholder(fPlaceholder);
        }
        builder->pop();
        fParagraph = builder->Build();
        fParagraph->layout(kDefaultWidth);
    }

    TextStyle fTextStyle;
    ParagraphStyle fParaStyle;
    PlaceholderStyle fPlaceholder;
};

enum class FallbackTiming { kCold, kWarmRelayout };

// Lays out "a\u2030" repeated fPairs times on one unbounded line with families {Roboto, Ahem}:
// Roboto lacks U+2030 and TestFontCollection disables SkFontMgr fallback, so the family list
// alternates fonts on every code point (Brooooooklyn/canvas "a\u20AB" measureText stress test)
struct ParagraphFallbackRunsBench final : public ParagraphBenchBase {
    ParagraphFallbackRunsBench(const char* name, size_t pairs, FallbackTiming timing)
            : fName(name), fPairs(pairs), fTiming(timing) {}

    const char* onGetName() override { return fName; }

    // U+2030 is Common script with line break class PO, so neither script itemization nor line
    // breaking splits runs; only font resolution does
    void onDelayedSetup() override {
        if (!this->initEnv(/*enableCache=*/fTiming == FallbackTiming::kWarmRelayout) ||
            !fFonts->addFontFromFile("ahem.ttf")) {
            return;
        }
        fText.reserve(fPairs * 4);
        for (size_t i = 0; i < fPairs; ++i) {
            fText.append("a\xE2\x80\xB0");
        }
        fTextStyle = make_text_style(10);
        fTextStyle.setFontFamilies({SkString("Roboto"), SkString("Ahem")});
        fParaStyle = make_paragraph_style(fTextStyle);
        this->buildAndLayout();
        size_t runs = fParagraph->getFonts().size();
        SkASSERTF_RELEASE(runs == 2 * fPairs, "runs %zu, expected %zu", runs, 2 * fPairs);
        SkASSERT_RELEASE(fParagraph->lineNumber() == 1);
        SkASSERT_RELEASE(fParagraph->unresolvedGlyphs() == 0);
    }

    // Cold: ParagraphBuilder, SkUnicode analysis, per-run HarfBuzz shaping, and layout; warm:
    // markDirty + layout from ParagraphCache
    void onDraw(int loops, SkCanvas*) override {
        while (loops-- > 0) {
            if (fTiming == FallbackTiming::kCold) {
                this->buildAndLayout();
            } else {
                fParagraph->markDirty();
                fParagraph->layout(SK_ScalarInfinity);
            }
        }
    }

    void buildAndLayout() {
        fParagraph = build_single_style_paragraph(fText, fParaStyle, fTextStyle, fFonts, fUnicode);
        fParagraph->layout(SK_ScalarInfinity);
    }

    const char* fName;
    size_t fPairs;
    FallbackTiming fTiming;
    std::string fText;
    TextStyle fTextStyle;
    ParagraphStyle fParaStyle;
};

// Cold layout of English prose at width 300 with a CJK ideograph or an emoji after every fourth
// word: a realistic mixed-script paragraph with about 1400 short font runs. Roboto lacks both
// code points and TestFontCollection disables SkFontMgr fallback, so the family list resolves them
struct ParagraphFallbackMixedColdBench final : public ColdLayoutBase {
    static constexpr int kCopies = 20;
    static constexpr int kWordsPerInsert = 4;

    const char* onGetName() override { return "paragraph_fallback_mixed_cold"; }

    // U+662F is the only code point of the CJK subset font and U+1F600 is in colr.ttf
    void onDelayedSetup() override {
        if (!this->initEnv(/*enableCache=*/false) ||
            !fFonts->addFontFromFile("NotoSansCJK-VF-subset.otf.ttc") ||
            !fFonts->addFontFromFile("colr.ttf")) {
            return;
        }
        std::optional<std::string> prose =
                load_english_text(/*minBytes=*/0, kCopies, SoftHyphens::kNo);
        if (!prose) {
            return;
        }
        size_t inserts = this->buildText(*prose);
        fTextStyle = make_text_style();
        fTextStyle.setFontFamilies(
                {SkString("Roboto"), SkString("Noto Sans CJK JP"), SkString("Emoji COLR")});
        fParaStyle = make_paragraph_style(fTextStyle);
        this->buildAndLayout();
        size_t runs = fParagraph->getFonts().size();
        SkASSERTF_RELEASE(runs > 2 * inserts, "runs %zu, inserts %zu", runs, inserts);
        SkASSERT_RELEASE(fParagraph->unresolvedGlyphs() == 0);
        SkASSERT_RELEASE(fParagraph->lineNumber() >= 200);
    }

    // Appends U+662F or U+1F600 (alternating) plus a space after every kWordsPerInsert-th space of
    // prose; returns the number of inserts
    size_t buildText(std::string_view prose) {
        constexpr std::string_view kInserts[] = {"\xE6\x98\xAF", "\xF0\x9F\x98\x80"};
        fText.reserve(prose.size() + prose.size() / 4);
        size_t inserts = 0;
        int words = 0;
        for (char c : prose) {
            fText.push_back(c);
            if (c == ' ' && ++words % kWordsPerInsert == 0) {
                fText.append(kInserts[inserts++ % std::size(kInserts)]);
                fText.push_back(' ');
            }
        }
        return inserts;
    }

    void buildAndLayout() override {
        fParagraph = build_single_style_paragraph(fText, fParaStyle, fTextStyle, fFonts, fUnicode);
        fParagraph->layout(kDefaultWidth);
    }

    std::string fText;
    TextStyle fTextStyle;
    ParagraphStyle fParaStyle;
};

// Base class for paint-only benchmarks drawing a pre-laid-out paragraph into a zero-growth
// SkNoDrawCanvas after warming TextLine's SkTextBlob cache once
struct PaintBenchBase : public ParagraphBenchBase {
    static constexpr int kCanvasWidth = 2000;
    static constexpr int kCanvasHeight = 3000;

    // Lays out the paragraph, verifies line and glyph counts, and warms TextLine::fTextBlobCache
    // once; SkNoDrawCanvas discards every draw, so only paragraph-side paint work is timed
    void finishPaintSetup(size_t minLines) {
        fParagraph->layout(kDefaultWidth);
        SkASSERT_RELEASE(fParagraph->lineNumber() >= minLines);
        SkASSERT_RELEASE(fParagraph->unresolvedGlyphs() == 0);
        fParagraph->paint(&fCanvas, 0, 0);
    }

    // Measures Paragraph::paint into SkNoDrawCanvas without rasterization or SkPicture growth
    void onDraw(int loops, SkCanvas*) final {
        while (loops-- > 0) {
            fParagraph->paint(&fCanvas, 0, 0);
        }
    }

    SkNoDrawCanvas fCanvas{kCanvasWidth, kCanvasHeight};
};

// Measures steady-state Paragraph::paint of ~1.4 KB of multi-line prose into SkNoDrawCanvas
struct ParagraphLongPaintBench final : public PaintBenchBase {
    const char* onGetName() override { return "paragraph_long_paint"; }

    // Lays out English prose once and populates cached SkTextBlobs ahead of timed paint loops
    void onDelayedSetup() override {
        if (!this->initEnv(/*enableCache=*/true)) {
            return;
        }
        std::optional<std::string> text =
                load_english_text(/*minBytes=*/0, /*copies=*/2, SoftHyphens::kNo);
        if (!text) {
            return;
        }
        TextStyle textStyle = make_text_style();
        fParagraph = build_single_style_paragraph(
                *text, make_paragraph_style(textStyle), textStyle, fFonts, fUnicode);
        this->finishPaintSetup(/*minLines=*/20);
    }
};

// Measures Decorations::paint across underline/overline/line-through in solid, dotted, and wavy
// styles into SkNoDrawCanvas
struct ParagraphDecorationsPaintBench final : public PaintBenchBase {
    const char* onGetName() override { return "paragraph_decorations_paint"; }

    // Builds three runs that each carry underline, overline, and line-through
    void onDelayedSetup() override {
        if (!this->initEnv(/*enableCache=*/true)) {
            return;
        }
        constexpr char kSentence[] =
                "Hello world! This is a simple sentence to test drawing. Hello world! "
                "This is a simple sentence to test drawing.";
        TextStyle baseStyle = make_text_style();
        baseStyle.setDecoration(static_cast<TextDecoration>(TextDecoration::kUnderline |
                                                            TextDecoration::kOverline |
                                                            TextDecoration::kLineThrough));
        baseStyle.setDecorationColor(SK_ColorBLACK);

        auto builder = ParagraphBuilder::make(make_paragraph_style(baseStyle), fFonts, fUnicode);
        for (TextDecorationStyle decorStyle : {TextDecorationStyle::kSolid,
                                               TextDecorationStyle::kDotted,
                                               TextDecorationStyle::kWavy}) {
            TextStyle style = baseStyle;
            style.setDecorationStyle(decorStyle);
            builder->pushStyle(style);
            builder->addText(kSentence, sizeof(kSentence) - 1);
            builder->pop();
        }
        fParagraph = builder->Build();
        this->finishPaintSetup(/*minLines=*/8);
    }
};

}  // namespace

// Pins single-line warm relayout overhead (Flutter txt_benchmarks ShortLayout)
DEF_BENCH(return new WarmRelayoutBench({
        .name = "paragraph_short_relayout",
        .maxLines = 1,
        .literal = "Hello World",
});)

// Pins multi-line TextWrapper::lookAhead relayout at width 300 (Flutter txt_benchmarks
// LongLayout)
DEF_BENCH(return new WarmRelayoutBench({
        .name = "paragraph_long_relayout",
        .minLines = 20,
        .copies = 2,
});)

// Wider-line variant of paragraph_long_relayout with longer cluster scans per line
DEF_BENCH(return new WarmRelayoutBench({
        .name = "paragraph_long_relayout_w1000",
        .width = 1000,
        .minLines = 5,
        .copies = 2,
});)

DEF_BENCH(return new ParagraphLongResizeBench;)

// Justified relayout with intra-word U+00AD soft hyphens (Flutter txt_benchmarks JustifyLayout)
DEF_BENCH(return new WarmRelayoutBench({
        .name = "paragraph_justify_relayout",
        .minLines = 20,
        .align = TextAlign::kJustify,
        .softHyphens = SoftHyphens::kInsert,
        .copies = 2,
});)

// Three-line ellipsis truncation and reshaping relayout (Flutter txt_benchmarks
// EllipsisMaxLines3_Relayout)
DEF_BENCH(return new WarmRelayoutBench({
        .name = "paragraph_ellipsis_relayout",
        .minLines = 3,
        .maxLines = 3,
        .styleMaxLines = 3,
        .minBytes = 4000,
});)

DEF_BENCH(return new ParagraphManyStylesRelayoutBench;)

// 16 KB prose relayout scaling check (Flutter txt_benchmarks TextBigO/16384)
DEF_BENCH(return new WarmRelayoutBench({
        .name = "paragraph_large_relayout",
        .minLines = 200,
        .minBytes = 16384,
});)

DEF_BENCH(return new ParagraphCacheHitUnresolvedBench;)
DEF_BENCH(return new ParagraphLongColdBench;)
DEF_BENCH(return new ParagraphStyleRunsColdBench;)
DEF_BENCH(return new ParagraphPlaceholdersColdBench;)
DEF_BENCH(return new ParagraphFallbackRunsBench("paragraph_fallback_runs_cold_2k",
                                                1000,
                                                FallbackTiming::kCold);)
// Same 128000 code points as the Brooooooklyn/canvas stress test
DEF_BENCH(return new ParagraphFallbackRunsBench("paragraph_fallback_runs_cold_128k",
                                                64000,
                                                FallbackTiming::kCold);)
DEF_BENCH(return new ParagraphFallbackRunsBench("paragraph_fallback_runs_relayout_128k",
                                                64000,
                                                FallbackTiming::kWarmRelayout);)
DEF_BENCH(return new ParagraphFallbackMixedColdBench;)
DEF_BENCH(return new ParagraphLongPaintBench;)
DEF_BENCH(return new ParagraphDecorationsPaintBench;)

#endif  // !defined(SK_BUILD_FOR_ANDROID_FRAMEWORK) && !defined(SK_BUILD_FOR_GOOGLE3)
