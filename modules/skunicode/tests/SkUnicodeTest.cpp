
/*
 * Copyright 2023 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */
#include "include/core/SkFourByteTag.h"
#include "include/core/SkSpan.h"
#include "include/core/SkStream.h"
#include "include/core/SkString.h"
#include "include/core/SkTypeface.h"
#include "src/core/SkBitmaskEnum.h"
#include "src/core/SkUTF.h"
#include "tests/Test.h"

#include "modules/skunicode/include/SkUnicode.h"
#include "modules/skunicode/src/SkUnicode_hardcoded.h"

#if defined(SK_UNICODE_ICU_IMPLEMENTATION)
#include "modules/skunicode/include/SkUnicode_icu.h"
#endif
#if defined(SK_UNICODE_LIBGRAPHEME_IMPLEMENTATION)
#include "modules/skunicode/include/SkUnicode_libgrapheme.h"
#endif
#if defined(SK_UNICODE_ICU4X_IMPLEMENTATION)
#include "modules/skunicode/include/SkUnicode_icu4x.h"
#endif
#if defined(SK_UNICODE_CLIENT_IMPLEMENTATION)
#include "modules/skunicode/include/SkUnicode_client.h"
#endif
#if defined(SK_UNICODE_BIDI_IMPLEMENTATION)
#include "modules/skunicode/include/SkUnicode_bidi.h"
#endif
#if defined(SK_UNICODE_APPLE_IMPLEMENTATION)
#include "modules/skunicode/include/SkUnicode_apple.h"
#include "src/utils/mac/SkUniqueCFRef.h"

#include <CoreFoundation/CoreFoundation.h>
#endif

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifdef SK_UNICODE_ICU_IMPLEMENTATION
#define DEF_TEST_ICU(name, reporter) \
    DEF_TEST(name##ICU, reporter) { name(reporter, SkUnicodes::ICU::Make()); }
#else
#define DEF_TEST_ICU(name, reporter)
#endif

#ifdef SK_UNICODE_ICU4X_IMPLEMENTATION
#define DEF_TEST_ICU4X(name, reporter) \
    DEF_TEST(name##ICU4X, reporter) { name(reporter, SkUnicodes::ICU4X::Make()); }
#else
#define DEF_TEST_ICU4X(name, reporter)
#endif

#ifdef SK_UNICODE_LIBGRAPHEME_IMPLEMENTATION
#define DEF_TEST_LIBGRAPHEME(name, reporter) \
    DEF_TEST(name##LIBGRAPHEME, reporter) { name(reporter, SkUnicodes::Libgrapheme::Make()); }
#else
#define DEF_TEST_LIBGRAPHEME(name, reporter)
#endif

#ifdef SK_UNICODE_APPLE_IMPLEMENTATION
#define DEF_TEST_APPLE(name, reporter) \
    DEF_TEST(name##Apple, reporter) { name(reporter, SkUnicodes::Apple::Make()); }
#else
#define DEF_TEST_APPLE(name, reporter)
#endif

#define DEF_TEST_NOIMPL(name, reporter)

#define DEF_TEST_UNICODES(name, reporter) \
    static void name(skiatest::Reporter* reporter, sk_sp<SkUnicode> unicode); \
    DEF_TEST_ICU(name, reporter) \
    DEF_TEST_ICU4X(name, reporter) \
    DEF_TEST_LIBGRAPHEME(name, reporter) \
    DEF_TEST_APPLE(name, reporter) \
    DEF_TEST_NOIMPL(name, reporter) \
    void name(skiatest::Reporter* reporter, sk_sp<SkUnicode> unicode)

#define DEF_TEST_ICU_UNICODES(name, reporter) \
    static void name(skiatest::Reporter* reporter, sk_sp<SkUnicode> unicode); \
    DEF_TEST_ICU(name, reporter) \
    DEF_TEST_ICU4X(name, reporter) \
    DEF_TEST_APPLE(name, reporter) \
    DEF_TEST_NOIMPL(name, reporter) \
    void name(skiatest::Reporter* reporter, sk_sp<SkUnicode> unicode)

using namespace skia_private;

#ifdef SK_UNICODE_CLIENT_IMPLEMENTATION
UNIX_ONLY_TEST(SkUnicode_Client, reporter) {
    std::u16string text = u"\U000f2008";
    auto utf8 = SkUnicode::convertUtf16ToUtf8(text.data(), text.size());
    auto client = SkUnicodes::Client::Make
                  (SkSpan<char>(&utf8[0], utf8.size()), {}, {}, {});
    skia_private::TArray<SkUnicode::CodeUnitFlags, true> results;
    client->computeCodeUnitFlags(utf8.data(), utf8.size(), false, &results);

    for (auto flag : results) {
        REPORTER_ASSERT(reporter, !SkUnicode::hasPartOfWhiteSpaceBreakFlag(flag));
    }
}
#endif

#if defined(SK_UNICODE_CLIENT_IMPLEMENTATION)
// Each UTF-8 code unit of a code point must get the flags of that code point.
// An invalid sequence gets the flags of U+FFFD, as in SkUTF::NextUTF8WithReplacement.
static void check_client_code_unit_flags(skiatest::Reporter* reporter,
                                         const std::string& text,
                                         bool replaceTabs) {
    std::string out = text;
    auto client = SkUnicodes::Client::Make(SkSpan<char>(out.data(), out.size()), {}, {}, {});
    if (!client) {
        REPORTER_ASSERT(reporter, client);
        return;
    }
    constexpr auto kMask = SkUnicode::kPartOfIntraWordBreak | SkUnicode::kPartOfWhiteSpaceBreak |
                           SkUnicode::kControl | SkUnicode::kIdeographic | SkUnicode::kTabulation;
    TArray<SkUnicode::CodeUnitFlags, true> results;
    REPORTER_ASSERT(reporter,
                    client->computeCodeUnitFlags(out.data(), out.size(), replaceTabs, &results));
    REPORTER_ASSERT(reporter, results.size() == SkToInt(text.size() + 1));
    const char* ptr = text.data();
    const char* end = text.data() + text.size();
    while (ptr < end) {
        const int start = ptr - text.data();
        SkUnichar c = SkUTF::NextUTF8WithReplacement(&ptr, end);
        const bool tab = replaceTabs && c == '\t';
        SkUnicode::CodeUnitFlags expected = SkUnicode::kNoCodeUnitFlag;
        if (tab) {
            // A tab keeps kTabulation and gets the flags of a space.
            c = ' ';
            expected |= SkUnicode::kTabulation;
        }
        if (client->isSpace(c)) {
            expected |= SkUnicode::kPartOfIntraWordBreak;
        }
        if (client->isWhitespace(c)) {
            expected |= SkUnicode::kPartOfWhiteSpaceBreak;
        }
        if (client->isControl(c)) {
            expected |= SkUnicode::kControl;
        }
        if (client->isIdeographic(c)) {
            expected |= SkUnicode::kIdeographic;
        }
        for (int i = start; i < ptr - text.data(); ++i) {
            if ((results[i] & kMask) != expected || out[i] != (tab ? ' ' : text[i])) {
                ERRORF(reporter,
                       "U+%04X code unit %d: %x != %x",
                       (unsigned)c,
                       i - start,
                       (unsigned)(results[i] & kMask),
                       (unsigned)expected);
                return;
            }
        }
    }
}

DEF_TEST(SkUnicode_Client_ComputeCodeUnitFlagsAllCodePoints, reporter) {
    // All scalar values from U+0000 to U+10FFFF
    std::string text;
    for (SkUnichar c = 0; c <= 0x10FFFF; ++c) {
        if (c >= 0xD800 && c <= 0xDFFF) {
            continue;
        }
        char utf8[SkUTF::kMaxBytesInUTF8Sequence];
        text.append(utf8, SkUTF::ToUTF8(c, utf8));
    }
    check_client_code_unit_flags(reporter, text, /*replaceTabs=*/false);
    check_client_code_unit_flags(reporter, text, /*replaceTabs=*/true);
}

DEF_TEST(SkUnicode_Client_ComputeCodeUnitFlagsInvalidUTF8, reporter) {
    // clang-format off
    const char* kInvalid[] = {
            "\x80", "\xBF", "\x80\x80",          // lone continuation bytes
            "\xC3", "\xE4\xB8", "\xF0\x9F\x98",  // truncated sequences
            "\xC0\x80", "\xC1\xBF",              // overlong, 2 bytes
            "\xE0\x80\x80", "\xF0\x80\x80\x80",  // overlong, 3 and 4 bytes
            "\xED\xA0\x80", "\xF4\x90\x80\x80",  // surrogate, above U+10FFFF
            "\xF5\x80\x80\x80", "\xFE", "\xFF",  // bytes that are never in UTF-8
            "\xE4\x41\xB8",                      // continuation byte missing
    };
    // clang-format on
    for (const char* invalid : kInvalid) {
        // Valid text with ideographs, tabs and spaces before the invalid bytes.
        // SkUTF treats the rest of the text as one invalid sequence.
        const std::string text = std::string("\xE4\xB8\xAD\t a") + invalid + "\xE3\x80\x80\t b";
        check_client_code_unit_flags(reporter, text, /*replaceTabs=*/false);
        check_client_code_unit_flags(reporter, text, /*replaceTabs=*/true);
    }
}
#endif

#if defined(SK_UNICODE_ICU_IMPLEMENTATION)
UNIX_ONLY_TEST(SkUnicode_Compiled_Native, reporter) {
    auto icu = SkUnicodes::ICU::Make();
    if (!icu) {
        REPORTER_ASSERT(reporter, icu);
        return;
    }
    std::u16string text = u"\U000f2008";
    auto utf8 = SkUnicode::convertUtf16ToUtf8(text.data(), text.size());
    skia_private::TArray<SkUnicode::CodeUnitFlags, true> results;
    icu->computeCodeUnitFlags(utf8.data(), utf8.size(), false, &results);
    for (auto flag : results) {
        REPORTER_ASSERT(reporter, !SkUnicode::hasPartOfWhiteSpaceBreakFlag(flag));
    }
}
#endif

#if defined(SK_UNICODE_APPLE_IMPLEMENTATION)
DEF_TEST(SkUnicode_Apple_Native, reporter) {
    auto apple = SkUnicodes::Apple::Make();
    if (!apple) {
        REPORTER_ASSERT(reporter, apple);
        return;
    }
    std::u16string text = u"\U000f2008";
    auto utf8 = SkUnicode::convertUtf16ToUtf8(text.data(), text.size());
    skia_private::TArray<SkUnicode::CodeUnitFlags, true> results;
    apple->computeCodeUnitFlags(utf8.data(), utf8.size(), false, &results);
    for (auto flag : results) {
        REPORTER_ASSERT(reporter, !SkUnicode::hasPartOfWhiteSpaceBreakFlag(flag));
    }
}
#endif

#if defined(SK_UNICODE_LIBGRAPHEME_IMPLEMENTATION)
UNIX_ONLY_TEST(SkUnicode_GetUtf8Words, reporter) {
    SkString text("1 22 333 4444 55555 666666 7777777");
    std::vector<SkUnicode::Position> expected = { 0, 1, 2, 4, 5, 8, 9, 13, 14, 19, 20, 26, 27, 34 };
    auto libgrapheme = SkUnicodes::Libgrapheme::Make();
    std::vector<SkUnicode::Position> results;
    auto result = libgrapheme->getUtf8Words(text.data(), text.size(), "en", &results);
    REPORTER_ASSERT(reporter, result);
    REPORTER_ASSERT(reporter, results.size() == expected.size());
    for (auto i = 0ul; i < results.size(); ++i) {
        REPORTER_ASSERT(reporter, results[i] == expected[i]);
    }
}
#endif

#if defined(SK_UNICODE_ICU_IMPLEMENTATION)
UNIX_ONLY_TEST(SkUnicode_Compiled_GetSentences, reporter) {
    auto icu = SkUnicodes::ICU::Make();
    if (!icu) {
        REPORTER_ASSERT(reporter, icu);
        return;
    }
    SkString text("Hello world! Hello world? Hello world... Not a sentence end: 3.1415926");
    std::vector<SkUnicode::Position> expected = {0, 13, 26, 41, 70};
    std::vector<SkUnicode::Position> results;
    auto result = icu->getSentences(text.data(), text.size(), nullptr, &results);
    REPORTER_ASSERT(reporter, result);
    REPORTER_ASSERT(reporter, results.size() == expected.size());
    for (auto i = 0ul; i < results.size(); ++i) {
        REPORTER_ASSERT(reporter, results[i] == expected[i]);
    }
}
#endif

#if defined(SK_UNICODE_APPLE_IMPLEMENTATION)
DEF_TEST(SkUnicode_Apple_GetUtf8Words, reporter) {
    SkString text("1 22 333 4444 55555 666666 7777777");
    std::vector<SkUnicode::Position> expected = { 0, 1, 2, 4, 5, 8, 9, 13, 14, 19, 20, 26, 27, 34 };
    auto apple = SkUnicodes::Apple::Make();
    if (!apple) {
        REPORTER_ASSERT(reporter, apple);
        return;
    }
    std::vector<SkUnicode::Position> results;
    auto result = apple->getUtf8Words(text.data(), text.size(), "en", &results);
    REPORTER_ASSERT(reporter, result);
    REPORTER_ASSERT(reporter, results.size() == expected.size());
    for (auto i = 0ul; i < results.size(); ++i) {
        REPORTER_ASSERT(reporter, results[i] == expected[i]);
    }

    SkString cyrillic("Привет мир");
    std::vector<SkUnicode::Position> cyrillicExpected = {0, 12, 13, 19};
    results.clear();
    result = apple->getUtf8Words(cyrillic.data(), cyrillic.size(), "ru", &results);
    REPORTER_ASSERT(reporter, result);
    REPORTER_ASSERT(reporter, results.size() == cyrillicExpected.size());
    for (auto i = 0ul; i < results.size(); ++i) {
        REPORTER_ASSERT(reporter, results[i] == cyrillicExpected[i]);
    }

    SkString mixed("Hello مرحبا World بالعالم");
    std::vector<SkUnicode::Position> mixedExpected = {0, 5, 6, 16, 17, 22, 23, 37};
    results.clear();
    result = apple->getUtf8Words(mixed.data(), mixed.size(), nullptr, &results);
    REPORTER_ASSERT(reporter, result);
    REPORTER_ASSERT(reporter, results.size() == mixedExpected.size());
    for (auto i = 0ul; i < results.size(); ++i) {
        REPORTER_ASSERT(reporter, results[i] == mixedExpected[i]);
    }
}

DEF_TEST(SkUnicode_Apple_GetSentences, reporter) {
    auto apple = SkUnicodes::Apple::Make();
    if (!apple) {
        REPORTER_ASSERT(reporter, apple);
        return;
    }
    SkString text("Hello world! Hello world? Hello world... Not a sentence end: 3.1415926");
    std::vector<SkUnicode::Position> expected = {0, 13, 26, 41, 70};
    std::vector<SkUnicode::Position> results;
    auto result = apple->getSentences(text.data(), text.size(), nullptr, &results);
    REPORTER_ASSERT(reporter, result);
    REPORTER_ASSERT(reporter, results.size() == expected.size());
    for (auto i = 0ul; i < results.size(); ++i) {
        REPORTER_ASSERT(reporter, results[i] == expected[i]);
    }

    SkString cyrillic("Привет мир! Как дела? Все хорошо.");
    std::vector<SkUnicode::Position> cyrillicExpected = {0, 21, 38, 58};
    results.clear();
    result = apple->getSentences(cyrillic.data(), cyrillic.size(), "ru", &results);
    REPORTER_ASSERT(reporter, result);
    REPORTER_ASSERT(reporter, results.size() == cyrillicExpected.size());
    for (auto i = 0ul; i < results.size(); ++i) {
        REPORTER_ASSERT(reporter, results[i] == cyrillicExpected[i]);
    }

    SkString mixed("Hello world! مرحبا بالعالم؟ How are you?");
    std::vector<SkUnicode::Position> mixedExpected = {0, 13, 41, 53};
    results.clear();
    result = apple->getSentences(mixed.data(), mixed.size(), nullptr, &results);
    REPORTER_ASSERT(reporter, result);
    REPORTER_ASSERT(reporter, results.size() == mixedExpected.size());
    for (auto i = 0ul; i < results.size(); ++i) {
        REPORTER_ASSERT(reporter, results[i] == mixedExpected[i]);
    }
}

DEF_TEST(SkUnicode_Apple_BreakIterator_Utf8_Hostile, reporter) {
    auto apple = SkUnicodes::Apple::Make();
    REPORTER_ASSERT(reporter, apple);
    if (!apple) {
        return;
    }

    auto collectBreaks = [](SkBreakIterator* iter) {
        std::vector<SkBreakIterator::Position> breaks;
        for (auto pos = iter->first(); !iter->isDone(); pos = iter->next()) {
            breaks.push_back(pos);
        }
        return breaks;
    };

    {
        SkString text("Привет мир");
        auto wordIter = apple->makeBreakIterator("ru", SkUnicode::BreakType::kWords);
        REPORTER_ASSERT(reporter, wordIter);
        REPORTER_ASSERT(reporter, wordIter->setText(text.data(), text.size()));
        std::vector<SkBreakIterator::Position> expectedWords = {0, 12, 13, 19};
        REPORTER_ASSERT(reporter, collectBreaks(wordIter.get()) == expectedWords);

        auto graphemeIter = apple->makeBreakIterator("ru", SkUnicode::BreakType::kGraphemes);
        REPORTER_ASSERT(reporter, graphemeIter);
        REPORTER_ASSERT(reporter, graphemeIter->setText(text.data(), text.size()));
        std::vector<SkBreakIterator::Position> expectedGraphemes = {
            0, 2, 4, 6, 8, 10, 12, 13, 15, 17, 19
        };
        REPORTER_ASSERT(reporter, collectBreaks(graphemeIter.get()) == expectedGraphemes);
    }

    {
        SkString text("你好世界");
        auto graphemeIter = apple->makeBreakIterator("zh", SkUnicode::BreakType::kGraphemes);
        REPORTER_ASSERT(reporter, graphemeIter);
        REPORTER_ASSERT(reporter, graphemeIter->setText(text.data(), text.size()));
        std::vector<SkBreakIterator::Position> expectedGraphemes = {0, 3, 6, 9, 12};
        REPORTER_ASSERT(reporter, collectBreaks(graphemeIter.get()) == expectedGraphemes);
    }

    {
        SkString text("😀😃😄");
        auto graphemeIter = apple->makeBreakIterator(SkUnicode::BreakType::kGraphemes);
        REPORTER_ASSERT(reporter, graphemeIter);
        REPORTER_ASSERT(reporter, graphemeIter->setText(text.data(), text.size()));
        std::vector<SkBreakIterator::Position> expectedGraphemes = {0, 4, 8, 12};
        REPORTER_ASSERT(reporter, collectBreaks(graphemeIter.get()) == expectedGraphemes);
    }

    {
        // UAX #14 LF and U+2029 Paragraph Separator must produce kHardLineBreakBefore status
        SkString text("Привет\nмир\u2029конец");
        auto lineIter = apple->makeBreakIterator(SkUnicode::BreakType::kLines);
        REPORTER_ASSERT(reporter, lineIter);
        REPORTER_ASSERT(reporter, lineIter->setText(text.data(), text.size()));
        std::vector<SkBreakIterator::Position> breaks;
        std::vector<SkBreakIterator::Status> statuses;
        for (auto pos = lineIter->first(); !lineIter->isDone(); pos = lineIter->next()) {
            breaks.push_back(pos);
            statuses.push_back(lineIter->status());
        }
        std::vector<SkBreakIterator::Position> expectedLines = {0, 13, 22, 32};
        REPORTER_ASSERT(reporter, breaks == expectedLines);
        REPORTER_ASSERT(reporter, !(statuses[0] & SkUnicode::CodeUnitFlags::kHardLineBreakBefore));
        REPORTER_ASSERT(reporter, statuses[1] & SkUnicode::CodeUnitFlags::kHardLineBreakBefore);
        REPORTER_ASSERT(reporter, statuses[2] & SkUnicode::CodeUnitFlags::kHardLineBreakBefore);
        REPORTER_ASSERT(reporter, !(statuses[3] & SkUnicode::CodeUnitFlags::kHardLineBreakBefore));
    }

    {
        // UAX #29 GB3 coalesces CRLF into a single grapheme cluster; empty and CR-only inputs
        // must still emit valid boundary sentinels
        SkString crlf("a\r\nb");
        auto graphemeIter = apple->makeBreakIterator(SkUnicode::BreakType::kGraphemes);
        REPORTER_ASSERT(reporter, graphemeIter->setText(crlf.data(), crlf.size()));
        std::vector<SkBreakIterator::Position> expectedCrlf = {0, 1, 3, 4};
        REPORTER_ASSERT(reporter, collectBreaks(graphemeIter.get()) == expectedCrlf);

        TArray<SkUnicode::CodeUnitFlags, true> flags;
        REPORTER_ASSERT(reporter,
                        apple->computeCodeUnitFlags(crlf.data(), crlf.size(), false, &flags));
        REPORTER_ASSERT(reporter, flags[1] & SkUnicode::CodeUnitFlags::kGraphemeStart);
        REPORTER_ASSERT(reporter, !(flags[2] & SkUnicode::CodeUnitFlags::kGraphemeStart));
        REPORTER_ASSERT(reporter, flags[3] & SkUnicode::CodeUnitFlags::kGraphemeStart);

        auto lineIter = apple->makeBreakIterator(SkUnicode::BreakType::kLines);
        REPORTER_ASSERT(reporter, lineIter->setText("", 0));
        std::vector<SkBreakIterator::Position> expectedEmpty = {0};
        REPORTER_ASSERT(reporter, collectBreaks(lineIter.get()) == expectedEmpty);

        REPORTER_ASSERT(reporter, lineIter->setText("\r", 1));
        std::vector<SkBreakIterator::Position> expectedCrOnly = {0, 1};
        REPORTER_ASSERT(reporter, collectBreaks(lineIter.get()) == expectedCrOnly);

        REPORTER_ASSERT(reporter, apple->computeCodeUnitFlags(crlf.data(), 0, false, &flags));
        REPORTER_ASSERT(reporter, flags.size() == 1);
        REPORTER_ASSERT(reporter,
                        flags[0] == (SkUnicode::CodeUnitFlags::kSoftLineBreakBefore |
                                     SkUnicode::CodeUnitFlags::kGraphemeStart));
    }
}

DEF_TEST(SkUnicode_Apple_BreakIterator_Utf16_Hostile, reporter) {
    auto apple = SkUnicodes::Apple::Make();
    REPORTER_ASSERT(reporter, apple);
    if (!apple) {
        return;
    }

    auto collectBreaks = [](SkBreakIterator* iter) {
        std::vector<SkBreakIterator::Position> breaks;
        for (auto pos = iter->first(); !iter->isDone(); pos = iter->next()) {
            breaks.push_back(pos);
        }
        return breaks;
    };

    {
        std::u16string u16Text = u"Привет мир";
        auto wordIter = apple->makeBreakIterator("ru", SkUnicode::BreakType::kWords);
        REPORTER_ASSERT(reporter, wordIter);
        REPORTER_ASSERT(reporter, wordIter->setText(u16Text.data(), u16Text.size()));
        std::vector<SkBreakIterator::Position> expectedWords = {0, 6, 7, 10};
        REPORTER_ASSERT(reporter, collectBreaks(wordIter.get()) == expectedWords);

        auto graphemeIter = apple->makeBreakIterator("ru", SkUnicode::BreakType::kGraphemes);
        REPORTER_ASSERT(reporter, graphemeIter);
        REPORTER_ASSERT(reporter, graphemeIter->setText(u16Text.data(), u16Text.size()));
        std::vector<SkBreakIterator::Position> expectedGraphemes = {
            0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10
        };
        REPORTER_ASSERT(reporter, collectBreaks(graphemeIter.get()) == expectedGraphemes);
    }

    {
        std::u16string u16Text = u"😀😃😄";
        auto graphemeIter = apple->makeBreakIterator(SkUnicode::BreakType::kGraphemes);
        REPORTER_ASSERT(reporter, graphemeIter);
        REPORTER_ASSERT(reporter, graphemeIter->setText(u16Text.data(), u16Text.size()));
        std::vector<SkBreakIterator::Position> expectedGraphemes = {0, 2, 4, 6};
        REPORTER_ASSERT(reporter, collectBreaks(graphemeIter.get()) == expectedGraphemes);
    }

    {
        // UAX #14 LF and U+2029 Paragraph Separator must produce kHardLineBreakBefore in UTF-16
        std::u16string u16Text = u"Привет\nмир\u2029конец";
        auto lineIter = apple->makeBreakIterator(SkUnicode::BreakType::kLines);
        REPORTER_ASSERT(reporter, lineIter);
        REPORTER_ASSERT(reporter, lineIter->setText(u16Text.data(), u16Text.size()));
        std::vector<SkBreakIterator::Position> breaks;
        std::vector<SkBreakIterator::Status> statuses;
        for (auto pos = lineIter->first(); !lineIter->isDone(); pos = lineIter->next()) {
            breaks.push_back(pos);
            statuses.push_back(lineIter->status());
        }
        std::vector<SkBreakIterator::Position> expectedLines = {0, 7, 11, 16};
        REPORTER_ASSERT(reporter, breaks == expectedLines);
        REPORTER_ASSERT(reporter, !(statuses[0] & SkUnicode::CodeUnitFlags::kHardLineBreakBefore));
        REPORTER_ASSERT(reporter, statuses[1] & SkUnicode::CodeUnitFlags::kHardLineBreakBefore);
        REPORTER_ASSERT(reporter, statuses[2] & SkUnicode::CodeUnitFlags::kHardLineBreakBefore);
        REPORTER_ASSERT(reporter, !(statuses[3] & SkUnicode::CodeUnitFlags::kHardLineBreakBefore));
    }

    {
        // UAX #29 GB3 coalesces CRLF into a single grapheme cluster in UTF-16
        std::u16string crlf = u"a\r\nb";
        auto graphemeIter = apple->makeBreakIterator(SkUnicode::BreakType::kGraphemes);
        REPORTER_ASSERT(reporter, graphemeIter->setText(crlf.data(), crlf.size()));
        std::vector<SkBreakIterator::Position> expectedCrlf = {0, 1, 3, 4};
        REPORTER_ASSERT(reporter, collectBreaks(graphemeIter.get()) == expectedCrlf);

        TArray<SkUnicode::CodeUnitFlags, true> flags;
        REPORTER_ASSERT(reporter,
                        apple->computeCodeUnitFlags(crlf.data(), crlf.size(), false, &flags));
        REPORTER_ASSERT(reporter, flags[1] & SkUnicode::CodeUnitFlags::kGraphemeStart);
        REPORTER_ASSERT(reporter, !(flags[2] & SkUnicode::CodeUnitFlags::kGraphemeStart));
        REPORTER_ASSERT(reporter, flags[3] & SkUnicode::CodeUnitFlags::kGraphemeStart);

        auto lineIter = apple->makeBreakIterator(SkUnicode::BreakType::kLines);
        REPORTER_ASSERT(reporter, lineIter->setText(u"", 0));
        std::vector<SkBreakIterator::Position> expectedEmpty = {0};
        REPORTER_ASSERT(reporter, collectBreaks(lineIter.get()) == expectedEmpty);

        REPORTER_ASSERT(reporter, lineIter->setText(u"\r", 1));
        std::vector<SkBreakIterator::Position> expectedCrOnly = {0, 1};
        REPORTER_ASSERT(reporter, collectBreaks(lineIter.get()) == expectedCrOnly);

        REPORTER_ASSERT(reporter, apple->computeCodeUnitFlags(crlf.data(), 0, false, &flags));
        REPORTER_ASSERT(reporter, flags.size() == 1);
        REPORTER_ASSERT(reporter,
                        flags[0] == (SkUnicode::CodeUnitFlags::kSoftLineBreakBefore |
                                     SkUnicode::CodeUnitFlags::kGraphemeStart));
    }
}

#endif

[[maybe_unused]] static void SkUnicode_CharProperties(SkUnicode* unicode,
                                                      skiatest::Reporter* reporter) {
    // Cc, Cf, Zl, and Zp control/format ranges vs Variation Selectors Supplement (U+E0100..U+E01EF)
    REPORTER_ASSERT(reporter, unicode->isControl(0x00));
    REPORTER_ASSERT(reporter, unicode->isControl(0x1F));
    REPORTER_ASSERT(reporter, unicode->isControl(0x7F));
    REPORTER_ASSERT(reporter, unicode->isControl(0x9F));
    REPORTER_ASSERT(reporter, unicode->isControl(0x00AD));
    REPORTER_ASSERT(reporter, unicode->isControl(0x0600));
    REPORTER_ASSERT(reporter, unicode->isControl(0x061C));
    REPORTER_ASSERT(reporter, unicode->isControl(0x180E));
    REPORTER_ASSERT(reporter, unicode->isControl(0x200B));
    REPORTER_ASSERT(reporter, unicode->isControl(0x200D));
    REPORTER_ASSERT(reporter, unicode->isControl(0x2028));
    REPORTER_ASSERT(reporter, unicode->isControl(0x2029));
    REPORTER_ASSERT(reporter, unicode->isControl(0x202E));
    REPORTER_ASSERT(reporter, unicode->isControl(0x2060));
    REPORTER_ASSERT(reporter, unicode->isControl(0x2066));
    REPORTER_ASSERT(reporter, unicode->isControl(0xFEFF));
    REPORTER_ASSERT(reporter, unicode->isControl(0xFFF9));
    REPORTER_ASSERT(reporter, unicode->isControl(0xE0001));
    REPORTER_ASSERT(reporter, unicode->isControl(0xE0020));
    REPORTER_ASSERT(reporter, unicode->isControl(0xE007F));
    REPORTER_ASSERT(reporter, !unicode->isControl(0xE0100));
    REPORTER_ASSERT(reporter, !unicode->isControl(0xE0101));
    REPORTER_ASSERT(reporter, !unicode->isControl(0xE0120));
    REPORTER_ASSERT(reporter, !unicode->isControl('A'));
    REPORTER_ASSERT(reporter, !unicode->isControl(' '));

    // ASCII information separators (FS..US) and ZWSP exclusion in isSpace/isWhitespace
    REPORTER_ASSERT(reporter, unicode->isSpace(' '));
    REPORTER_ASSERT(reporter, unicode->isSpace('\t'));
    REPORTER_ASSERT(reporter, unicode->isSpace('\n'));
    REPORTER_ASSERT(reporter, unicode->isSpace(0x001C));
    REPORTER_ASSERT(reporter, unicode->isSpace(0x001F));
    REPORTER_ASSERT(reporter, unicode->isSpace(0x00A0));
    REPORTER_ASSERT(reporter, unicode->isSpace(0x202F));
    REPORTER_ASSERT(reporter, unicode->isSpace(0x3000));
    REPORTER_ASSERT(reporter, !unicode->isSpace(0x200B));
    REPORTER_ASSERT(reporter, !unicode->isSpace('A'));

    REPORTER_ASSERT(reporter, unicode->isWhitespace(' '));
    REPORTER_ASSERT(reporter, unicode->isWhitespace('\t'));
    REPORTER_ASSERT(reporter, unicode->isWhitespace('\n'));
    REPORTER_ASSERT(reporter, unicode->isWhitespace(0x001C));
    REPORTER_ASSERT(reporter, unicode->isWhitespace(0x001F));
    REPORTER_ASSERT(reporter, unicode->isWhitespace(0x3000));
    REPORTER_ASSERT(reporter, !unicode->isWhitespace(0x00A0));
    REPORTER_ASSERT(reporter, !unicode->isWhitespace(0x2007));
    REPORTER_ASSERT(reporter, !unicode->isWhitespace(0x200B));
    REPORTER_ASSERT(reporter, !unicode->isWhitespace(0x202F));
    REPORTER_ASSERT(reporter, !unicode->isWhitespace(0x0085));
    REPORTER_ASSERT(reporter, !unicode->isWhitespace('A'));

    // UAX #14 LF/BK mandatory breaks vs CR and NEL
    REPORTER_ASSERT(reporter, unicode->isHardBreak('\n'));
    REPORTER_ASSERT(reporter, unicode->isHardBreak('\v'));
    REPORTER_ASSERT(reporter, unicode->isHardBreak('\f'));
    REPORTER_ASSERT(reporter, unicode->isHardBreak(0x2028));
    REPORTER_ASSERT(reporter, unicode->isHardBreak(0x2029));
    REPORTER_ASSERT(reporter, !unicode->isHardBreak('\r'));
    REPORTER_ASSERT(reporter, !unicode->isHardBreak(0x0085));
    REPORTER_ASSERT(reporter, !unicode->isHardBreak(' '));
    REPORTER_ASSERT(reporter, !unicode->isHardBreak('A'));

    // Unicode Default_Ignorable_Code_Point property
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0x00AD));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0x034F));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0x061C));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0x115F));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0x1160));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0x17B4));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0x17B5));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0x180B));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0x180E));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0x180F));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0x200B));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0x200C));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0x200D));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0x200E));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0x200F));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0x202A));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0x202E));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0x2060));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0x2066));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0x2069));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0x206F));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0x3164));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0xFE00));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0xFE0F));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0xFEFF));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0xFFA0));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0xFFF0));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0xFFF8));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0x1BCA0));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0x1D173));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0xE0000));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0xE0001));
    REPORTER_ASSERT(reporter, unicode->isDefaultIgnorable(0xE0FFF));
    REPORTER_ASSERT(reporter, !unicode->isDefaultIgnorable('A'));
    REPORTER_ASSERT(reporter, !unicode->isDefaultIgnorable(' '));
    REPORTER_ASSERT(reporter, !unicode->isDefaultIgnorable('\n'));
    REPORTER_ASSERT(reporter, !unicode->isDefaultIgnorable(0x00A0));
    REPORTER_ASSERT(reporter, !unicode->isDefaultIgnorable(0x200A));
    REPORTER_ASSERT(reporter, !unicode->isDefaultIgnorable(0x2010));
}

#if defined(SK_UNICODE_ICU_IMPLEMENTATION)
// Match other SkUnicode_Compiled_* tests: Windows bots do not bundle icudtl.dat in the test cwd
UNIX_ONLY_TEST(SkUnicode_Compiled_CharProperties, reporter) {
    auto icu = SkUnicodes::ICU::Make();
    REPORTER_ASSERT(reporter, icu);
    if (!icu) {
        return;
    }
    SkUnicode_CharProperties(icu.get(), reporter);
}
#endif

#if defined(SK_UNICODE_RUNTIME_ICU_AVAILABLE)
// The OS ICU must load (no icudtl.dat needed, so this also runs on Windows) and split ASCII words
// and lines at spaces, which every ICU version agrees on
DEF_TEST(SkUnicode_RuntimeICU_Loads, reporter) {
    auto icu = SkUnicodes::ICU::Make();
    REPORTER_ASSERT(reporter, icu);
    if (!icu) {
        return;
    }
    SkString text("1 22 333");
    std::vector<SkUnicode::Position> expectedWords = {0, 1, 2, 4, 5, 8};
    std::vector<SkUnicode::Position> words;
    REPORTER_ASSERT(reporter, icu->getUtf8Words(text.data(), text.size(), "en", &words));
    REPORTER_ASSERT(reporter, words == expectedWords, "words: %zu", words.size());

    skia_private::TArray<SkUnicode::CodeUnitFlags, true> flags;
    REPORTER_ASSERT(reporter, icu->computeCodeUnitFlags(text.data(), text.size(), false, &flags));
    // Text start and end are soft breaks too; flags has one entry past the last byte
    for (int i = 0; i < flags.size(); ++i) {
        bool lineStart = i == 0 || i == 2 || i == 5 || i == 8;
        bool softBreak = (flags[i] & SkUnicode::kSoftLineBreakBefore) != 0;
        REPORTER_ASSERT(reporter, softBreak == lineStart, "index %d", i);
    }
}
#endif

#if defined(SK_UNICODE_APPLE_IMPLEMENTATION)
DEF_TEST(SkUnicode_Apple_CharProperties, reporter) {
    auto apple = SkUnicodes::Apple::Make();
    REPORTER_ASSERT(reporter, apple);
    if (!apple) {
        return;
    }
    SkUnicode_CharProperties(apple.get(), reporter);

    // Inclusive ideographic block upper bounds in SkUnicodeHardCodedCharProperties
    REPORTER_ASSERT(reporter, apple->isIdeographic(0x11FF));
    REPORTER_ASSERT(reporter, apple->isIdeographic(0xA4CF));
    REPORTER_ASSERT(reporter, apple->isIdeographic(0xD7AF));
    REPORTER_ASSERT(reporter, apple->isIdeographic(0x2FFFF));
    REPORTER_ASSERT(reporter, !apple->isIdeographic(0x1200));
    REPORTER_ASSERT(reporter, !apple->isIdeographic(0x30000));
}
#endif

#if defined(SK_UNICODE_ICU_IMPLEMENTATION)
// Hard-coded emoji properties agree with ICU on U+0000..U+10FFFF; the keycap bases '0'-'9', '#',
// '*' are both Emoji and Emoji_Component
[[maybe_unused]] static void SkUnicode_HardCodedEmojiPropertiesMatchICU(
        skiatest::Reporter* reporter, sk_sp<SkUnicode> unicode) {
    auto icu = SkUnicodes::ICU::Make();
    REPORTER_ASSERT(reporter, unicode);
    // Windows test bots do not ship icudtl.dat, so ICU cannot load there
#if !defined(SK_BUILD_FOR_WIN)
    REPORTER_ASSERT(reporter, icu);
#endif
    if (!unicode || !icu) {
        return;
    }
    struct Property {
        const char* name;
        bool (SkUnicode::*predicate)(SkUnichar);
    };
    static constexpr std::array<Property, 3> kProperties = {{
            {"isEmojiComponent", &SkUnicode::isEmojiComponent},
            {"isEmojiModifier", &SkUnicode::isEmojiModifier},
            {"isRegionalIndicator", &SkUnicode::isRegionalIndicator},
    }};
    for (const Property& property : kProperties) {
        int mismatches = 0;
        SkString examples;
        for (SkUnichar c = 0; c <= 0x10FFFF; ++c) {
            const bool actual = (unicode.get()->*property.predicate)(c);
            if (actual != (icu.get()->*property.predicate)(c)) {
                if (++mismatches <= 8) {
                    examples.appendf(" U+%04X=%d", (unsigned)c, actual);
                }
            }
        }
        REPORTER_ASSERT(reporter,
                        mismatches == 0,
                        "%s: %d code points differ from ICU, first:%s",
                        property.name,
                        mismatches,
                        examples.c_str());
    }
}

#if defined(SK_UNICODE_LIBGRAPHEME_IMPLEMENTATION)
DEF_TEST(SkUnicode_HardCodedEmojiPropertiesMatchICU_Libgrapheme, reporter) {
    SkUnicode_HardCodedEmojiPropertiesMatchICU(reporter, SkUnicodes::Libgrapheme::Make());
}
#endif

#if defined(SK_UNICODE_BIDI_IMPLEMENTATION)
DEF_TEST(SkUnicode_HardCodedEmojiPropertiesMatchICU_Bidi, reporter) {
    SkUnicode_HardCodedEmojiPropertiesMatchICU(reporter, SkUnicodes::Bidi::Make());
}
#endif

#if defined(SK_UNICODE_APPLE_IMPLEMENTATION)
DEF_TEST(SkUnicode_HardCodedEmojiPropertiesMatchICU_Apple, reporter) {
    SkUnicode_HardCodedEmojiPropertiesMatchICU(reporter, SkUnicodes::Apple::Make());
}
#endif
#endif  // SK_UNICODE_ICU_IMPLEMENTATION

// IsSpace and IsWhitespace hold for exactly these code points in U+0000..U+10FFFF; NEL, NBSP,
// figure space and narrow NBSP are spaces but not whitespace
DEF_TEST(SkUnicode_HardCoded_SpaceAndWhitespaceSets, reporter) {
    static constexpr std::array<SkUnichar, 29> kSpaces = {
            0x0009, 0x000A, 0x000B, 0x000C, 0x000D, 0x001C, 0x001D, 0x001E, 0x001F, 0x0020,
            0x0085, 0x00A0, 0x1680, 0x2000, 0x2001, 0x2002, 0x2003, 0x2004, 0x2005, 0x2006,
            0x2007, 0x2008, 0x2009, 0x200A, 0x2028, 0x2029, 0x202F, 0x205F, 0x3000};
    static constexpr std::array<SkUnichar, 25> kWhitespaces = {
            0x0009, 0x000A, 0x000B, 0x000C, 0x000D, 0x001C, 0x001D, 0x001E, 0x001F,
            0x0020, 0x1680, 0x2000, 0x2001, 0x2002, 0x2003, 0x2004, 0x2005, 0x2006,
            0x2008, 0x2009, 0x200A, 0x2028, 0x2029, 0x205F, 0x3000};
    for (SkUnichar c = 0; c <= 0x10FFFF; ++c) {
        const bool space = std::find(kSpaces.begin(), kSpaces.end(), c) != kSpaces.end();
        const bool whitespace =
                std::find(kWhitespaces.begin(), kWhitespaces.end(), c) != kWhitespaces.end();
        const bool isSpace = SkUnicodeHardCodedCharProperties::IsSpace(c);
        const bool isWhitespace = SkUnicodeHardCodedCharProperties::IsWhitespace(c);
        if (isSpace != space || isWhitespace != whitespace) {
            ERRORF(reporter,
                   "U+%04X: IsSpace %d (expected %d), IsWhitespace %d (expected %d)",
                   (unsigned)c,
                   isSpace,
                   space,
                   isWhitespace,
                   whitespace);
            return;
        }
    }
}

bool hasWordFlag(SkUnicode::CodeUnitFlags flags) {
    return (flags & SkUnicode::kWordBreak) == SkUnicode::kWordBreak;
}

// On Windows libgrapheme produces different results
DEF_TEST_ICU_UNICODES(SkUnicode_GetBidiRegionsLTR, reporter) {
    if (!unicode) {
        return;
    }
    SkString text("1 22 333 4444 55555 666666 7777777");
    std::vector<SkUnicode::BidiRegion> results;
    auto result = unicode->getBidiRegions(text.data(),
                                          text.size(),
                                          SkUnicode::TextDirection::kLTR,
                                          &results);
    REPORTER_ASSERT(reporter, result);
    REPORTER_ASSERT(reporter, results.size() == 1);
    REPORTER_ASSERT(reporter, results[0].start == 0 &&
                              results[0].end == text.size() &&
                              results[0].level == 0);
}

DEF_TEST_ICU_UNICODES(SkUnicode_GetBidiRegionsRTL, reporter) {
    if (!unicode) {
        return;
    }
    SkString text("الهيمنة على العالم عبارة قبيحة ، أفضل أن أسميها تحسين العالم.");
    std::vector<SkUnicode::BidiRegion> results;
    auto result = unicode->getBidiRegions(text.data(),
                                          text.size(),
                                          SkUnicode::TextDirection::kRTL,
                                          &results);
    REPORTER_ASSERT(reporter, result);
    REPORTER_ASSERT(reporter, results.size() == 1);
    REPORTER_ASSERT(reporter, results[0].start == 0 &&
                              results[0].end == text.size() &&
                              results[0].level == 1);
}

DEF_TEST_ICU_UNICODES(SkUnicode_GetBidiRegionsMix1, reporter) {
    if (!unicode) {
        return;
    }
    // Spaces become Arabic (RTL) but numbers remain English (LTR)
    SkString text("1 22 333 4444 55555 666666 7777777");
    std::vector<SkUnicode::BidiRegion> expected = {
        {0, 1, 2},
        {1, 2, 1},
        {2, 4, 2},
        {4, 5, 1},
        {5, 8, 2},
        {8, 9, 1},
        {9, 13, 2},
        {13, 14, 1},
        {14, 19, 2},
        {19, 20, 1},
        {20, 26, 2},
        {26, 27, 1},
        {27, 34, 2},
    };
    std::vector<SkUnicode::BidiRegion> results;
    auto result = unicode->getBidiRegions(text.data(),
                                          text.size(),
                                          SkUnicode::TextDirection::kRTL,
                                          &results);
    REPORTER_ASSERT(reporter, result);
    REPORTER_ASSERT(reporter, results.size() == expected.size());
    for (auto i = 0ul; i < results.size(); ++i) {
      REPORTER_ASSERT(reporter, results[i].start == expected[i].start &&
                                results[i].end == expected[i].end &&
                                results[i].level == expected[i].level);
    }
}

DEF_TEST_ICU_UNICODES(SkUnicode_GetBidiRegionsMix2, reporter) {
    if (!unicode) {
      return;
    }
    // Few Russian/English words (ЛТР) in the mix
    SkString text("World ЛТР Domination هي عبارة قبيحة ، أفضل أن أسميها World ЛТР Optimization.");
    std::vector<SkUnicode::BidiRegion> expected = {
        { 0, 24, 0},
        { 24, 80, 1},
        { 80, 107, 0},
    };
    std::vector<SkUnicode::BidiRegion> results;
    auto result = unicode->getBidiRegions(text.data(),
                                          text.size(),
                                          SkUnicode::TextDirection::kLTR,
                                          &results);
    REPORTER_ASSERT(reporter, result);
    REPORTER_ASSERT(reporter, results.size() == expected.size());
    for (auto i = 0ul; i < results.size(); ++i) {
        REPORTER_ASSERT(reporter, results[i].start == expected[i].start &&
                                  results[i].end == expected[i].end &&
                                  results[i].level == expected[i].level);
    }
}

// Currently, libgrapheme uses different default rules and produces slightly
// different results; it does not matter for text shaping
DEF_TEST_ICU_UNICODES(SkUnicode_ToUpper, reporter) {
    if (!unicode) {
        return;
    }
    SkString lower("abcdefghijklmnopqrstuvwxyz");
    SkString upper("ABCDEFGHIJKLMNOPQRSTUVWXYZ");
    auto icu_result1 = unicode->toUpper(lower);
    REPORTER_ASSERT(reporter, icu_result1.equals(upper));
    auto icu_result2 = unicode->toUpper(upper);
    REPORTER_ASSERT(reporter, icu_result2.equals(upper));
}

DEF_TEST_ICU_UNICODES(SkUnicode_ComputeCodeUnitFlags, reporter) {
    if (!unicode) {
        return;
    }
    //SkString text("World domination is such an ugly phrase - I prefer to call it world optimisation");
    SkString text("1\n22 333 4444 55555 666666 7777777");
    // 4 8 13 19 24
    TArray<SkUnicode::CodeUnitFlags> results;
    auto result = unicode->computeCodeUnitFlags(text.data(),
                                                text.size(),
                                                /*replaceTabs=*/true,
                                                &results);
    REPORTER_ASSERT(reporter, result);
    REPORTER_ASSERT(reporter, results.size() == SkToS16(text.size() + 1));
    for (auto i = 0; i < results.size(); ++i) {
        auto flags = results[i];
        auto expected = SkUnicode::CodeUnitFlags::kGraphemeStart;
        if (i == 1) {
            expected |= SkUnicode::CodeUnitFlags::kControl;
        }
        if (i == 2) {
            expected |= SkUnicode::CodeUnitFlags::kHardLineBreakBefore;
        }
        if (i == 1 || i == 4 || i == 8 || i == 13 || i == 19 || i == 26) {
            expected |= SkUnicode::CodeUnitFlags::kPartOfWhiteSpaceBreak;
            expected |= SkUnicode::CodeUnitFlags::kPartOfIntraWordBreak;
        }
        if (i == 0 || i == 2 || i == 5 || i == 9 || i == 14 || i == 20
                                                 || i == 27 || i == 34) {
            expected |= SkUnicode::CodeUnitFlags::kSoftLineBreakBefore;
        }
        REPORTER_ASSERT(reporter, flags == expected);
    }
}

#if defined(SK_UNICODE_ICU_IMPLEMENTATION)
DEF_TEST(SkUnicode_ICU_ComputeCodeUnitFlagsMultiByte, reporter) {
    auto icu = SkUnicodes::ICU::Make();
    // Windows test bots do not ship icudtl.dat, so ICU cannot load there
#if !defined(SK_BUILD_FOR_WIN)
    REPORTER_ASSERT(reporter, icu);
#endif
    if (!icu) {
        return;
    }
    // Every UTF-8 code unit of a code point gets the code point flags.
    // a U+4E2D U+3000 U+0085 U+20000 U+1D173 \t
    SkString text("a\xE4\xB8\xAD\xE3\x80\x80\xC2\x85\xF0\xA0\x80\x80\xF0\x9D\x85\xB3\t");
    constexpr auto kWhiteSpace =
            SkUnicode::kPartOfWhiteSpaceBreak | SkUnicode::kPartOfIntraWordBreak;
    struct {
        int start, end;
        SkUnicode::CodeUnitFlags flags;
    } expected[] = {
        { 0,  1, SkUnicode::kNoCodeUnitFlag},
        { 1,  4, SkUnicode::kIdeographic},
        { 4,  7, kWhiteSpace},
        { 7,  9, SkUnicode::kPartOfIntraWordBreak | SkUnicode::kControl},
        { 9, 13, SkUnicode::kIdeographic},
        {13, 17, SkUnicode::kControl},
        {17, 18, kWhiteSpace | SkUnicode::kTabulation},  // replaced with a space
    };
    constexpr auto kMask = kWhiteSpace | SkUnicode::kControl | SkUnicode::kIdeographic |
                           SkUnicode::kTabulation;
    TArray<SkUnicode::CodeUnitFlags, true> results;
    REPORTER_ASSERT(reporter, icu->computeCodeUnitFlags(text.data(), text.size(),
                                                        /*replaceTabs=*/true, &results));
    REPORTER_ASSERT(reporter, results.size() == SkToInt(text.size() + 1));
    for (auto& e : expected) {
        for (int i = e.start; i < e.end; ++i) {
            REPORTER_ASSERT(reporter, (results[i] & kMask) == e.flags,
                            "code unit %d: %x != %x", i, (unsigned)(results[i] & kMask),
                            (unsigned)e.flags);
        }
    }
}

DEF_TEST(SkUnicode_ICU_ComputeCodeUnitFlagsSurrogatePair, reporter) {
    auto icu = SkUnicodes::ICU::Make();
    // Windows test bots do not ship icudtl.dat, so ICU cannot load there
#if !defined(SK_BUILD_FOR_WIN)
    REPORTER_ASSERT(reporter, icu);
#endif
    if (!icu) {
        return;
    }
    // Both UTF-16 code units of a surrogate pair get the code point flags.
    // a U+1D173 b
    char16_t text[] = {u'a', 0xD834, 0xDD73, u'b'};
    constexpr int kUnits = std::size(text);
    constexpr auto kMask = SkUnicode::kPartOfIntraWordBreak | SkUnicode::kPartOfWhiteSpaceBreak |
                           SkUnicode::kControl;
    TArray<SkUnicode::CodeUnitFlags, true> results;
    REPORTER_ASSERT(reporter, icu->computeCodeUnitFlags(text, kUnits, false, &results));
    REPORTER_ASSERT(reporter, results.size() == kUnits + 1);
    for (int i = 1; i <= 2; ++i) {
        REPORTER_ASSERT(reporter, (results[i] & kMask) == SkUnicode::kControl,
                        "code unit %d: %x", i, (unsigned)(results[i] & kMask));
    }
}

DEF_TEST(SkUnicode_ICU_ComputeCodeUnitFlagsAscii, reporter) {
    auto icu = SkUnicodes::ICU::Make();
    // Windows test bots do not ship icudtl.dat, so ICU cannot load there
#if !defined(SK_BUILD_FOR_WIN)
    REPORTER_ASSERT(reporter, icu);
#endif
    if (!icu) {
        return;
    }
    // The UTF-8 flags of each ASCII character agree with the ICU property queries.
    constexpr auto kMask = SkUnicode::kPartOfIntraWordBreak | SkUnicode::kPartOfWhiteSpaceBreak |
                           SkUnicode::kControl | SkUnicode::kIdeographic;
    for (SkUnichar c = 0; c < 128; ++c) {
        SkUnicode::CodeUnitFlags expected = SkUnicode::kNoCodeUnitFlag;
        if (icu->isSpace(c)) {
            expected |= SkUnicode::kPartOfIntraWordBreak;
        }
        if (icu->isWhitespace(c)) {
            expected |= SkUnicode::kPartOfWhiteSpaceBreak;
        }
        if (icu->isControl(c)) {
            expected |= SkUnicode::kControl;
        }
        if (icu->isIdeographic(c)) {
            expected |= SkUnicode::kIdeographic;
        }
        TArray<SkUnicode::CodeUnitFlags, true> results;
        char utf8[] = {(char)c};
        REPORTER_ASSERT(reporter, icu->computeCodeUnitFlags(utf8, 1, false, &results));
        REPORTER_ASSERT(reporter, (results[0] & kMask) == expected,
                        "utf8 %d: %x != %x", c, (unsigned)(results[0] & kMask), (unsigned)expected);
    }
}
#endif

DEF_TEST_UNICODES(SkUnicode_ReorderVisual, reporter) {
    if (!unicode) {
        return;
    }
    auto reorder = [&](std::vector<SkUnicode::BidiLevel> levels,
                       std::vector<int32_t> expected) {
            std::vector<int32_t> logicalOrder(levels.size());
            unicode->reorderVisual(levels.data(), levels.size(), logicalOrder.data());
            for (auto i = 0ul; i < levels.size(); ++i) {
                REPORTER_ASSERT(reporter, expected[i] == logicalOrder[i]);
            }
        };
    reorder({}, {});
    reorder({0}, {0});
    reorder({1}, {0});
    reorder({0, 1, 0, 1}, {0, 1, 2, 3});
}

[[maybe_unused]] static void SkUnicode_Emoji(SkUnicode* icu, skiatest::Reporter* reporter) {
    std::u32string emojis(U"😄😁😆😅😂🤣");
    std::u32string not_emojis(U"満毎行昼本可");
    for (auto e : emojis) {
        REPORTER_ASSERT(reporter, icu->isEmoji(e));
    }
    for (auto n: not_emojis) {
        REPORTER_ASSERT(reporter, !icu->isEmoji(n));
    }
}

#ifdef SK_UNICODE_ICU_IMPLEMENTATION
UNIX_ONLY_TEST(SkUnicode_Compiled_Emoji, reporter) {
    auto icu = SkUnicodes::ICU::Make();
    if (!icu) {
        REPORTER_ASSERT(reporter, icu);
        return;
    }
    SkUnicode_Emoji(icu.get(), reporter);
}
#endif

#ifdef SK_UNICODE_ICU4X_IMPLEMENTATION
UNIX_ONLY_TEST(SkUnicode_ICU4X_Emoji, reporter) {
    auto icu = SkUnicodes::ICU4X::Make();
    if (!icu) {
        REPORTER_ASSERT(reporter, icu);
        return;
    }
    SkUnicode_Emoji(icu.get(), reporter);
}
#endif

#ifdef SK_UNICODE_APPLE_IMPLEMENTATION
DEF_TEST(SkUnicode_Apple_Emoji, reporter) {
    auto apple = SkUnicodes::Apple::Make();
    if (!apple) {
        REPORTER_ASSERT(reporter, apple);
        return;
    }
    SkUnicode_Emoji(apple.get(), reporter);
}
#endif

[[maybe_unused]] static void SkUnicode_Ideographic(SkUnicode* icu, skiatest::Reporter* reporter) {
    std::u32string ideographic(U"満毎行昼本可");
    std::u32string not_ideographic(U"😄😁😆😅😂🤣");
    for (auto i : ideographic) {
        REPORTER_ASSERT(reporter, icu->isIdeographic(i));
    }
    for (auto n: not_ideographic) {
        REPORTER_ASSERT(reporter, !icu->isIdeographic(n));
    }
}

#ifdef SK_UNICODE_ICU_IMPLEMENTATION
UNIX_ONLY_TEST(SkUnicode_Compiled_Ideographic, reporter) {
    auto icu = SkUnicodes::ICU::Make();
    if (!icu) {
        REPORTER_ASSERT(reporter, icu);
        return;
    }
    SkUnicode_Ideographic(icu.get(), reporter);
}
#endif

#ifdef SK_UNICODE_ICU4X_IMPLEMENTATION
UNIX_ONLY_TEST(SkUnicode_ICU4X_Ideographic, reporter) {
    auto icu = SkUnicodes::ICU4X::Make();
    if (!icu) {
        REPORTER_ASSERT(reporter, icu);
        return;
    }
    SkUnicode_Ideographic(icu.get(), reporter);
}
#endif

#ifdef SK_UNICODE_APPLE_IMPLEMENTATION
DEF_TEST(SkUnicode_Apple_Ideographic, reporter) {
    auto apple = SkUnicodes::Apple::Make();
    if (!apple) {
        REPORTER_ASSERT(reporter, apple);
        return;
    }
    SkUnicode_Ideographic(apple.get(), reporter);
}

// Returns every boundary of the given type in text, or none if setText fails. A template over
// the code unit type, as the same text goes through the UTF-8 and the UTF-16 setText overloads
template <typename CharT>
static std::vector<SkBreakIterator::Position> collect_break_positions(
        SkUnicode* unicode, SkUnicode::BreakType type, const std::basic_string<CharT>& text) {
    std::vector<SkBreakIterator::Position> breaks;
    auto iter = unicode->makeBreakIterator(type);
    if (!iter || !iter->setText(text.data(), SkToInt(text.size()))) {
        return breaks;
    }
    for (auto pos = iter->first(); !iter->isDone(); pos = iter->next()) {
        breaks.push_back(pos);
    }
    return breaks;
}

// U+FEFF at offset 0 is a ZWNBSP (GCB=Control, LB=WJ), not a byte order mark to strip, so it
// owns its own code units in every UTF-8 and UTF-16 boundary result
DEF_TEST(SkUnicode_Apple_LeadingZwnbsp, reporter) {
    auto apple = SkUnicodes::Apple::Make();
    if (!apple) {
        REPORTER_ASSERT(reporter, apple);
        return;
    }
    using Positions = std::vector<SkBreakIterator::Position>;
    const std::string utf8("\uFEFFab\u0301c");
    const std::u16string utf16(u"\uFEFFab\u0301c");
    REPORTER_ASSERT(reporter,
                    collect_break_positions(apple.get(), SkUnicode::BreakType::kGraphemes, utf8) ==
                            Positions({0, 3, 4, 7, 8}));
    REPORTER_ASSERT(reporter,
                    collect_break_positions(apple.get(), SkUnicode::BreakType::kGraphemes, utf16) ==
                            Positions({0, 1, 2, 4, 5}));

    TArray<SkUnicode::CodeUnitFlags, true> flags;
    std::string mutableUtf8 = utf8;
    REPORTER_ASSERT(reporter,
                    apple->computeCodeUnitFlags(
                            mutableUtf8.data(), SkToInt(mutableUtf8.size()), false, &flags));
    REPORTER_ASSERT(reporter,
                    flags.size() == SkToInt(utf8.size() + 1),
                    "got %d flags, expected %zu",
                    flags.size(),
                    utf8.size() + 1);
    for (int i = 0; i < flags.size(); ++i) {
        const bool start = i == 0 || i == 3 || i == 4 || i == 7 || i == 8;
        REPORTER_ASSERT(
                reporter, SkToBool(flags[i] & SkUnicode::kGraphemeStart) == start, "index %d", i);
    }

    REPORTER_ASSERT(reporter, apple->toUpper(SkString("\uFEFFabc")).equals("\uFEFFABC"));
}

// Ill-formed UTF-8 is rejected the same way with and without a leading U+FEFF
DEF_TEST(SkUnicode_Apple_LeadingZwnbspIllFormed, reporter) {
    auto apple = SkUnicodes::Apple::Make();
    if (!apple) {
        REPORTER_ASSERT(reporter, apple);
        return;
    }
    const char* const illFormed[] = {"\xED\xA0\x80", "\xE0\x80\x80", "\xC0\x80", "\xFF"};
    for (const char* text : illFormed) {
        const std::string plain(text);
        const std::string withBom = "\xEF\xBB\xBF" + plain;
        auto plainIter = apple->makeBreakIterator(SkUnicode::BreakType::kGraphemes);
        auto bomIter = apple->makeBreakIterator(SkUnicode::BreakType::kGraphemes);
        if (!plainIter || !bomIter) {
            REPORTER_ASSERT(reporter, plainIter && bomIter);
            return;
        }
        REPORTER_ASSERT(reporter, !plainIter->setText(plain.data(), SkToInt(plain.size())));
        REPORTER_ASSERT(reporter, !bomIter->setText(withBom.data(), SkToInt(withBom.size())));
        std::vector<SkUnicode::Position> words;
        const int withBomSize = SkToInt(withBom.size());
        REPORTER_ASSERT(reporter, !apple->getUtf8Words(withBom.data(), withBomSize, "en", &words));
    }
}

// Compares break or word positions and reports only the first difference, as one shifted break
// would otherwise fail every position after it
template <typename T>
static void check_positions(skiatest::Reporter* reporter,
                            const std::vector<T>& actual,
                            const std::vector<T>& expected) {
    REPORTER_ASSERT(reporter,
                    actual.size() == expected.size(),
                    "got %zu positions, expected %zu",
                    actual.size(),
                    expected.size());
    auto [a, e] = std::mismatch(actual.begin(), actual.end(), expected.begin(), expected.end());
    REPORTER_ASSERT(reporter,
                    a == actual.end() || e == expected.end(),
                    "position %td: got %lld, expected %lld",
                    a - actual.begin(),
                    static_cast<long long>(*a),
                    static_cast<long long>(*e));
}

// Cluster starts and the end offset of a fresh CFStringGetRangeOfComposedCharactersAtIndex walk
// over text, in UTF-16 units
static std::vector<SkBreakIterator::Position> fresh_composed_breaks(const std::u16string& text) {
    SkUniqueCFRef<CFStringRef> str(
            CFStringCreateWithCharacters(kCFAllocatorDefault,
                                         reinterpret_cast<const UniChar*>(text.data()),
                                         SkToInt(text.size())));
    SkASSERT_RELEASE(str);
    std::vector<SkBreakIterator::Position> breaks;
    for (CFIndex i = 0; i < CFStringGetLength(str.get());) {
        breaks.push_back(SkToInt(i));
        const CFRange r = CFStringGetRangeOfComposedCharactersAtIndex(str.get(), i);
        i = std::max(i + 1, r.location + r.length);
    }
    breaks.push_back(SkToInt(text.size()));
    return breaks;
}

// Grapheme breaks match CFStringGetRangeOfComposedCharactersAtIndex for every BMP code unit after
// a standalone base, so no table edit can make a joiner standalone unnoticed. Hangul bases cover
// the jamo that join only to Hangul
DEF_TEST(SkUnicode_Apple_GraphemeFastPathMatchesComposedRanges, reporter) {
    auto apple = SkUnicodes::Apple::Make();
    if (!apple) {
        REPORTER_ASSERT(reporter, apple);
        return;
    }
    for (char16_t base : {u'a', u'\uAC00'}) {
        std::u16string text;
        for (char32_t unit = 1; unit <= 0xFFFF; ++unit) {
            // U+F860..U+F86F are Apple transcoding hints that group the next units; per-cluster CF
            // queries split them differently from a fresh walk, with or without the fast path
            const bool appleHint = unit >= 0xF860 && unit <= 0xF86F;
            if ((unit < 0xD800 || unit > 0xDFFF) && !appleHint) {
                text += base;
                text += static_cast<char16_t>(unit);
            }
        }
        text += base;
        skiatest::ReporterContext context(reporter, SkStringPrintf("base U+%04X", base));
        check_positions(
                reporter,
                collect_break_positions(apple.get(), SkUnicode::BreakType::kGraphemes, text),
                fresh_composed_breaks(text));
    }
}

// Grapheme breaks match a fresh CF walk for ordered pairs of code units within one script block,
// where an OS that joins two letters of one script (Devanagari, Thai, Arabic) has no Latin or
// Hangul base in between. Blocks over 256 units are sampled evenly
DEF_TEST(SkUnicode_Apple_GraphemeFastPathSameScriptPairs, reporter) {
    auto apple = SkUnicodes::Apple::Make();
    if (!apple) {
        REPORTER_ASSERT(reporter, apple);
        return;
    }
    // Printable Basic Latin skips CR LF, which SkUnicode coalesces and a fresh CF walk splits
    static constexpr auto kBlocks = std::to_array<std::pair<char16_t, char16_t>>({
            {0x0020, 0x007E}, {0x00A0, 0x024F}, {0x0250, 0x036F}, {0x0370, 0x03FF},
            {0x0400, 0x052F}, {0x0590, 0x05FF}, {0x0600, 0x06FF}, {0x0900, 0x097F},
            {0x0E00, 0x0E7F}, {0x1100, 0x11FF}, {0x3000, 0x30FF}, {0x3400, 0x4DBF},
            {0x4E00, 0x9FFF}, {0xAC00, 0xD7A3}, {0xFF00, 0xFFEF},
    });
    for (const auto& [first, last] : kBlocks) {
        const int step = (last - first + 256) / 256;
        std::u16string sample;
        for (int unit = first; unit <= last; unit += step) {
            sample += static_cast<char16_t>(unit);
        }
        std::u16string text;
        for (char16_t lead : sample) {
            for (char16_t trail : sample) {
                text += lead;
                text += trail;
            }
        }
        skiatest::ReporterContext context(reporter,
                                          SkStringPrintf("block U+%04X..U+%04X", first, last));
        check_positions(
                reporter,
                collect_break_positions(apple.get(), SkUnicode::BreakType::kGraphemes, text),
                fresh_composed_breaks(text));
    }
}

// Token ranges of a fresh default-locale CFStringTokenizer over text, in UTF-16 units
static std::vector<CFRange> fresh_tokens(const std::u16string& text, CFOptionFlags unit) {
    SkUniqueCFRef<CFStringRef> str(
            CFStringCreateWithCharacters(kCFAllocatorDefault,
                                         reinterpret_cast<const UniChar*>(text.data()),
                                         SkToInt(text.size())));
    SkASSERT_RELEASE(str);
    SkUniqueCFRef<CFStringTokenizerRef> tokenizer(CFStringTokenizerCreate(
            kCFAllocatorDefault, str.get(), CFRangeMake(0, SkToInt(text.size())), unit, nullptr));
    SkASSERT_RELEASE(tokenizer);
    std::vector<CFRange> tokens;
    while (CFStringTokenizerAdvanceToNextToken(tokenizer.get()) != kCFStringTokenizerTokenNone) {
        tokens.push_back(CFStringTokenizerGetCurrentTokenRange(tokenizer.get()));
    }
    return tokens;
}

// Break iterator positions for the given token boundaries: 0, the boundaries, then the text end
static std::vector<SkBreakIterator::Position> bracketed(const std::vector<CFIndex>& bounds,
                                                        size_t len16) {
    std::vector<SkBreakIterator::Position> breaks = {0};
    for (CFIndex bound : bounds) {
        if (bound > breaks.back()) {
            breaks.push_back(SkToInt(bound));
        }
    }
    if (SkToInt(len16) > breaks.back()) {
        breaks.push_back(SkToInt(len16));
    }
    return breaks;
}

// Default-locale tokenizers are pooled per unit across calls: one that tokenized another script
// before must give the same words, line breaks and sentences as a fresh CFStringTokenizer
DEF_TEST(SkUnicode_Apple_PooledTokenizerMatchesFresh, reporter) {
    auto apple = SkUnicodes::Apple::Make();
    if (!apple) {
        REPORTER_ASSERT(reporter, apple);
        return;
    }
    const std::u16string texts[] = {
            u"hello world, again. And more!",
            u"\u3053\u308C\u306F\u65E5\u672C\u8A9E\u306E\u6587\u7AE0\u3067\u3059\u3002",
            u"\u6211\u4EEC\u4ECA\u5929\u53BB\u516C\u56ED\u6563\u6B65\u3002",
            u"\u0E2A\u0E27\u0E31\u0E2A\u0E14\u0E35\u0E04\u0E23"
            u"\u0E31\u0E1A\u0E27\u0E31\u0E19\u0E19\u0E35\u0E49",
            u"\u1781\u17D2\u1789\u17BB\u17C6\u179F\u17D2\u179A\u179B\u17B6\u1789\u17CB",
    };
    struct Expected {
        std::vector<SkUnicode::Position> words;
        std::vector<SkBreakIterator::Position> lines;
        std::vector<SkBreakIterator::Position> sentences;
    };
    std::vector<Expected> fresh;
    for (const std::u16string& text : texts) {
        Expected expected;
        std::vector<CFIndex> starts, ends;
        for (CFRange r : fresh_tokens(text, kCFStringTokenizerUnitWordBoundary)) {
            expected.words.push_back(SkToInt(r.location));
        }
        expected.words.push_back(SkToInt(text.size()));
        for (CFRange r : fresh_tokens(text, kCFStringTokenizerUnitLineBreak)) {
            ends.push_back(r.location + r.length);
        }
        expected.lines = bracketed(ends, text.size());
        for (CFRange r : fresh_tokens(text, kCFStringTokenizerUnitSentence)) {
            starts.push_back(r.location);
        }
        expected.sentences = bracketed(starts, text.size());
        fresh.push_back(std::move(expected));
    }

    // Each call of the second text normally reuses the tokenizer the same call of the first text
    // returned to the pool for that unit; the pool is process-wide, so parallel tests may
    // interleave, and every path must still match a fresh tokenizer
    const int count = SkToInt(std::size(texts));
    for (int first = 0; first < count; ++first) {
        for (int second = 0; second < count; ++second) {
            for (int index : {first, second}) {
                skiatest::ReporterContext context(
                        reporter,
                        SkStringPrintf("text %d (pair %d then %d)", index, first, second));
                const std::u16string& text = texts[index];
                const SkString utf8 = SkUnicode::convertUtf16ToUtf8(text);
                std::vector<SkUnicode::Position> words;
                REPORTER_ASSERT(
                        reporter,
                        apple->getWords(utf8.c_str(), SkToInt(utf8.size()), nullptr, &words));
                check_positions(reporter, words, fresh[index].words);
                check_positions(
                        reporter,
                        collect_break_positions(apple.get(), SkUnicode::BreakType::kLines, text),
                        fresh[index].lines);
                check_positions(reporter,
                                collect_break_positions(
                                        apple.get(), SkUnicode::BreakType::kSentences, text),
                                fresh[index].sentences);
            }
        }
    }
}
#endif

#if defined(SK_UNICODE_APPLE_IMPLEMENTATION) && defined(SK_UNICODE_ICU_IMPLEMENTATION)
// Apple and ICU must agree on every boundary when U+FEFF starts the text, repeats, sits in the
// middle, or is the only character
DEF_TEST(SkUnicode_Apple_LeadingZwnbspMatchesICU, reporter) {
    auto apple = SkUnicodes::Apple::Make();
    auto icu = SkUnicodes::ICU::Make();
    if (!apple || !icu) {
        REPORTER_ASSERT(reporter, apple);
        REPORTER_ASSERT(reporter, icu);
        return;
    }
    struct Sample {
        const char* fUtf8;
        const char16_t* fUtf16;
    };
    const Sample samples[] = {
            {"\uFEFFab\u0301c", u"\uFEFFab\u0301c"},
            {"\uFEFF\uFEFFa", u"\uFEFF\uFEFFa"},
            {"a\uFEFFb", u"a\uFEFFb"},
            {"\uFEFF", u"\uFEFF"},
            {"\uFEFFhello world", u"\uFEFFhello world"},
    };
    const SkUnicode::BreakType kTypes[] = {SkUnicode::BreakType::kGraphemes,
                                           SkUnicode::BreakType::kWords,
                                           SkUnicode::BreakType::kLines};
    for (size_t s = 0; s < std::size(samples); ++s) {
        const std::string utf8(samples[s].fUtf8);
        const std::u16string utf16(samples[s].fUtf16);
        for (auto type : kTypes) {
            REPORTER_ASSERT(reporter,
                            collect_break_positions(apple.get(), type, utf8) ==
                                    collect_break_positions(icu.get(), type, utf8),
                            "sample %zu UTF-8 break type %d",
                            s,
                            static_cast<int>(type));
            REPORTER_ASSERT(reporter,
                            collect_break_positions(apple.get(), type, utf16) ==
                                    collect_break_positions(icu.get(), type, utf16),
                            "sample %zu UTF-16 break type %d",
                            s,
                            static_cast<int>(type));
        }

        TArray<SkUnicode::CodeUnitFlags, true> appleFlags, icuFlags;
        std::string appleUtf8 = utf8, icuUtf8 = utf8;
        REPORTER_ASSERT(reporter,
                        apple->computeCodeUnitFlags(
                                appleUtf8.data(), SkToInt(appleUtf8.size()), false, &appleFlags));
        REPORTER_ASSERT(reporter,
                        icu->computeCodeUnitFlags(
                                icuUtf8.data(), SkToInt(icuUtf8.size()), false, &icuFlags));
        REPORTER_ASSERT(reporter, appleFlags == icuFlags, "sample %zu UTF-8 flags", s);

        std::u16string appleUtf16 = utf16, icuUtf16 = utf16;
        REPORTER_ASSERT(reporter,
                        apple->computeCodeUnitFlags(
                                appleUtf16.data(), SkToInt(appleUtf16.size()), false, &appleFlags));
        REPORTER_ASSERT(reporter,
                        icu->computeCodeUnitFlags(
                                icuUtf16.data(), SkToInt(icuUtf16.size()), false, &icuFlags));
        REPORTER_ASSERT(reporter, appleFlags == icuFlags, "sample %zu UTF-16 flags", s);

        std::vector<SkUnicode::Position> appleWords, icuWords;
        REPORTER_ASSERT(reporter,
                        apple->getUtf8Words(utf8.data(), SkToInt(utf8.size()), "en", &appleWords));
        REPORTER_ASSERT(reporter,
                        icu->getUtf8Words(utf8.data(), SkToInt(utf8.size()), "en", &icuWords));
        REPORTER_ASSERT(reporter, appleWords == icuWords, "sample %zu UTF-8 words", s);

        SkString text(utf8.data(), utf8.size());
        REPORTER_ASSERT(
                reporter, apple->toUpper(text).equals(icu->toUpper(text)), "sample %zu toUpper", s);
    }
}
#endif

// UAX #14 mandatory breaks (LF and BK) must set kHardLineBreakBefore after the break code point
// in every backend. U+2028/U+2029 are 3 UTF-8 code units, so a check of one byte misses them
DEF_TEST_UNICODES(SkUnicode_HardLineBreakAfterBK, reporter) {
    if (!unicode) {
        return;
    }
    const std::pair<const char*, std::string> kHardBreaks[] = {
            {"LF", "\n"}, {"VT", "\v"}, {"FF", "\f"}, {"LS", "\u2028"}, {"PS", "\u2029"}};
    // An empty tail puts the break at the end of the text, the last segment of the backend loop
    for (const std::string tail : {"cd", ""}) {
        for (const auto& [name, hardBreak] : kHardBreaks) {
            skiatest::ReporterContext context(reporter, name + (" + \"" + tail + "\""));
            std::string text = "ab" + hardBreak + tail;
            TArray<SkUnicode::CodeUnitFlags, true> flags;
            REPORTER_ASSERT(reporter,
                            unicode->computeCodeUnitFlags(text.data(), text.size(), false, &flags));
            REPORTER_ASSERT(reporter, flags.size() == SkToInt(text.size() + 1),
                            "got %d flags for %zu code units", flags.size(), text.size());
            const size_t breakEnd = 2 + hardBreak.size();
            for (size_t i = 0; i <= text.size(); ++i) {
                REPORTER_ASSERT(reporter,
                                SkUnicode::hasHardLineBreakFlag(flags[i]) == (i == breakEnd),
                                "index %zu, hard break ends at %zu", i, breakEnd);
            }
        }
    }
}

// Every UTF-8 code unit of a Default_Ignorable_Code_Point gets kDefaultIgnorable, so SkParagraph
// finds invisible format characters without decoding the text again
template <typename MakeFn>
[[maybe_unused]] static void check_default_ignorable_flags(skiatest::Reporter* reporter,
                                                           MakeFn&& make) {
    constexpr struct {
        SkUnichar fChar;
        bool fIgnorable;
    } kCases[] = {
            {0x200B, true},
            {0x200D, true},
            {0xFEFF, true},
            {0x00AD, true},
            {0xE0001, true},
            {'a', false},
            {' ', false},
            {0x0410, false},
    };
    std::string text;
    for (auto& c : kCases) {
        char utf8[SkUTF::kMaxBytesInUTF8Sequence];
        text.append(utf8, SkUTF::ToUTF8(c.fChar, utf8));
    }
    auto unicode = make(SkSpan<char>(text.data(), text.size()));
    if (!unicode) {
        return;
    }
    TArray<SkUnicode::CodeUnitFlags, true> results;
    REPORTER_ASSERT(reporter,
                    unicode->computeCodeUnitFlags(text.data(),
                                                  SkToInt(text.size()),
                                                  /*replaceTabs=*/false,
                                                  &results));
    REPORTER_ASSERT(reporter, results.size() == SkToInt(text.size() + 1));
    int start = 0;
    for (auto& c : kCases) {
        int end = start + SkToInt(SkUTF::ToUTF8(c.fChar));
        for (int i = start; i < end; ++i) {
            bool flagged = (results[i] & SkUnicode::kDefaultIgnorable) != 0;
            REPORTER_ASSERT(reporter,
                            flagged == c.fIgnorable,
                            "U+%04X code unit %d",
                            (unsigned)c.fChar,
                            i - start);
        }
        start = end;
    }
}

DEF_TEST_UNICODES(SkUnicode_ComputeCodeUnitFlagsDefaultIgnorable, reporter) {
    check_default_ignorable_flags(reporter, [&](SkSpan<char>) { return unicode; });
}

#if defined(SK_UNICODE_CLIENT_IMPLEMENTATION)
// The client backend has its own hard-coded property table, so it gets the same check
DEF_TEST(SkUnicode_Client_ComputeCodeUnitFlagsDefaultIgnorable, reporter) {
    check_default_ignorable_flags(
            reporter, [](SkSpan<char> text) { return SkUnicodes::Client::Make(text, {}, {}, {}); });
}
#endif

#if defined(SK_UNICODE_ICU_IMPLEMENTATION)
// The UTF-16 path decodes surrogate pairs, so a supplementary-plane ignorable flags both units
DEF_TEST(SkUnicode_ICU_ComputeCodeUnitFlagsDefaultIgnorableUtf16, reporter) {
    auto icu = SkUnicodes::ICU::Make();
    if (!icu) {
        return;
    }
    // U+200B U+FEFF U+E0001 a; the surrogate pair of U+E0001 is flagged on both code units
    char16_t text[] = {0x200B, 0xFEFF, 0xDB40, 0xDC01, u'a'};
    constexpr int kUnits = std::size(text);
    TArray<SkUnicode::CodeUnitFlags, true> results;
    REPORTER_ASSERT(reporter, icu->computeCodeUnitFlags(text, kUnits, false, &results));
    REPORTER_ASSERT(reporter, results.size() == kUnits + 1);
    for (int i = 0; i < kUnits; ++i) {
        bool flagged = (results[i] & SkUnicode::kDefaultIgnorable) != 0;
        REPORTER_ASSERT(reporter, flagged == (i < kUnits - 1), "code unit %d", i);
    }
}
#endif

// Checks the UAX #24 Script and General_Category Mn/Me contracts across BMP, SMP, unassigned,
// spacing-mark (Mc), and out-of-range code points
[[maybe_unused]] static void check_script_and_mark(SkUnicode* unicode,
                                                   skiatest::Reporter* reporter) {
    using Props = SkUnicode::SupportedProperties;
    const Props props = unicode->supportedProperties();
    REPORTER_ASSERT(reporter,
                    props == (Props::kScript | Props::kNonSpacingMark),
                    "supportedProperties %u",
                    static_cast<unsigned>(props));
    constexpr auto tag = [](const char s[5]) { return SkSetFourByteTag(s[0], s[1], s[2], s[3]); };
    struct ScriptCase {
        SkUnichar fCodePoint;
        SkFourByteTag fScript;
    };
    const ScriptCase kScriptCases[] = {
            {0x0000, tag("Zyyy")},    // U+0000 NULL
            {' ', tag("Zyyy")},       // Common
            {'A', tag("Latn")},       // Latin
            {0x0300, tag("Zinh")},    // Inherited combining grave accent
            {0x0378, tag("Zzzz")},    // Unassigned BMP
            {0x0410, tag("Cyrl")},    // Cyrillic
            {0x0627, tag("Arab")},    // Arabic
            {0x10D0, tag("Geor")},    // Georgian
            {0x4E2D, tag("Hani")},    // BMP Han
            {0x30000, tag("Hani")},   // CJK Extension G
#if !defined(SK_UNICODE_RUNTIME_ICU_AVAILABLE)
            // The OS ICU loaded at runtime may predate Unicode 15.1 and return 'Zzzz' here
            {0x2EBF0, tag("Hani")},   // CJK Extension I (Unicode 15.1)
            {0x323B0, tag("Hani")},   // CJK Extension J (Unicode 17.0)
#endif
            {0xE0080, tag("Zzzz")},   // Unassigned Plane 14
            {0xE0100, tag("Zinh")},   // Variation Selectors Supplement
            {0x10FFFF, tag("Zzzz")},  // Upper scalar boundary noncharacter
            {-1, tag("Zzzz")},        // Below U+0000
            {0x110000, tag("Zzzz")},  // Above U+10FFFF
    };
    for (const auto& c : kScriptCases) {
        REPORTER_ASSERT(reporter,
                        unicode->getScript(c.fCodePoint) == c.fScript,
                        "U+%04X: %08x != %08x",
                        static_cast<unsigned>(c.fCodePoint),
                        unicode->getScript(c.fCodePoint),
                        c.fScript);
    }

    const SkUnichar kMarks[] = {
            0x0300,   // Mn: Combining Grave Accent
            0x05B0,   // Mn: Hebrew Point Sheva
            0x0951,   // Mn: Devanagari Stress Sign Udatta
            0x20DD,   // Me: Combining Enclosing Circle
            0x20E0,   // Me: Combining Enclosing Circle Backslash
            0xFE0F,   // Mn: Variation Selector-16
            0xE0100,  // Mn: Variation Selector-17
            0xE01EF,  // Mn: Variation Selector-256
    };
    for (SkUnichar c : kMarks) {
        REPORTER_ASSERT(reporter,
                        unicode->isNonSpacingMark(c),
                        "U+%04X expected Mn/Me",
                        static_cast<unsigned>(c));
    }

    const SkUnichar kNonMarks[] = {
            'A',
            ' ',
            0x0000,
            0x0903,  // Mc: Devanagari Sign Visarga (spacing mark)
            0x093E,  // Mc: Devanagari Vowel Sign AA (spacing mark)
            0x200B,  // Cf: Zero Width Space
            -1,
            0x110000,
    };
    for (SkUnichar c : kNonMarks) {
        REPORTER_ASSERT(reporter,
                        !unicode->isNonSpacingMark(c),
                        "U+%04X expected non-Mn/Me",
                        static_cast<unsigned>(c));
    }
}

#if defined(SK_UNICODE_ICU_IMPLEMENTATION)
// ICU getScript and isNonSpacingMark return ISO 15924 tags and Mn/Me membership, clamping
// out-of-range inputs to 'Zzzz' and false
DEF_TEST(SkUnicode_Compiled_ScriptAndMark, reporter) {
    auto icu = SkUnicodes::ICU::Make();
    // Windows test bots do not ship icudtl.dat, so ICU cannot load there
#if !defined(SK_BUILD_FOR_WIN)
    REPORTER_ASSERT(reporter, icu);
#endif
    if (!icu) {
        return;
    }
    check_script_and_mark(icu.get(), reporter);
}
#endif

#if defined(SK_UNICODE_APPLE_IMPLEMENTATION)
// Generated UCD tables in SkUnicode_apple serve getScript and isNonSpacingMark on the Apple
// backend across BMP, Plane 2/3 CJK, Plane 14, and out-of-range sentinels
DEF_TEST(SkUnicode_Apple_ScriptAndMark, reporter) {
    auto apple = SkUnicodes::Apple::Make();
    REPORTER_ASSERT(reporter, apple);
    if (!apple) {
        return;
    }
    check_script_and_mark(apple.get(), reporter);
}
#endif

// Backends without Script or Mn/Me data report no supported properties, so callers can tell
// "unsupported" from 'Zzzz' and false answers
[[maybe_unused]] static void check_script_and_mark_unsupported(SkUnicode* unicode,
                                                               skiatest::Reporter* reporter) {
    const SkUnicode::SupportedProperties props = unicode->supportedProperties();
    REPORTER_ASSERT(reporter,
                    props == SkUnicode::SupportedProperties::kNone,
                    "supportedProperties %u",
                    static_cast<unsigned>(props));
    const SkFourByteTag script = unicode->getScript('A');
    REPORTER_ASSERT(reporter, script == SkSetFourByteTag('Z', 'z', 'z', 'z'), "got %08x", script);
    REPORTER_ASSERT(reporter, !unicode->isNonSpacingMark(0x0300));
}

#if defined(SK_UNICODE_CLIENT_IMPLEMENTATION)
// Client reports no Script or Mn/Me support and answers 'Zzzz' and false
DEF_TEST(SkUnicode_Client_ScriptAndMarkUnsupported, reporter) {
    char text[] = "A\xCC\x80";
    sk_sp<SkUnicode> client = SkUnicodes::Client::Make(SkSpan(text, 3), {}, {}, {});
    REPORTER_ASSERT(reporter, client != nullptr);
    if (client) {
        check_script_and_mark_unsupported(client.get(), reporter);
    }
}
#endif

#if defined(SK_UNICODE_LIBGRAPHEME_IMPLEMENTATION)
// Libgrapheme reports no Script or Mn/Me support and answers 'Zzzz' and false
DEF_TEST(SkUnicode_Libgrapheme_ScriptAndMarkUnsupported, reporter) {
    sk_sp<SkUnicode> libgrapheme = SkUnicodes::Libgrapheme::Make();
    REPORTER_ASSERT(reporter, libgrapheme != nullptr);
    if (libgrapheme) {
        check_script_and_mark_unsupported(libgrapheme.get(), reporter);
    }
}
#endif

#if defined(SK_UNICODE_ICU4X_IMPLEMENTATION)
// ICU4X reports no Script or Mn/Me support and answers 'Zzzz' and false
DEF_TEST(SkUnicode_ICU4X_ScriptAndMarkUnsupported, reporter) {
    sk_sp<SkUnicode> icu4x = SkUnicodes::ICU4X::Make();
    REPORTER_ASSERT(reporter, icu4x != nullptr);
    if (icu4x) {
        check_script_and_mark_unsupported(icu4x.get(), reporter);
    }
}
#endif

#if defined(SK_UNICODE_APPLE_IMPLEMENTATION) && defined(SK_UNICODE_ICU_IMPLEMENTATION)
// Generated UCD tables agree with ICU on getScript and isNonSpacingMark for every code point in
// U+0000..U+10FFFF and out-of-range sentinels. An ICU roll to a new Unicode version fails here
// until the tables are regenerated
DEF_TEST(SkUnicode_Apple_ScriptAndMarkMatchesICU, reporter) {
    auto apple = SkUnicodes::Apple::Make();
    auto icu = SkUnicodes::ICU::Make();
    REPORTER_ASSERT(reporter, apple && icu);
    if (!apple || !icu) {
        return;
    }
    int mismatches = 0;
    for (SkUnichar c = -2; c <= 0x110001; ++c) {
        const SkFourByteTag appleScript = apple->getScript(c);
        const SkFourByteTag icuScript = icu->getScript(c);
        if (appleScript != icuScript) {
            if (mismatches++ == 0) {
                ERRORF(reporter,
                       "getScript(0x%X): apple %08x != ICU %08x",
                       static_cast<unsigned>(c),
                       appleScript,
                       icuScript);
            }
        }
        const bool appleMark = apple->isNonSpacingMark(c);
        const bool icuMark = icu->isNonSpacingMark(c);
        if (appleMark != icuMark) {
            if (mismatches++ == 0) {
                ERRORF(reporter,
                       "isNonSpacingMark(0x%X): apple %d != ICU %d",
                       static_cast<unsigned>(c),
                       appleMark,
                       icuMark);
            }
        }
    }
    REPORTER_ASSERT(reporter,
                    mismatches == 0,
                    "%d code point mismatches; regenerate SkUnicode_apple_tables.h with "
                    "tools/unicode/generate_skunicode_tables.py for ICU's Unicode version",
                    mismatches);
}
#endif

#if defined(SK_UNICODE_ICU_IMPLEMENTATION)
// Joins the words of text with '|', or std::nullopt when ICU cannot segment it
static std::optional<std::string> join_words(SkUnicode* unicode, const char* bcp47,
                                             std::string_view text) {
    auto iter = unicode->makeBreakIterator(bcp47, SkUnicode::BreakType::kWords);
    if (!iter || !iter->setText(text.data(), SkToInt(text.size()))) {
        return std::nullopt;
    }
    std::string joined;
    SkBreakIterator::Position start = iter->first();
    for (auto end = iter->next(); !iter->isDone(); start = end, end = iter->next()) {
        if (!joined.empty()) {
            joined += '|';
        }
        joined.append(text.substr(start, end - start));
    }
    return joined;
}

// Text without spaces gets word boundaries from the dictionaries in the ICU data; a missing
// dictionary makes the whole run one word. Exact splits vary across ICU versions, so the test
// only checks whether the text splits at all
DEF_TEST(SkUnicode_ICU_DictionaryWordBreaks, reporter) {
    auto icu = SkUnicodes::ICU::Make();
    if (!icu) {
        return;
    }
#if defined(SK_ICU_DATA_WITHOUT_CJDICT)
    constexpr bool kHasCJDict = false;
#else
    constexpr bool kHasCJDict = true;
#endif
    constexpr struct {
        const char* bcp47;
        std::string_view text;
        bool hasDictionary;
    } kCases[] = {
            {"th", "ภาษาไทย", true},
            {"lo", "ພາສາລາວ", true},
            {"km", "កម្ពុជាជាប្រទេសមួយ", true},
            {"my", "မြန်မာစာ", true},
            // All kanji: the Android/iOS/WASM data break ja with word_ja.brk, which splits at
            // kanji/kana changes even without a dictionary
            {"ja", "日本語能力試験", kHasCJDict},
    };
    for (const auto& [bcp47, text, hasDictionary] : kCases) {
        skiatest::ReporterContext context(reporter, SkStringPrintf("%s", bcp47));
        std::optional<std::string> joined = join_words(icu.get(), bcp47, text);
        if (!joined) {
            ERRORF(reporter, "cannot segment the text");
            continue;
        }
        bool split = joined->find('|') != std::string::npos;
        REPORTER_ASSERT(reporter, split == hasDictionary, "got \"%s\", expected %s",
                        joined->c_str(), hasDictionary ? "several words" : "one word");
    }
}
#endif
