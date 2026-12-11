/*
 * Copyright 2010 The Android Open Source Project
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "tests/Test.h"

#ifdef SK_SUPPORT_PDF

#include "include/core/SkBlendMode.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkData.h"
#include "include/core/SkDocument.h"
#include "include/core/SkFont.h"
#include "include/core/SkFontStyle.h"
#include "include/core/SkFontTypes.h"
#include "include/core/SkImageFilter.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPath.h"
#include "include/core/SkPoint.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkScalar.h"
#include "include/core/SkShader.h"
#include "include/core/SkSpan.h"
#include "include/core/SkStream.h"
#include "include/core/SkString.h"
#include "include/core/SkTileMode.h"
#include "include/core/SkTypes.h"
#include "include/docs/SkPDFDocument.h"
#include "include/docs/SkPDFJpegHelpers.h"
#include "include/effects/SkGradient.h"
#include "include/effects/SkImageFilters.h"
#include "include/effects/SkPerlinNoiseShader.h"
#include "include/private/SkDebug.h"
#include "include/private/SkFloatingPoint.h"
#include "include/private/SkTArray.h"
#include "include/private/SkTo.h"
#include "include/utils/SkParsePath.h"
#include "src/core/SkCanvasPriv.h"
#include "src/core/SkImageFilterTypes.h"
#include "src/core/SkImageFilter_Base.h"
#include "src/core/SkRandom.h"
#include "src/pdf/SkClusterator.h"
#include "src/pdf/SkPDFDocumentPriv.h"
#include "src/pdf/SkPDFFont.h"
#include "src/pdf/SkPDFTypes.h"
#include "src/pdf/SkPDFUnion.h"
#include "src/pdf/SkPDFUtils.h"
#include "src/text/GlyphRun.h"
#include "src/utils/SkFloatToDecimal.h"
#include "tools/Resources.h"
#include "tools/ToolUtils.h"
#include "tools/fonts/FontToolUtils.h"

#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <utility>

class SkTypeface;

template <typename T>
static SkString emit_to_string(T& obj) {
    SkDynamicMemoryWStream buffer;
    obj.emitObject(&buffer);
    SkString tmp(buffer.bytesWritten());
    buffer.copyTo(tmp.data());
    return tmp;
}

static bool eq(const SkString& str, const char* strPtr, size_t len) {
    return len == str.size() && 0 == memcmp(str.c_str(), strPtr, len);
}

static void assert_eql(skiatest::Reporter* reporter,
                       const SkString& skString,
                       const char* str,
                       size_t len) {
    if (!eq(skString, str, len)) {
        REPORT_FAILURE(reporter, "", SkStringPrintf(
                "'%*s' != '%s'", (int)len, str, skString.c_str()));
    }
}

static void assert_eq(skiatest::Reporter* reporter,
                      const SkString& skString,
                      const char* str) {
    assert_eql(reporter, skString, str, strlen(str));
}


template <typename T>
static void assert_emit_eq(skiatest::Reporter* reporter,
                           T& object,
                           const char* string) {
    SkString result = emit_to_string(object);
    assert_eq(reporter, result, string);
}

// This test used to assert without the fix submitted for
// http://code.google.com/p/skia/issues/detail?id=1083.
// SKP files might have invalid glyph ids. This test ensures they are ignored,
// and there is no assert on input data in Debug mode.
static void test_issue1083() {
    SkDynamicMemoryWStream outStream;
    auto doc = SkPDF::MakeDocument(&outStream, SkPDF::JPEG::MetadataWithCallbacks());
    SkCanvas* canvas = doc->beginPage(100.0f, 100.0f);

    uint16_t glyphID = 65000;
    SkFont font = ToolUtils::DefaultFont();
    canvas->drawSimpleText(&glyphID, 2, SkTextEncoding::kGlyphID, 0, 0, font, SkPaint());

    doc->close();
}

static void assert_emit_eq_number(skiatest::Reporter* reporter, float number) {
    SkPDFUnion pdfUnion = SkPDFUnion::Scalar(number);
    SkString result = emit_to_string(pdfUnion);
    float value = static_cast<float>(std::atof(result.c_str()));
    if (value != number) {
        ERRORF(reporter, "%.9g != %s", number, result.c_str());
    }
}


static void TestPDFUnion(skiatest::Reporter* reporter) {
    SkPDFUnion boolTrue = SkPDFUnion::Bool(true);
    assert_emit_eq(reporter, boolTrue, "true");

    SkPDFUnion boolFalse = SkPDFUnion::Bool(false);
    assert_emit_eq(reporter, boolFalse, "false");

    SkPDFUnion int42 = SkPDFUnion::Int(42);
    assert_emit_eq(reporter, int42, "42");

    assert_emit_eq_number(reporter, SK_ScalarHalf);
    assert_emit_eq_number(reporter, 110999.75f);  // bigScalar
    assert_emit_eq_number(reporter, 50000000.1f);  // biggerScalar
    assert_emit_eq_number(reporter, 1.0f / 65536);  // smallScalar

    SkPDFUnion stringSimple = SkPDFUnion::TextString("test ) string ( foo");
    assert_emit_eq(reporter, stringSimple, "(test \\) string \\( foo)");

    SkString stringComplexInput("\ttest ) string ( foo");
    SkPDFUnion stringComplex = SkPDFUnion::TextString(stringComplexInput);
    assert_emit_eq(reporter, stringComplex, "(\\011test \\) string \\( foo)");

    SkString binaryStringInput("\1\2\3\4\5\6\7\10\11\12\13\14\15\16\17\20");
    SkPDFUnion binaryString = SkPDFUnion::ByteString(binaryStringInput);
    assert_emit_eq(reporter, binaryString, "<0102030405060708090A0B0C0D0E0F10>");

    SkString nameInput("Test name\twith#tab");
    SkPDFUnion name = SkPDFUnion::Name(nameInput);
    assert_emit_eq(reporter, name, "/Test#20name#09with#23tab");

    SkString nameInput2("A#/%()<>[]{}B");
    SkPDFUnion name2 = SkPDFUnion::Name(nameInput2);
    assert_emit_eq(reporter, name2, "/A#23#2F#25#28#29#3C#3E#5B#5D#7B#7DB");

    SkPDFUnion name3 = SkPDFUnion::Name("SimpleNameWithOnlyPrintableASCII");
    assert_emit_eq(reporter, name3, "/SimpleNameWithOnlyPrintableASCII");

    // Test that we correctly handle characters with the high-bit set.
    SkString highBitString("\xDE\xAD" "be\xEF");
    SkPDFUnion highBitName = SkPDFUnion::Name(highBitString);
    assert_emit_eq(reporter, highBitName, "/#DE#ADbe#EF");

    // https://bugs.skia.org/9508
    // https://crbug.com/494913
    // Trailing '\0' characters must be removed.
    const char nameInput4[] = "Test name with nil\0";
    SkPDFUnion name4 = SkPDFUnion::Name(SkString(nameInput4, strlen(nameInput4) + 1));
    assert_emit_eq(reporter, name4, "/Test#20name#20with#20nil");
}

static void TestPDFArray(skiatest::Reporter* reporter) {
    auto array = std::make_unique<SkPDFArray>();
    assert_emit_eq(reporter, *array, "[]");

    array->appendInt(42);
    assert_emit_eq(reporter, *array, "[42]");

    array->appendScalar(SK_ScalarHalf);
    assert_emit_eq(reporter, *array, "[42 .5]");

    array->appendInt(0);
    assert_emit_eq(reporter, *array, "[42 .5 0]");

    array->appendBool(true);
    assert_emit_eq(reporter, *array, "[42 .5 0 true]");

    array->appendName("ThisName");
    assert_emit_eq(reporter, *array, "[42 .5 0 true /ThisName]");

    array->appendName(SkString("AnotherName"));
    assert_emit_eq(reporter, *array, "[42 .5 0 true /ThisName /AnotherName]");

    array->appendTextString("This String");
    assert_emit_eq(reporter, *array,
                   "[42 .5 0 true /ThisName /AnotherName (This String)]");

    array->appendByteString(SkString("Another String"));
    assert_emit_eq(reporter, *array,
                   "[42 .5 0 true /ThisName /AnotherName (This String) "
                   "(Another String)]");

    auto innerArray = std::make_unique<SkPDFArray>();
    innerArray->appendInt(-1);
    array->appendObject(std::move(innerArray));
    assert_emit_eq(reporter, *array,
                   "[42 .5 0 true /ThisName /AnotherName (This String) "
                   "(Another String) [-1]]");
}

static void TestPDFDict(skiatest::Reporter* reporter) {
    auto dict = std::make_unique<SkPDFDict>();
    assert_emit_eq(reporter, *dict, "<<>>");

    dict->insertInt("n1", SkToSizeT(42));
    assert_emit_eq(reporter, *dict, "<</n1 42>>");

    dict = std::make_unique<SkPDFDict>();
    assert_emit_eq(reporter, *dict, "<<>>");

    dict->insertInt("n1", 42);
    assert_emit_eq(reporter, *dict, "<</n1 42>>");

    dict->insertScalar("n2", SK_ScalarHalf);

    SkString n3("n3");
    auto innerArray = std::make_unique<SkPDFArray>();
    innerArray->appendInt(-100);
    dict->insertObject(n3, std::move(innerArray));
    assert_emit_eq(reporter, *dict, "<</n1 42\n/n2 .5\n/n3 [-100]>>");

    dict = std::make_unique<SkPDFDict>();
    assert_emit_eq(reporter, *dict, "<<>>");

    dict->insertInt("n1", 24);
    assert_emit_eq(reporter, *dict, "<</n1 24>>");

    dict->insertInt("n2", SkToSizeT(99));
    assert_emit_eq(reporter, *dict, "<</n1 24\n/n2 99>>");

    dict->insertScalar("n3", SK_ScalarHalf);
    assert_emit_eq(reporter, *dict, "<</n1 24\n/n2 99\n/n3 .5>>");

    dict->insertName("n4", "AName");
    assert_emit_eq(reporter, *dict, "<</n1 24\n/n2 99\n/n3 .5\n/n4 /AName>>");

    dict->insertName("n5", SkString("AnotherName"));
    assert_emit_eq(reporter, *dict, "<</n1 24\n/n2 99\n/n3 .5\n/n4 /AName\n"
                   "/n5 /AnotherName>>");

    dict->insertTextString("n6", "A String");
    assert_emit_eq(reporter, *dict, "<</n1 24\n/n2 99\n/n3 .5\n/n4 /AName\n"
                   "/n5 /AnotherName\n/n6 (A String)>>");

    dict->insertByteString("n7", SkString("Another String"));
    assert_emit_eq(reporter, *dict, "<</n1 24\n/n2 99\n/n3 .5\n/n4 /AName\n"
                   "/n5 /AnotherName\n/n6 (A String)\n/n7 (Another String)>>");

    dict = std::make_unique<SkPDFDict>("DType");
    assert_emit_eq(reporter, *dict, "<</Type /DType>>");
}

DEF_TEST(SkPDF_Primitives, reporter) {
    TestPDFUnion(reporter);
    TestPDFArray(reporter);
    TestPDFDict(reporter);
    test_issue1083();
}

namespace {

class TestImageFilter : public SkImageFilter_Base {
public:
    TestImageFilter() : SkImageFilter_Base(nullptr, 0), fVisited(false) {}

    bool visited() const { return fVisited; }

private:
    Factory getFactory() const override {
        SK_ABORT("Does not participate in serialization");
        return nullptr;
    }
    const char* getTypeName() const override { return "TestImageFilter"; }

    skif::FilterResult onFilterImage(const skif::Context& ctx) const override {
        fVisited = true;
        return ctx.source();
    }

    skif::LayerSpace<SkIRect> onGetInputLayerBounds(
            const skif::Mapping& mapping,
            const skif::LayerSpace<SkIRect>& desiredOutput,
            std::optional<skif::LayerSpace<SkIRect>> contentBounds) const override {
        return desiredOutput;
    }

    std::optional<skif::LayerSpace<SkIRect>> onGetOutputLayerBounds(
            const skif::Mapping& mapping,
            std::optional<skif::LayerSpace<SkIRect>> contentBounds) const override {
        return contentBounds;
    }

    mutable bool fVisited;
};

}  // namespace

// Check that PDF rendering of image filters successfully falls back to
// CPU rasterization.
DEF_TEST(SkPDF_ImageFilter, reporter) {
    REQUIRE_PDF_DOCUMENT(SkPDF_ImageFilter, reporter);
    SkDynamicMemoryWStream stream;
    auto doc = SkPDF::MakeDocument(&stream, SkPDF::JPEG::MetadataWithCallbacks());
    SkCanvas* canvas = doc->beginPage(100.0f, 100.0f);

    sk_sp<TestImageFilter> filter(new TestImageFilter());

    // Filter just created; should be unvisited.
    REPORTER_ASSERT(reporter, !filter->visited());
    SkPaint paint;
    paint.setImageFilter(filter);
    canvas->drawRect(SkRect::MakeWH(100, 100), paint);
    doc->close();

    // Filter was used in rendering; should be visited.
    REPORTER_ASSERT(reporter, filter->visited());
}

// Check that PDF rendering of image filters successfully falls back to
// CPU rasterization.
DEF_TEST(SkPDF_FontCanEmbedTypeface, reporter) {
    SkNullWStream nullWStream;
    SkPDFDocument doc(&nullWStream, SkPDF::Metadata());

    const char resource[] = "fonts/Roboto2-Regular_NoEmbed.ttf";
    sk_sp<SkTypeface> noEmbedTypeface(ToolUtils::CreateTypefaceFromResource(resource));
    if (noEmbedTypeface) {
        REPORTER_ASSERT(reporter,
                        !SkPDFFont::CanEmbedTypeface(*noEmbedTypeface, &doc));
    }
    sk_sp<SkTypeface> portableTypeface(ToolUtils::DefaultTypeface());
    REPORTER_ASSERT(reporter,
                    SkPDFFont::CanEmbedTypeface(*portableTypeface, &doc));
}


// test to see that all finite scalars round trip via scanf().
static void check_pdf_scalar_serialization(
        skiatest::Reporter* reporter, float inputFloat) {
    char floatString[kMaximumSkFloatToDecimalLength];
    size_t len = SkFloatToDecimal(inputFloat, floatString);
    if (len >= sizeof(floatString)) {
        ERRORF(reporter, "string too long: %u", (unsigned)len);
        return;
    }
    if (floatString[len] != '\0' || strlen(floatString) != len) {
        ERRORF(reporter, "terminator misplaced.");
        return;  // The terminator is needed for sscanf().
    }
    if (reporter->verbose()) {
        SkDebugf("%15.9g = \"%s\"\n", inputFloat, floatString);
    }
    float roundTripFloat;
    if (1 != sscanf(floatString, "%f", &roundTripFloat)) {
        ERRORF(reporter, "unscannable result: %s", floatString);
        return;
    }
    if (SkIsFinite(inputFloat) && roundTripFloat != inputFloat) {
        ERRORF(reporter, "roundTripFloat (%.9g) != inputFloat (%.9g)",
               roundTripFloat, inputFloat);
    }
}

// Test SkPDFUtils::AppendScalar for accuracy.
DEF_TEST(SkPDF_Primitives_Scalar, reporter) {
    SkRandom random(0x5EED);
    int iterationCount = 512;
    while (iterationCount-- > 0) {
        union { uint32_t u; float f; };
        u = random.nextU();
        static_assert(sizeof(float) == sizeof(uint32_t), "");
        check_pdf_scalar_serialization(reporter, f);
    }
    float alwaysCheck[] = {
        0.0f, -0.0f, 1.0f, -1.0f, SK_ScalarPI, 0.1f, FLT_MIN, FLT_MAX,
        -FLT_MIN, -FLT_MAX, FLT_MIN / 16.0f, -FLT_MIN / 16.0f,
        SK_FloatNaN, SK_FloatInfinity, SK_FloatNegativeInfinity,
        -FLT_MIN / 8388608.0
    };
    for (float inputFloat: alwaysCheck) {
        check_pdf_scalar_serialization(reporter, inputFloat);
    }
}

// Test SkPDFUtils:: for accuracy.
DEF_TEST(SkPDF_Primitives_Color, reporter) {
    char buffer[5];
    for (int i = 0; i < 256; ++i) {
        size_t len = SkPDFUtils::ColorToDecimal(i, buffer);
        REPORTER_ASSERT(reporter, len == strlen(buffer));
        float f;
        REPORTER_ASSERT(reporter, 1 == sscanf(buffer, "%f", &f));
        int roundTrip = (int)(0.5 + f * 255);
        REPORTER_ASSERT(reporter, roundTrip == i);
    }
}

static sktext::GlyphRun make_run(size_t len, const SkGlyphID* glyphs, SkPoint* pos,
                           const SkFont& font, const uint32_t* clusters,
                           size_t utf8TextByteLength, const char* utf8Text) {
    return sktext::GlyphRun(font,
                            SkSpan<const SkPoint>{pos, len},
                            SkSpan<const SkGlyphID>{glyphs, len},
                            SkSpan<const char>{utf8Text, utf8TextByteLength},
                            SkSpan<const uint32_t>{clusters, len},
                            SkSpan<const SkVector>{});
}

DEF_TEST(SkPDF_Clusterator, reporter) {
    SkFont font = ToolUtils::DefaultFont();
    constexpr SkClusterator::Cluster kEnd = {
        .fUtf8Text = nullptr,
        .fTextByteLength = 0,
        .fGlyphIndex = 0,
        .fGlyphCount = 0,
    };

    auto checkRun = [&](const char* name,
                        const char* text,
                        size_t textByteLength,
                        SkSpan<const uint32_t> clusters,
                        bool expectedReversed,
                        SkSpan<const SkClusterator::Cluster> expectations) {
        skiatest::ReporterContext ctx(reporter, SkString(name));
        skia_private::TArray<SkGlyphID> glyphs;
        skia_private::TArray<SkPoint> pos;
        glyphs.reserve_exact(SkToInt(clusters.size()));
        pos.reserve_exact(SkToInt(clusters.size()));
        for (size_t i = 0; i < clusters.size(); ++i) {
            glyphs.push_back(SkTo<SkGlyphID>((i % 100) + 1));
            pos.push_back({0, 0});
        }
        sktext::GlyphRun run = make_run(clusters.size(), glyphs.data(), pos.data(), font,
                                        clusters.data(), textByteLength, text);
        SkClusterator clusterator(run);
        REPORTER_ASSERT(reporter, clusterator.reversedChars() == expectedReversed);
        for (size_t i = 0; i < expectations.size(); ++i) {
            skiatest::ReporterContext itemCtx(reporter, SkStringPrintf("cluster %zu", i));
            SkClusterator::Cluster got = clusterator.next();
            REPORTER_ASSERT(reporter, got == expectations[i]);
            if (!(got == expectations[i])) {
                break;
            }
        }
    };

    {
        const char text[] = "abcdefgh";
        const uint32_t clusters[] = {3, 2, 2, 1, 0, 4, 4, 7, 6, 6, 5};
        const SkClusterator::Cluster expectations[] = {
            {.fUtf8Text = &text[3], .fTextByteLength = 1, .fGlyphIndex = 0,  .fGlyphCount = 1},
            {.fUtf8Text = &text[2], .fTextByteLength = 1, .fGlyphIndex = 1,  .fGlyphCount = 2},
            {.fUtf8Text = &text[1], .fTextByteLength = 1, .fGlyphIndex = 3,  .fGlyphCount = 1},
            {.fUtf8Text = &text[0], .fTextByteLength = 1, .fGlyphIndex = 4,  .fGlyphCount = 1},
            {.fUtf8Text = &text[4], .fTextByteLength = 1, .fGlyphIndex = 5,  .fGlyphCount = 2},
            {.fUtf8Text = &text[7], .fTextByteLength = 1, .fGlyphIndex = 7,  .fGlyphCount = 1},
            {.fUtf8Text = &text[6], .fTextByteLength = 1, .fGlyphIndex = 8,  .fGlyphCount = 2},
            {.fUtf8Text = &text[5], .fTextByteLength = 1, .fGlyphIndex = 10, .fGlyphCount = 1},
            kEnd,
        };
        checkRun("unordered_bidi", text, strlen(text), clusters, false, expectations);
    }
    {
        // Unordered clusters with multi-byte gaps to verify upper_bound computes exact spans.
        const char text[] = "abcdefgh";
        const uint32_t clusters[] = {4, 1, 0, 7};
        const SkClusterator::Cluster expectations[] = {
            {.fUtf8Text = &text[4], .fTextByteLength = 3, .fGlyphIndex = 0, .fGlyphCount = 1},
            {.fUtf8Text = &text[1], .fTextByteLength = 3, .fGlyphIndex = 1, .fGlyphCount = 1},
            {.fUtf8Text = &text[0], .fTextByteLength = 1, .fGlyphIndex = 2, .fGlyphCount = 1},
            {.fUtf8Text = &text[7], .fTextByteLength = 1, .fGlyphIndex = 3, .fGlyphCount = 1},
            kEnd,
        };
        checkRun("unordered_wide_gaps", text, strlen(text), clusters, false, expectations);
    }
    {
        const char text[] = "Ha\xCC\x8A" "llo";
        const uint32_t clusters[] = {0, 1, 4, 5, 6};
        const SkClusterator::Cluster expectations[] = {
            {.fUtf8Text = &text[0], .fTextByteLength = 1, .fGlyphIndex = 0, .fGlyphCount = 1},
            {.fUtf8Text = &text[1], .fTextByteLength = 3, .fGlyphIndex = 1, .fGlyphCount = 1},
            {.fUtf8Text = &text[4], .fTextByteLength = 1, .fGlyphIndex = 2, .fGlyphCount = 1},
            {.fUtf8Text = &text[5], .fTextByteLength = 1, .fGlyphIndex = 3, .fGlyphCount = 1},
            {.fUtf8Text = &text[6], .fTextByteLength = 1, .fGlyphIndex = 4, .fGlyphCount = 1},
            kEnd,
        };
        checkRun("ltr_simple", text, strlen(text), clusters, false, expectations);
    }
    {
        // Monotonically non-decreasing (LTR) with duplicate clusters.
        const char text[] = "Ha\xCC\x8A" "llo";
        const uint32_t clusters[] = {0, 0, 1, 4, 4, 4};
        const SkClusterator::Cluster expectations[] = {
            {.fUtf8Text = &text[0], .fTextByteLength = 1, .fGlyphIndex = 0, .fGlyphCount = 2},
            {.fUtf8Text = &text[1], .fTextByteLength = 3, .fGlyphIndex = 2, .fGlyphCount = 1},
            {.fUtf8Text = &text[4], .fTextByteLength = 3, .fGlyphIndex = 3, .fGlyphCount = 3},
            kEnd,
        };
        checkRun("ltr_duplicates", text, strlen(text), clusters, false, expectations);
    }
    {
        // Monotonically non-increasing to zero (RTL ReversedChars) with duplicate clusters.
        const char text[] = "Ha\xCC\x8A" "llo";
        const uint32_t clusters[] = {6, 5, 5, 4, 1, 0, 0};
        const SkClusterator::Cluster expectations[] = {
            {.fUtf8Text = &text[6], .fTextByteLength = 1, .fGlyphIndex = 0, .fGlyphCount = 1},
            {.fUtf8Text = &text[5], .fTextByteLength = 1, .fGlyphIndex = 1, .fGlyphCount = 2},
            {.fUtf8Text = &text[4], .fTextByteLength = 1, .fGlyphIndex = 3, .fGlyphCount = 1},
            {.fUtf8Text = &text[1], .fTextByteLength = 3, .fGlyphIndex = 4, .fGlyphCount = 1},
            {.fUtf8Text = &text[0], .fTextByteLength = 1, .fGlyphIndex = 5, .fGlyphCount = 2},
            kEnd,
        };
        checkRun("rtl_duplicates", text, strlen(text), clusters, true, expectations);
    }
    {
        // Monotonically non-increasing not ending at zero (not ReversedChars).
        const char text[] = "abcdefg";
        const uint32_t clusters[] = {6, 4, 1};
        const SkClusterator::Cluster expectations[] = {
            {.fUtf8Text = &text[6], .fTextByteLength = 1, .fGlyphIndex = 0, .fGlyphCount = 1},
            {.fUtf8Text = &text[4], .fTextByteLength = 2, .fGlyphIndex = 1, .fGlyphCount = 1},
            {.fUtf8Text = &text[1], .fTextByteLength = 3, .fGlyphIndex = 2, .fGlyphCount = 1},
            kEnd,
        };
        checkRun("non_increasing_nonzero_end", text, strlen(text), clusters, false, expectations);
    }
    {
        // All-equal clusters.
        const char text[] = "abc";
        const uint32_t clusters[] = {0, 0, 0};
        const SkClusterator::Cluster expectations[] = {
            {.fUtf8Text = &text[0], .fTextByteLength = 3, .fGlyphIndex = 0, .fGlyphCount = 3},
            kEnd,
        };
        checkRun("all_equal", text, strlen(text), clusters, false, expectations);
    }
    {
        // Cluster offsets >= fTextByteLength clamp both clusterStart and clusterEnd to
        // fTextByteLength across all three ordering paths without underflow or OOB pointers.
        const char text[] = "abcde";
        const size_t textLen = strlen(text);
        {
            const uint32_t clusters[] = {0, 2, 5};
            const SkClusterator::Cluster expectations[] = {
                {.fUtf8Text = &text[0], .fTextByteLength = 2, .fGlyphIndex = 0, .fGlyphCount = 1},
                {.fUtf8Text = &text[2], .fTextByteLength = 3, .fGlyphIndex = 1, .fGlyphCount = 1},
                {.fUtf8Text = &text[5], .fTextByteLength = 0, .fGlyphIndex = 2, .fGlyphCount = 1},
                kEnd,
            };
            checkRun("clamp_eq_ltr", text, textLen, clusters, false, expectations);
        }
        {
            const uint32_t clusters[] = {5, 2, 0};
            const SkClusterator::Cluster expectations[] = {
                {.fUtf8Text = &text[5], .fTextByteLength = 0, .fGlyphIndex = 0, .fGlyphCount = 1},
                {.fUtf8Text = &text[2], .fTextByteLength = 3, .fGlyphIndex = 1, .fGlyphCount = 1},
                {.fUtf8Text = &text[0], .fTextByteLength = 2, .fGlyphIndex = 2, .fGlyphCount = 1},
                kEnd,
            };
            checkRun("clamp_eq_rtl", text, textLen, clusters, true, expectations);
        }
        {
            const uint32_t clusters[] = {2, 0, 5};
            const SkClusterator::Cluster expectations[] = {
                {.fUtf8Text = &text[2], .fTextByteLength = 3, .fGlyphIndex = 0, .fGlyphCount = 1},
                {.fUtf8Text = &text[0], .fTextByteLength = 2, .fGlyphIndex = 1, .fGlyphCount = 1},
                {.fUtf8Text = &text[5], .fTextByteLength = 0, .fGlyphIndex = 2, .fGlyphCount = 1},
                kEnd,
            };
            checkRun("clamp_eq_unordered", text, textLen, clusters, false, expectations);
        }
        {
            const uint32_t clusters[] = {0, 2, 10};
            const SkClusterator::Cluster expectations[] = {
                {.fUtf8Text = &text[0], .fTextByteLength = 2, .fGlyphIndex = 0, .fGlyphCount = 1},
                {.fUtf8Text = &text[2], .fTextByteLength = 3, .fGlyphIndex = 1, .fGlyphCount = 1},
                {.fUtf8Text = &text[5], .fTextByteLength = 0, .fGlyphIndex = 2, .fGlyphCount = 1},
                kEnd,
            };
            checkRun("clamp_gt_ltr", text, textLen, clusters, false, expectations);
        }
        {
            const uint32_t clusters[] = {10, 2, 0};
            const SkClusterator::Cluster expectations[] = {
                {.fUtf8Text = &text[5], .fTextByteLength = 0, .fGlyphIndex = 0, .fGlyphCount = 1},
                {.fUtf8Text = &text[2], .fTextByteLength = 3, .fGlyphIndex = 1, .fGlyphCount = 1},
                {.fUtf8Text = &text[0], .fTextByteLength = 2, .fGlyphIndex = 2, .fGlyphCount = 1},
                kEnd,
            };
            checkRun("clamp_gt_rtl", text, textLen, clusters, true, expectations);
        }
        {
            const uint32_t clusters[] = {2, 0, 10};
            const SkClusterator::Cluster expectations[] = {
                {.fUtf8Text = &text[2], .fTextByteLength = 3, .fGlyphIndex = 0, .fGlyphCount = 1},
                {.fUtf8Text = &text[0], .fTextByteLength = 2, .fGlyphIndex = 1, .fGlyphCount = 1},
                {.fUtf8Text = &text[5], .fTextByteLength = 0, .fGlyphIndex = 2, .fGlyphCount = 1},
                kEnd,
            };
            checkRun("clamp_gt_unordered", text, textLen, clusters, false, expectations);
        }
    }
    {
        // Large LTR, RTL, and unordered runs covering all three ordering paths.
        constexpr size_t len = 2000;
        SkString text(len);
        memset(text.data(), 'a', len);
        skia_private::TArray<uint32_t> ltr, rtl, unordered;
        skia_private::TArray<SkClusterator::Cluster> ltrExp, rtlExp, unordExp;
        ltr.reserve_exact(SkToInt(len));
        rtl.reserve_exact(SkToInt(len));
        unordered.reserve_exact(SkToInt(len));
        ltrExp.reserve_exact(SkToInt(len + 1));
        rtlExp.reserve_exact(SkToInt(len + 1));
        unordExp.reserve_exact(SkToInt(len + 1));
        for (size_t i = 0; i < len; ++i) {
            uint32_t idx = SkToU32(i);
            uint32_t rtlCluster = SkToU32(len - 1 - i);
            uint32_t unordCluster = SkToU32(((i / 10) * 10) + (9 - (i % 10)));
            ltr.push_back(idx);
            rtl.push_back(rtlCluster);
            unordered.push_back(unordCluster);
            ltrExp.push_back({.fUtf8Text = &text[idx],
                              .fTextByteLength = 1,
                              .fGlyphIndex = idx,
                              .fGlyphCount = 1});
            rtlExp.push_back({.fUtf8Text = &text[rtlCluster],
                              .fTextByteLength = 1,
                              .fGlyphIndex = idx,
                              .fGlyphCount = 1});
            unordExp.push_back({.fUtf8Text = &text[unordCluster],
                                .fTextByteLength = 1,
                                .fGlyphIndex = idx,
                                .fGlyphCount = 1});
        }
        ltrExp.push_back(kEnd);
        rtlExp.push_back(kEnd);
        unordExp.push_back(kEnd);

        checkRun("large_ltr", text.c_str(), text.size(), ltr, false, ltrExp);
        checkRun("large_rtl", text.c_str(), text.size(), rtl, true, rtlExp);
        checkRun("large_unordered", text.c_str(), text.size(), unordered, false, unordExp);
    }
}

DEF_TEST(fuzz875632f0, reporter) {
    SkNullWStream stream;
    auto doc = SkPDF::MakeDocument(&stream, SkPDF::JPEG::MetadataWithCallbacks());
    REPORTER_ASSERT(reporter, doc);
    SkCanvas* canvas = doc->beginPage(128, 160);

    SkAutoCanvasRestore autoCanvasRestore(canvas, false);

    SkPaint layerPaint({0, 0, 0, 0});
    layerPaint.setImageFilter(SkImageFilters::Dilate(536870912, 0, nullptr, nullptr));
    layerPaint.setBlendMode(SkBlendMode::kClear);

    canvas->saveLayer(nullptr, &layerPaint);
    canvas->saveLayer(nullptr, nullptr);

    SkPaint paint;
    paint.setBlendMode(SkBlendMode::kDarken);
    paint.setShader(SkShaders::MakeFractalNoise(0, 0, 2, 0, nullptr));
    paint.setColor4f(SkColor4f{0, 0, 0 ,0});

    canvas->drawPath(SkPath(), paint);
}

DEF_TEST(SkPDF_EmitPath, reporter) {
    enum Selector : uint32_t {
        kDiscardEmptyPath = 1 << 0,
        kDiscardEmptyVerb = 1 << 1,
        kDiscardEmptyArea = 1 << 2,
    };

    static constexpr struct {
        const char* svgPath;
        const char* expectedPdf;
        uint32_t    discardMask = 0; // Discard all degenerates by default
    } gTests[] = {
        // Empty path
        { "", "0 0 0 0 re\n" },
        { "", "", kDiscardEmptyPath },

        { "M10,10", "" }, // TODO: this looks iffy, we prolly want an empty rect here too?
        { "M10,10", "", kDiscardEmptyPath },

        // Empty verb
        { "M10,10 L20,20 L20,20", "10 10 m\n20 20 l\n20 20 l\n" },
        { "M10,10 L20,20 L20,20", "10 10 m\n20 20 l\n", kDiscardEmptyVerb },

        // Empty area
        { "M10,10 L10,10", "10 10 m\n10 10 l\n" },
        { "M10,10 L10,10", "", kDiscardEmptyArea },

        { "M10,10 L20,20", "10 10 m\n20 20 l\n" },
        { "M10,10 L20,20", "", kDiscardEmptyArea },

        { "M10,10 L20,20 L30,30", "10 10 m\n20 20 l\n30 30 l\n" },
        { "M10,10 L20,20 L30,30", "", kDiscardEmptyArea },

        { "M10,10 L20,20 L0,0", "10 10 m\n20 20 l\n0 0 l\n" },
        { "M10,10 L20,20 L0,0", "", kDiscardEmptyArea },

        { "M5,5   M10,10 L20,20 L20 30", "10 10 m\n20 20 l\n20 30 l\n" },
        { "M5,5   M10,10 L20,20 L20 30", "10 10 m\n20 20 l\n20 30 l\n", kDiscardEmptyArea },

        { "M5,5   M10,10 L20,20 L20 30 Z",
              "10 10 m\n20 20 l\n20 30 l\n10 10 l\nh\n" },
        { "M5,5   M10,10 L20,20 L20 30 Z",
              "10 10 m\n20 20 l\n20 30 l\n10 10 l\nh\n", kDiscardEmptyArea },

        { "M5,5   M0,10 L20,20   M10,10 L20,20 L20,0   M10,0 L20,20",
              "0 10 m\n20 20 l\n10 10 m\n20 20 l\n20 0 l\n10 0 m\n20 20 l\n" },
        { "M5,5   M0,10 L20,20   M10,10 L20,20 L20,0   M10,0 L20,20",
              "10 10 m\n20 20 l\n20 0 l\n", kDiscardEmptyArea },

        { "M5,5   M0,10 L20,20 Z   M10,10 L20,20 L20,0 Z   M10,0 L20,20 Z",
              "0 10 m\n20 20 l\n0 10 l\nh\n10 10 m\n20 20 l\n20 0 l\n10 10 l\nh\n"
              "10 0 m\n20 20 l\n10 0 l\nh\n" },
        { "M5,5   M0,10 L20,20 Z   M10,10 L20,20 L20,0 Z   M10,0 L20,20 Z",
              "10 10 m\n20 20 l\n20 0 l\n10 10 l\nh\n", kDiscardEmptyArea },
    };

    SkDynamicMemoryWStream str;
    for (const auto& tst : gTests) {
        const SkPath src = SkParsePath::FromSVGString(tst.svgPath).value();
        const auto emptyPath = (tst.discardMask & kDiscardEmptyPath)
                ? SkPDFUtils::EmptyPath::Discard
                : SkPDFUtils::EmptyPath::Preserve;
        const auto emptyVerb = (tst.discardMask & kDiscardEmptyVerb)
                ? SkPDFUtils::EmptyVerb::Discard
                : SkPDFUtils::EmptyVerb::Preserve;
        const auto emptyArea = (tst.discardMask & kDiscardEmptyArea)
                ? SkPDFUtils::EmptyArea::Discard
                : SkPDFUtils::EmptyArea::Preserve;

        bool didEmit = SkPDFUtils::EmitPath(src, emptyPath, emptyVerb, emptyArea, &str);
        const auto str_data = str.detachAsData();
        const auto result = SkString(reinterpret_cast<const char*>(str_data->bytes()),
                                     str_data->size());

        REPORTER_ASSERT(reporter, result == SkString(tst.expectedPdf),
            "*** Unexpected PDF path for \"%s\":\n---\n%s---\nExpected:\n---\n%s---\n",
            tst.svgPath, result.c_str(), tst.expectedPdf);
        REPORTER_ASSERT(reporter, didEmit != result.isEmpty());
    }
}

static bool pdf_contains(const sk_sp<SkData>& data, const char needle[]) {
    size_t len = strlen(needle);
    if (len == 0 || data->size() < len) {
        return false;
    }
    const char* bytes = reinterpret_cast<const char*>(data->bytes());
    for (size_t i = 0, n = data->size() - len; i <= n; ++i) {
        if (0 == memcmp(bytes + i, needle, len)) {
            return true;
        }
    }
    return false;
}

static sk_sp<SkData> render_layer_pdf(const SkCanvas::SaveLayerRec& rec) {
    SkDynamicMemoryWStream stream;
    auto doc = SkPDF::MakeDocument(&stream, SkPDF::JPEG::MetadataWithCallbacks());
    SkCanvas* canvas = doc->beginPage(100, 100);
    canvas->saveLayer(rec);
    canvas->drawRect(SkRect::MakeLTRB(20, 20, 80, 80), SkPaint(SkColors::kBlue));
    canvas->restore();
    doc->close();
    return stream.detachAsData();
}

static SkCanvas::SaveLayerRec filter_span_layer(SkCanvas::FilterSpan filters) {
    return SkCanvasPriv::ScaledBackdropLayer(/*bounds=*/nullptr,
                                             /*paint=*/nullptr,
                                             /*backdrop=*/nullptr,
                                             /*backdropScale=*/1.f,
                                             /*saveLayerFlags=*/0,
                                             filters);
}

// A layer filter passed via SaveLayerRec::fFilters must produce the same PDF as the same filter
// on the layer paint (both force a raster layer device instead of a vector PDF device)
DEF_TEST(SkPDF_SaveLayerFilterSpanMatchesPaintFilter, reporter) {
    REQUIRE_PDF_DOCUMENT(SkPDF_SaveLayerFilterSpanMatchesPaintFilter, reporter);
    sk_sp<SkImageFilter> blur = SkImageFilters::Blur(3, 3, nullptr);
    SkPaint layerPaint;
    layerPaint.setImageFilter(blur);
    sk_sp<SkData> fromPaint = render_layer_pdf(SkCanvas::SaveLayerRec(nullptr, &layerPaint));
    sk_sp<SkData> fromSpan = render_layer_pdf(filter_span_layer({&blur, 1}));
    REPORTER_ASSERT(reporter,
                    fromPaint->equals(fromSpan.get()),
                    "paint filter PDF %zu bytes, filter span PDF %zu bytes",
                    fromPaint->size(),
                    fromSpan->size());
    REPORTER_ASSERT(reporter, pdf_contains(fromPaint, "/Subtype /Image"));
    REPORTER_ASSERT(reporter, pdf_contains(fromSpan, "/Subtype /Image"));
}

// A FilterSpan whose only entry is null still runs the layer through the filter path on restore,
// so the PDF layer must be a raster device whose content survives as an image
DEF_TEST(SkPDF_SaveLayerNullFilterSpanKeepsContent, reporter) {
    REQUIRE_PDF_DOCUMENT(SkPDF_SaveLayerNullFilterSpanKeepsContent, reporter);
    sk_sp<SkImageFilter> nullFilter;
    sk_sp<SkData> pdf = render_layer_pdf(filter_span_layer({&nullFilter, 1}));
    REPORTER_ASSERT(reporter, pdf_contains(pdf, "/Subtype /Image"));
}

static sk_sp<SkShader> make_linear_gradient(SkSpan<const SkColor4f> colors,
                                            SkTileMode tileMode = SkTileMode::kClamp) {
    const SkPoint pts[2] = {{0, 0}, {64, 64}};
    return SkShaders::LinearGradient(pts, {{colors, {}, tileMode}, {}});
}

static sk_sp<SkData> render_gradient_pdf(SkSpan<const SkColor4f> colors,
                                         bool rasterizeForPrint,
                                         SkTileMode tileMode = SkTileMode::kClamp) {
    SkPDF::Metadata metadata = SkPDF::JPEG::MetadataWithCallbacks();
    metadata.fRasterizeAlphaGradientsForPrinting = rasterizeForPrint;
    SkDynamicMemoryWStream stream;
    auto doc = SkPDF::MakeDocument(&stream, metadata);
    SkCanvas* canvas = doc->beginPage(64, 64);
    SkPaint paint;
    paint.setShader(make_linear_gradient(colors, tileMode));
    canvas->drawRect(SkRect::MakeWH(64, 64), paint);
    doc->endPage();
    doc->close();
    return stream.detachAsData();
}

// The print workaround should avoid the alpha-gradient vector encoding that
// triggers downstream PDF-to-PostScript failures.
DEF_TEST(SkPDF_RasterizeAlphaGradientForPrinting, reporter) {
    REQUIRE_PDF_DOCUMENT(SkPDF_RasterizeAlphaGradientForPrinting, reporter);
    const SkColor4f withAlpha[] = {{1, 0, 0, 0.5f}, {0, 0, 1, 1}};

    sk_sp<SkData> off = render_gradient_pdf(withAlpha, /*rasterizeForPrint=*/false);
    sk_sp<SkData> on = render_gradient_pdf(withAlpha, /*rasterizeForPrint=*/true);

    REPORTER_ASSERT(reporter, pdf_contains(off, "/S /Luminosity"));

    REPORTER_ASSERT(reporter, !pdf_contains(on, "/S /Luminosity"));
    REPORTER_ASSERT(reporter, pdf_contains(on, "/Subtype /Image"));

    off = render_gradient_pdf(withAlpha, /*rasterizeForPrint=*/false, SkTileMode::kDecal);
    on = render_gradient_pdf(withAlpha, /*rasterizeForPrint=*/true, SkTileMode::kDecal);

    REPORTER_ASSERT(reporter, pdf_contains(off, "/S /Luminosity"));
    REPORTER_ASSERT(reporter, !pdf_contains(on, "/S /Luminosity"));
    REPORTER_ASSERT(reporter, pdf_contains(on, "/Subtype /Image"));
}

// The workaround must touch alpha gradients only. An opaque gradient has no
// soft mask to begin with, so the flag must not change its output at all.
DEF_TEST(SkPDF_RasterizeAlphaGradientForPrinting_OpaqueUnchanged, reporter) {
    REQUIRE_PDF_DOCUMENT(SkPDF_RasterizeAlphaGradientForPrinting_OpaqueUnchanged, reporter);
    const SkColor4f opaque[] = {{1, 0, 0, 1}, {0, 0, 1, 1}};

    sk_sp<SkData> off = render_gradient_pdf(opaque, /*rasterizeForPrint=*/false);
    sk_sp<SkData> on = render_gradient_pdf(opaque, /*rasterizeForPrint=*/true);

    REPORTER_ASSERT(reporter, !pdf_contains(on, "/Subtype /Image"));
    REPORTER_ASSERT(reporter, pdf_contains(on, "/Shading"));
    REPORTER_ASSERT(reporter, off->equals(on.get()));

    off = render_gradient_pdf(opaque, /*rasterizeForPrint=*/false, SkTileMode::kDecal);
    on = render_gradient_pdf(opaque, /*rasterizeForPrint=*/true, SkTileMode::kDecal);

    REPORTER_ASSERT(reporter, !pdf_contains(on, "/Subtype /Image"));
    REPORTER_ASSERT(reporter, pdf_contains(on, "/Shading"));
    REPORTER_ASSERT(reporter, off->equals(on.get()));
}

DEF_TEST(SkPDF_GradientDegenerateStopsDoesNotCrash, reporter) {
    REQUIRE_PDF_DOCUMENT(SkPDF_GradientDegenerateStopsDoesNotCrash, reporter);
    const SkColor4f colors[] = {{0, 0, 0, 1}, {0, 0, 0, 1}};
    const float pos[] = {1, 1};
    sk_sp<SkShader> shader = SkShaders::SweepGradient({32, 32}, {{colors, pos, SkTileMode::kClamp}, {}});

    SkDynamicMemoryWStream stream;
    auto doc = SkPDF::MakeDocument(&stream, SkPDF::JPEG::MetadataWithCallbacks());
    SkCanvas* canvas = doc->beginPage(64, 64);
    SkPaint paint;
    paint.setShader(shader);
    canvas->drawRect(SkRect::MakeWH(64, 64), paint);
    doc->endPage();
    doc->close();
}

#endif
