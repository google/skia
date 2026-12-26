// Copyright 2019 Google LLC
#ifndef LineBreaker_DEFINED
#define LineBreaker_DEFINED

#include <functional>  // std::function
#include <optional>
#include <queue>
#include "include/core/SkSpan.h"
#include "modules/skparagraph/include/TextStyle.h"
#include "modules/skparagraph/src/ParagraphImpl.h"
#include "modules/skparagraph/src/Run.h"

namespace skia {
namespace textlayout {

class ParagraphImpl;
class OneLineShaper : public SkShaper::RunHandler {
public:
    explicit OneLineShaper(ParagraphImpl* paragraph)
        : fParagraph(paragraph)
        , fHeight(0.0f)
        , fUseHalfLeading(false)
        , fBaselineShift(0.0f)
        , fAdvance(SkPoint::Make(0.0f, 0.0f))
        , fUnresolvedGlyphs(0) { }

    bool shape();

    size_t unresolvedGlyphs() { return fUnresolvedGlyphs; }

    /**
     * This method is based on definition of https://unicode.org/reports/tr51/#def_emoji_sequence
     * It determines if the string begins with an emoji sequence and,
     * if so, return the first codepoint, moving 'begin' pointer to the next once.
     * Otherwise it does not move the pointer and returns -1.
     */
    static SkUnichar getEmojiSequenceStart(SkUnicode* unicode, const char** begin, const char* end);

private:

    // RunBlock::fRunIndex of text that no font has shaped yet
    static constexpr int kNoRun = -1;

    struct RunBlock {
        // First unresolved block
        explicit RunBlock(TextRange text) : fText(text) { }

        RunBlock(int runIndex, TextRange text, GlyphRange glyphs)
            : fRunIndex(runIndex)
            , fText(text)
            , fGlyphs(glyphs) { }

        bool hasRun() const { return fRunIndex != kNoRun; }

        // The run in fShapedRuns that fGlyphs index into. An index rather than a shared_ptr: the
        // runs are owned by fShapedRuns, so a block costs no allocation and no refcount
        int fRunIndex = kNoRun;
        TextRange fText;
        GlyphRange fGlyphs;
    };

    using ShapeVisitor =
            std::function<SkScalar(TextRange textRange, SkSpan<Block>, SkScalar&, TextIndex, uint8_t)>;
    bool iterateThroughShapingRegions(const ShapeVisitor& shape);

    using ShapeSingleFontVisitor =
            std::function<void(Block, skia_private::TArray<SkShaper::Feature>)>;
    void iterateThroughFontStyles(
            TextRange textRange, SkSpan<Block> styleSpan, const ShapeSingleFontVisitor& visitor);

    enum Resolved {
        Nothing,
        Something,
        Everything
    };

    using TypefaceVisitor = std::function<Resolved(sk_sp<SkTypeface> typeface)>;
    void matchResolvedFonts(const TextStyle& textStyle, const TypefaceVisitor& visitor);
#ifdef SK_DEBUG
    void printState();
#endif
    void finish(const Block& block, SkScalar height, SkScalar& advanceX);

    void beginLine() override {}
    void runInfo(const RunInfo&) override {}
    void commitRunInfo() override {}
    void commitLine() override {}

    Buffer runBuffer(const RunInfo& info) override {
        fCurrentRun = &fShapedRuns.emplace_back(fParagraph,
                                                info,
                                                this->fontMetrics(info.fFont),
                                                fCurrentText.start,
                                                fHeight,
                                                fUseHalfLeading,
                                                fBaselineShift,
                                                0,  // finish() assigns the final index
                                                fAdvance.fX);
        return fCurrentRun->newRunBuffer(&fShapingBuffer, info.glyphCount);
    }
    // runBuffer() appends every run it starts, so the current run is always the last one
    int currentRunIndex() const { return SkToInt(fShapedRuns.size()) - 1; }

    void commitRunBuffer(const RunInfo&) override;

    // Fallback holes are shaped one by one, mostly with the same font as the hole before, and
    // getMetrics() goes through the strike cache each time
    const SkFontMetrics& fontMetrics(const SkFont& font) {
        if (!fLastFontMetrics || fLastFontMetrics->fFont != font) {
            SkFontMetrics metrics;
            font.getMetrics(&metrics);
            fLastFontMetrics = FontMetrics{font, metrics};
        }
        return fLastFontMetrics->fMetrics;
    }

    TextRange clusteredText(GlyphRange& glyphs);
    ClusterIndex clusterIndex(GlyphIndex glyph) {
        return fCurrentText.start + fCurrentRun->clusterIndex(glyph);
    }
    void addFullyResolved();
    void addUnresolvedWithRun(GlyphRange glyphRange);
    void sortOutGlyphs(std::function<void(GlyphRange)>&& sortOutUnresolvedBLock);
    ClusterRange normalizeTextRange(GlyphRange glyphRange);
    void fillGaps(size_t);

    ParagraphImpl* fParagraph;
    TextRange fCurrentText;
    SkScalar fHeight;
    bool fUseHalfLeading;
    SkScalar fBaselineShift;
    SkVector fAdvance;
    size_t fUnresolvedGlyphs;

    // Runs shaped for the current style block, referenced by index from the blocks; emptied in
    // finish(). A deque so that growing it never moves a run
    std::deque<Run> fShapedRuns;
    // The run the shaper is filling: the back of fShapedRuns, null once it is dropped or
    // finish() empties fShapedRuns
    Run* fCurrentRun = nullptr;
    Run::ShapingBuffer fShapingBuffer;
    std::deque<RunBlock> fUnresolvedBlocks;
    std::vector<RunBlock> fResolvedBlocks;

    struct FontMetrics {
        SkFont fFont;
        SkFontMetrics fMetrics;
    };
    // The font of the last fontMetrics() call and its metrics; kept across style blocks, since
    // neighboring blocks often share the font
    std::optional<FontMetrics> fLastFontMetrics;
};

}  // namespace textlayout
}  // namespace skia
#endif
