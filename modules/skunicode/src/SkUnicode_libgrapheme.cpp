/*
* Copyright 2022 Google LLC
*
* Use of this source code is governed by a BSD-style license that can be
* found in the LICENSE file.
*/

#include "include/core/SkSpan.h"
#include "include/core/SkString.h"
#include "include/core/SkTypes.h"
#include "include/private/SkAssert.h"
#include "include/private/SkTArray.h"
#include "modules/skunicode/include/SkUnicode.h"
#include "modules/skunicode/include/SkUnicode_libgrapheme.h"
#include "modules/skunicode/src/SkBidiFactory_icu_subset.h"
#include "modules/skunicode/src/SkUnicode_hardcoded.h"
#include "modules/skunicode/src/SkUnicode_icu_bidi.h"
#include "src/core/SkBitmaskEnum.h"
#include "src/core/SkUTF.h"

extern "C" {
#include <grapheme.h>
}

#include <memory>
#include <vector>
#include <unordered_map>

using namespace skia_private;

namespace {
// libgrapheme returns 0 when the text from pos is a truncated sequence; that tail is one segment,
// so every loop that uses it makes progress and ends at textEnd
size_t next_break(size_t (*nextBreak)(const char*, size_t),
                  const char utf8[],
                  size_t pos,
                  size_t textEnd) {
    const size_t step = nextBreak(utf8 + pos, textEnd - pos);
    return step ? pos + step : textEnd;
}
}  // namespace

class SkUnicode_libgrapheme : public SkUnicodeHardCodedCharProperties {
public:
    SkUnicode_libgrapheme() { }

    ~SkUnicode_libgrapheme() override = default;

    // libgrapheme has no Script or General_Category API, and these builds omit the UCD tables
    SupportedProperties supportedProperties() const override { return SupportedProperties::kNone; }
    SkFourByteTag getScript(SkUnichar) override { return SkSetFourByteTag('Z', 'z', 'z', 'z'); }
    bool isNonSpacingMark(SkUnichar) override { return false; }

    // For SkShaper
    std::unique_ptr<SkBidiIterator> makeBidiIterator(const uint16_t text[], int count,
                                                     SkBidiIterator::Direction dir) override;
    std::unique_ptr<SkBidiIterator> makeBidiIterator(const char text[],
                                                     int count,
                                                     SkBidiIterator::Direction dir) override;
    std::unique_ptr<SkBreakIterator> makeBreakIterator(const char locale[],
                                                       BreakType breakType) override;
    std::unique_ptr<SkBreakIterator> makeBreakIterator(BreakType breakType) override;
    bool getBidiRegions(const char utf8[],
                        int utf8Units,
                        TextDirection dir,
                        std::vector<BidiRegion>* results) override {
        return fBidiFact->ExtractBidi(utf8, utf8Units, dir, results);
    }

    bool getSentences(const char utf8[],
                      int utf8Units,
                      const char* locale,
                      std::vector<SkUnicode::Position>* results) override {
        SkDEBUGF("Method 'getSentences' is not implemented\n");
        return false;
    }

    bool computeCodeUnitFlags(char utf8[],
                              int utf8Units,
                              bool replaceTabs,
                              skia_private::TArray<SkUnicode::CodeUnitFlags, true>* results) override {
        results->clear();
        results->push_back_n(utf8Units + 1, CodeUnitFlags::kNoCodeUnitFlag);

        size_t lineBreak = 0;
        (*results)[lineBreak] |= CodeUnitFlags::kSoftLineBreakBefore;
        while (lineBreak < SkToSizeT(utf8Units)) {
            const size_t segmentStart = lineBreak;
            lineBreak = next_break(
                    grapheme_next_line_break_utf8, utf8, lineBreak, SkToSizeT(utf8Units));
            // The break is hard if the segment ends with a hard break code point. Step back over
            // UTF-8 continuation bytes: BK U+2028/U+2029 take 3 code units
            size_t lastStart = lineBreak - 1;
            while (lastStart > segmentStart && (utf8[lastStart] & 0xC0) == 0x80) {
                --lastStart;
            }
            const char* last = utf8 + lastStart;
            const SkUnichar codePoint = SkUTF::NextUTF8WithReplacement(&last, utf8 + lineBreak);
            (*results)[lineBreak] |= this->isHardBreak(codePoint)
                                    ? CodeUnitFlags::kHardLineBreakBefore
                                    : CodeUnitFlags::kSoftLineBreakBefore;
        }
        (*results)[utf8Units] |= CodeUnitFlags::kSoftLineBreakBefore;

        size_t graphemeBreak = 0;
        (*results)[graphemeBreak] |= CodeUnitFlags::kGraphemeStart;
        while (graphemeBreak < SkToSizeT(utf8Units)) {
            graphemeBreak = next_break(
                    grapheme_next_character_break_utf8, utf8, graphemeBreak, SkToSizeT(utf8Units));
            (*results)[graphemeBreak] |= CodeUnitFlags::kGraphemeStart;
        }

        const char* current = utf8;
        const char* end = utf8 + utf8Units;
        while (current < end) {
            auto before = current - utf8;
            SkUnichar unichar = SkUTF::NextUTF8WithReplacement(&current, end);
            auto after = current - utf8;
            if (replaceTabs && this->isTabulation(unichar)) {
                results->at(before) |= SkUnicode::kTabulation;
                if (replaceTabs) {
                    unichar = ' ';
                    utf8[before] = ' ';
                }
            }
            for (auto i = before; i < after; ++i) {
                if (this->isSpace(unichar)) {
                    results->at(i) |= SkUnicode::kPartOfIntraWordBreak;
                }
                if (this->isWhitespace(unichar)) {
                    results->at(i) |= SkUnicode::kPartOfWhiteSpaceBreak;
                }
                if (this->isControl(unichar)) {
                    results->at(i) |= SkUnicode::kControl;
                }
                if (this->isDefaultIgnorable(unichar)) {
                    results->at(i) |= SkUnicode::kDefaultIgnorable;
                }
            }
        }
        return true;
    }

    bool computeCodeUnitFlags(char16_t utf16[], int utf16Units, bool replaceTabs,
                          skia_private::TArray<SkUnicode::CodeUnitFlags, true>* results) override {
        SkASSERT(false);
        return false;
    }

    // Same UTF-16 index space as SkUnicode::convertUtf8ToUtf16: one U+FFFD per maximal subpart
    void getUtf8To16Mapping(const char utf8[],
                            int utf8Units,
                            std::unordered_map<Position, Position>* results) {
        int utf16Units = 0;
        const char* ptr8 = utf8;
        const char* end8 = utf8 + utf8Units;
        while (ptr8 < end8) {
            results->emplace(ptr8 - utf8, utf16Units);
            SkUnichar uni = SkUTF::NextUTF8WithReplacement(&ptr8, end8);
            uint16_t utf16[2];
            utf16Units += SkUTF::ToUTF16(uni, utf16);
        }
        results->emplace(utf8Units, utf16Units);
    }

    bool getWords(const char utf8[], int utf8Units, const char* locale, std::vector<Position>* results) override {
        std::unordered_map<Position, Position> mapping;
        getUtf8To16Mapping(utf8, utf8Units, &mapping);
        size_t wordBreak = 0;
        while (wordBreak < SkToSizeT(utf8Units)) {
            wordBreak = next_break(
                    grapheme_next_word_break_utf8, utf8, wordBreak, SkToSizeT(utf8Units));
            if (mapping.find(wordBreak) == mapping.end()) {
                return false;
            }
            results->emplace_back(mapping[wordBreak]);
        }
        return true;
    }

    bool getUtf8Words(const char utf8[],
                      int utf8Units,
                      const char* locale,
                      std::vector<Position>* results) override {
        // Let's consider sort line breaks, whitespaces and CJK codepoints instead
        std::vector<CodeUnitFlags> breaks(utf8Units + 1, CodeUnitFlags::kNoCodeUnitFlag);

        size_t lineBreak = 0;
        breaks[lineBreak] = CodeUnitFlags::kSoftLineBreakBefore;
        while (lineBreak < SkToSizeT(utf8Units)) {
            lineBreak = next_break(
                    grapheme_next_line_break_utf8, utf8, lineBreak, SkToSizeT(utf8Units));
            breaks[lineBreak] = CodeUnitFlags::kSoftLineBreakBefore;
        }
        breaks[lineBreak] = CodeUnitFlags::kSoftLineBreakBefore;

        const char* current = utf8;
        const char* end = utf8 + utf8Units;
        while (current < end) {
            auto index = current - utf8;
            SkUnichar unichar = SkUTF::NextUTF8WithReplacement(&current, end);
            if (this->isWhitespace(unichar)) {
                breaks[index] = CodeUnitFlags::kPartOfWhiteSpaceBreak;
            } else if (this->isIdeographic(unichar)) {
                breaks[index] = CodeUnitFlags::kIdeographic;
            }
        }

        bool whitespaces = false;
        for (size_t i = 0; i < breaks.size(); ++i) {
            auto b = breaks[i];
            if (b == CodeUnitFlags::kSoftLineBreakBefore) {
                results->emplace_back(i);
                whitespaces = false;
            } else if (b == CodeUnitFlags::kIdeographic) {
                results->emplace_back(i);
                whitespaces = false;
            } else if (b == CodeUnitFlags::kPartOfWhiteSpaceBreak) {
                if (!whitespaces) {
                    results->emplace_back(i);
                }
                whitespaces = true;
            } else {
                whitespaces = false;
            }
        }

        return true;

        /*
        size_t wordBreak = 0;
        while (wordBreak < utf8Units) {
            wordBreak += grapheme_next_word_break_utf8(utf8 + wordBreak, utf8Units - wordBreak);
            results->emplace_back(wordBreak);
        }
        return true;
        */
    }

    SkString toUpper(const SkString& str) override {
        return this->toUpper(str, nullptr);
    }

    SkString toUpper(const SkString& str, const char* locale) override {
        SkString res(" ", str.size());
        grapheme_to_uppercase_utf8(str.data(), str.size(), res.data(), res.size());
        return res;
    }

    void reorderVisual(const BidiLevel runLevels[],
                       int levelsCount,
                       int32_t logicalFromVisual[]) override {
        if (levelsCount == 0) {
            // To avoid an assert in unicode
            return;
        }
        SkASSERT(runLevels != nullptr);
        fBidiFact->bidi_reorderVisual(runLevels, levelsCount, logicalFromVisual);
    }
private:
    friend class SkBreakIterator_libgrapheme;

    sk_sp<SkBidiFactory> fBidiFact = sk_make_sp<SkBidiSubsetFactory>();
};

class SkBreakIterator_libgrapheme: public SkBreakIterator {
    SkUnicode_libgrapheme* fUnicode;
    std::vector<SkUnicode::LineBreakBefore> fLineBreaks;
    Position fLineBreakIndex = 0;

public:
    explicit SkBreakIterator_libgrapheme(SkUnicode_libgrapheme* unicode) : fUnicode(unicode) { }
    Position first() override
      { return fLineBreaks[(fLineBreakIndex = 0)].pos; }
    Position current() override
      { return fLineBreaks[fLineBreakIndex].pos; }
    Position next() override {
        if (this->isDone()) {
            return kDone;
        }
        return fLineBreaks[++fLineBreakIndex].pos;
    }
    Status status() override {
        return fLineBreaks[fLineBreakIndex].breakType == SkUnicode::LineBreakType::kHardLineBreak
                       ? kLineHard
                       : kLineSoft;
    }
    bool isDone() override { return this->current() == kDone; }
    Position last() override { return this->defaultLast(); }
    Position previous() override { return this->defaultPrevious(); }
    Position preceding(Position offset) override { return this->defaultPreceding(offset); }
    Position following(Position offset) override { return this->defaultFollowing(offset); }
    bool isBoundary(Position offset) override { return this->defaultIsBoundary(offset); }
    bool setText(const char utftext8[], int utf8Units) override {
        // A rejected text leaves the empty-text state, not the previous text's boundaries
        const bool valid = utf8Units >= 0 && (utf8Units == 0 || utftext8);
        fLineBreaks.clear();
        // first() must always go to the beginning of the string with status() == 0
        fLineBreaks.emplace_back(0, SkUnicode::LineBreakType::kSoftLineBreak);
        for (size_t pos = 0; valid && pos < SkToSizeT(utf8Units);) {
            const size_t segmentStart = pos;
            const size_t step = grapheme_next_line_break_utf8(utftext8 + pos, utf8Units - pos);
            if (step == 0) {
                // Truncated UTF-8 at end of buffer yields 0; emit the terminal boundary and stop
                fLineBreaks.emplace_back(utf8Units, SkUnicode::LineBreakType::kSoftLineBreak);
                break;
            }
            pos += step;
            // Classify the code point ending the segment; step back over UTF-8 continuation bytes
            // so multi-byte breaks (U+0085, U+2028, U+2029) decode whole without reading past end
            // and an overlong LF stays U+FFFD, as in computeCodeUnitFlags
            size_t lastStart = pos - 1;
            while (lastStart > segmentStart &&
                   (static_cast<uint8_t>(utftext8[lastStart]) & 0xC0) == 0x80) {
                --lastStart;
            }
            const char* last = utftext8 + lastStart;
            const SkUnichar codePoint = SkUTF::NextUTF8WithReplacement(&last, utftext8 + pos);
            const bool isHard =
                    fUnicode->isHardBreak(codePoint) || codePoint == 0x0085 ||
                    (codePoint == '\r' && (pos == SkToSizeT(utf8Units) || utftext8[pos] != '\n'));
            fLineBreaks.emplace_back(pos,
                                     isHard ? SkUnicode::LineBreakType::kHardLineBreak
                                            : SkUnicode::LineBreakType::kSoftLineBreak);
        }
        // There is always an "end" which signals "done".
        fLineBreaks.emplace_back(kDone, SkUnicode::LineBreakType::kHardLineBreak);
        fLineBreakIndex = 0;
        return valid;
    }
    bool setText(const char16_t utftext16[], int utf16Units) override {
        SkASSERT(false);
        return false;
    }
};

std::unique_ptr<SkBidiIterator> SkUnicode_libgrapheme::makeBidiIterator(const uint16_t text[], int count,
                                                 SkBidiIterator::Direction dir) {
    return fBidiFact->MakeIterator(text, count, dir);
}
std::unique_ptr<SkBidiIterator> SkUnicode_libgrapheme::makeBidiIterator(const char text[],
                                                 int count,
                                                 SkBidiIterator::Direction dir) {
    return fBidiFact->MakeIterator(text, count, dir);
}
std::unique_ptr<SkBreakIterator> SkUnicode_libgrapheme::makeBreakIterator(const char locale[],
                                                   BreakType breakType) {
    return std::make_unique<SkBreakIterator_libgrapheme>(this);
}
std::unique_ptr<SkBreakIterator> SkUnicode_libgrapheme::makeBreakIterator(BreakType breakType) {
    return std::make_unique<SkBreakIterator_libgrapheme>(this);
}

namespace SkUnicodes::Libgrapheme {
sk_sp<SkUnicode> Make() {
    return sk_make_sp<SkUnicode_libgrapheme>();
}
}
