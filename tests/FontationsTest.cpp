/*
 * Copyright 2013 Google Inc.
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkBitmap.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkData.h"
#include "include/core/SkFont.h"
#include "include/core/SkFontMetrics.h"
#include "include/core/SkFontTypes.h"
#include "include/core/SkPaint.h"
#include "include/core/SkRect.h"
#include "include/core/SkStream.h"
#include "include/core/SkTypeface.h"
#include "include/ports/SkTypeface_fontations.h"
#include "src/ports/SkTypeface_FreeType.h"
#include "tests/Test.h"
#include "tools/Resources.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <type_traits>
#include <vector>

namespace {
const char kFontResource[] = "fonts/ahem.ttf";
const char kTtcResource[] = "fonts/test.ttc";
const char kNoCapHeightResource[] = "fonts/DejaVuSans.subset.ttf";
const char kNoCapHeightNoHxResource[] = "fonts/DejaVuSans.subset_noHx.ttf";
const char kVariableResource[] = "fonts/test_glyphs-glyf_colr_1_variable.ttf";
const char kVariableCollectionResource[] = "fonts/NotoSansCJK-VF-subset.otf.ttc";
const char kColrRadialZeroRadiusResource[] = "fonts/colr_radial_zero_radius_last_stop.ttf";
constexpr size_t kNumVariableAxes = 44;

struct AxisExpectation {
    SkFourByteTag tag;
    float minValue;
    float defValue;
    float maxValue;
} axisExpectations[] = {
        {SkSetFourByteTag('S', 'W', 'P', 'S'), -90.0, 0.0, 90.0},
        {SkSetFourByteTag('S', 'W', 'P', 'E'), -90.0, 0.0, 90.0},
        {SkSetFourByteTag('S', 'W', 'C', '1'), -2.0, 0.0, 2.0},
        {SkSetFourByteTag('S', 'W', 'C', '2'), -2.0, 0.0, 2.0},
        {SkSetFourByteTag('S', 'W', 'C', '3'), -2.0, 0.0, 2.0},
        {SkSetFourByteTag('S', 'W', 'C', '4'), -2.0, 0.0, 2.0},
        {SkSetFourByteTag('S', 'C', 'O', 'X'), -200., 0.0, 200.},
        {SkSetFourByteTag('S', 'C', 'O', 'Y'), -200., 0.0, 200.},
        {SkSetFourByteTag('S', 'C', 'S', 'X'), -2.0, 0.0, 1.9999389648437},
        {SkSetFourByteTag('S', 'C', 'S', 'Y'), -2.0, 0.0, 1.9999389648437},
        {SkSetFourByteTag('G', 'R', 'X', '0'), -1000, 0.0, 1000},
        {SkSetFourByteTag('G', 'R', 'Y', '0'), -1000, 0.0, 1000},
        {SkSetFourByteTag('G', 'R', 'X', '1'), -1000, 0.0, 1000},
        {SkSetFourByteTag('G', 'R', 'Y', '1'), -1000, 0.0, 1000},
        {SkSetFourByteTag('G', 'R', 'X', '2'), -1000, 0.0, 1000},
        {SkSetFourByteTag('G', 'R', 'Y', '2'), -1000, 0.0, 1000},
        {SkSetFourByteTag('G', 'R', 'R', '0'), -1000, 0.0, 1000},
        {SkSetFourByteTag('G', 'R', 'R', '1'), -1000, 0.0, 1000},
        {SkSetFourByteTag('C', 'O', 'L', '1'), -2.0, 0.0, 2.0},
        {SkSetFourByteTag('C', 'O', 'L', '2'), -2.0, 0.0, 2.0},
        {SkSetFourByteTag('C', 'O', 'L', '3'), -2.0, 0.0, 2.0},
        {SkSetFourByteTag('R', 'O', 'T', 'A'), 0.0, 0.0, 539.989013671875},
        {SkSetFourByteTag('R', 'O', 'T', 'X'), -500.0, 0.0, 500.0},
        {SkSetFourByteTag('R', 'O', 'T', 'Y'), -500.0, 0.0, 500.0},
        {SkSetFourByteTag('S', 'K', 'X', 'A'), -90.0, 0.0, 90.0},
        {SkSetFourByteTag('S', 'K', 'Y', 'A'), -90.0, 0.0, 90.0},
        {SkSetFourByteTag('S', 'K', 'C', 'X'), -500.0, 0.0, 500.0},
        {SkSetFourByteTag('S', 'K', 'C', 'Y'), -500.0, 0.0, 500.0},
        {SkSetFourByteTag('T', 'R', 'X', 'X'), -2.0, 0.0, 2.0},
        {SkSetFourByteTag('T', 'R', 'Y', 'X'), -2.0, 0.0, 2.0},
        {SkSetFourByteTag('T', 'R', 'X', 'Y'), -2.0, 0.0, 2.0},
        {SkSetFourByteTag('T', 'R', 'Y', 'Y'), -2.0, 0.0, 2.0},
        {SkSetFourByteTag('T', 'R', 'D', 'X'), -500.0, 0.0, 500.0},
        {SkSetFourByteTag('T', 'R', 'D', 'Y'), -500.0, 0.0, 500.0},
        {SkSetFourByteTag('T', 'L', 'D', 'X'), -500.0, 0.0, 500.0},
        {SkSetFourByteTag('T', 'L', 'D', 'Y'), -500.0, 0.0, 500.0},
        {SkSetFourByteTag('C', 'L', 'X', 'I'), -500.0, 0.0, 500.0},
        {SkSetFourByteTag('C', 'L', 'Y', 'I'), -500.0, 0.0, 500.0},
        {SkSetFourByteTag('C', 'L', 'X', 'A'), -500.0, 0.0, 500.0},
        {SkSetFourByteTag('C', 'L', 'Y', 'A'), -500.0, 0.0, 500.0},
        {SkSetFourByteTag('C', 'L', 'I', 'O'), -500.0, 0.0, 500.0},
        {SkSetFourByteTag('A', 'P', 'H', '1'), -1.0, 0.0, 0.0},
        {SkSetFourByteTag('A', 'P', 'H', '2'), -1.0, 0.0, 0.0},
        {SkSetFourByteTag('A', 'P', 'H', '3'), -1.0, 0.0, 0.0},
};
}  // namespace

DEF_TEST(Fontations_DoNotMakeFromNull, reporter) {
    std::unique_ptr<SkStreamAsset> nullStream = SkMemoryStream::MakeDirect(nullptr, 0);
    sk_sp<SkTypeface> probeTypeface(
            SkTypeface_Make_Fontations(std::move(nullStream), SkFontArguments()));
    REPORTER_ASSERT(reporter, !probeTypeface);
}

DEF_TEST(Fontations_DoNotMakeFromNonSfnt, reporter) {
    char notAnSfnt[] = "I_AM_NOT_AN_SFNT";
    std::unique_ptr<SkStreamAsset> notSfntStream =
            SkMemoryStream::MakeDirect(notAnSfnt, std::size(notAnSfnt));
    sk_sp<SkTypeface> probeTypeface(
            SkTypeface_Make_Fontations(std::move(notSfntStream), SkFontArguments()));
    REPORTER_ASSERT(reporter, !probeTypeface);
}

DEF_TEST(Fontations_MakeFromFont, reporter) {
    sk_sp<SkTypeface> probeTypeface(
            SkTypeface_Make_Fontations(GetResourceAsStream(kFontResource), SkFontArguments()));
    REPORTER_ASSERT(reporter, probeTypeface);
}

DEF_TEST(Fontations_MakeFromCollection, reporter) {
    sk_sp<SkTypeface> probeTypeface(
            SkTypeface_Make_Fontations(GetResourceAsStream(kTtcResource), SkFontArguments()));
    REPORTER_ASSERT(reporter, probeTypeface);
}

DEF_TEST(Fontations_MakeFromCollectionNonNullIndex, reporter) {
    SkFontArguments args;
    args.setCollectionIndex(1);
    sk_sp<SkTypeface> probeTypeface(
            SkTypeface_Make_Fontations(GetResourceAsStream(kTtcResource), args));
    REPORTER_ASSERT(reporter, probeTypeface);
}

DEF_TEST(Fontations_CloneVariableCollectionNonNullIndex, reporter) {
    SkFontArguments args;
    args.setCollectionIndex(1);
    sk_sp<SkTypeface> typeface =
            SkTypeface_Make_Fontations(GetResourceAsStream(kVariableCollectionResource), args);
    REPORTER_ASSERT(reporter, typeface);

    SkFontArguments::VariationPosition::Coordinate wghtCoord = {
            SkSetFourByteTag('w', 'g', 'h', 't'), 700.0f};
    SkFontArguments::VariationPosition position = {&wghtCoord, 1};

    SkFontArguments cloneArgs;
    cloneArgs.setCollectionIndex(1);
    cloneArgs.setVariationDesignPosition(position);

    sk_sp<SkTypeface> clone = typeface->makeClone(cloneArgs);
    REPORTER_ASSERT(reporter, clone);

    int ttcIndex = -1;
    std::unique_ptr<SkStreamAsset> stream = clone->openStream(&ttcIndex);
    REPORTER_ASSERT(reporter, ttcIndex == 1);
}

DEF_TEST(Fontations_DoNotMakeFromCollection_Invalid_Index, reporter) {
    SkFontArguments args;
    args.setCollectionIndex(1000);
    sk_sp<SkTypeface> probeTypeface(
            SkTypeface_Make_Fontations(GetResourceAsStream(kTtcResource), args));
    REPORTER_ASSERT(reporter, !probeTypeface);
}

DEF_TEST(Fontations_TableData, reporter) {
    constexpr size_t kNameTableSize = 11310;
    constexpr size_t kTestOffset = 1310;
    constexpr size_t kTestLength = 500;
    char destBuffer[kNameTableSize] = {0};
    sk_sp<SkTypeface> testTypeface(
            SkTypeface_Make_Fontations(GetResourceAsStream(kFontResource), SkFontArguments()));
    SkFourByteTag nameTableTag = SkSetFourByteTag('n', 'a', 'm', 'e');
    SkFourByteTag nonExistantTag = SkSetFourByteTag('0', 'X', '0', 'X');

    // Getting size without buffer.
    REPORTER_ASSERT(reporter,
                    testTypeface->getTableData(nameTableTag, 0, kNameTableSize, nullptr) ==
                            kNameTableSize);
    // Reading full table.
    REPORTER_ASSERT(reporter,
                    testTypeface->getTableData(nameTableTag, 0, kNameTableSize, destBuffer) ==
                            kNameTableSize);
    // Reading restricted length.
    REPORTER_ASSERT(
            reporter,
            testTypeface->getTableData(nameTableTag, 0, kTestLength, destBuffer) == kTestLength);
    REPORTER_ASSERT(reporter,
                    testTypeface->getTableData(
                            nameTableTag, kTestOffset, kTestLength, destBuffer) == kTestLength);
    // Reading at an offset.
    REPORTER_ASSERT(
            reporter,
            testTypeface->getTableData(nameTableTag, kTestOffset, kNameTableSize, destBuffer) ==
                    kNameTableSize - kTestOffset);

    // Reading from offset past table.
    REPORTER_ASSERT(reporter,
                    testTypeface->getTableData(
                            nameTableTag, kNameTableSize, kNameTableSize, destBuffer) == 0);
    REPORTER_ASSERT(reporter,
                    testTypeface->getTableData(nameTableTag, kNameTableSize, 0, nullptr) == 0);
    // Reading one byte before end of table.
    REPORTER_ASSERT(reporter,
                    testTypeface->getTableData(
                            nameTableTag, kNameTableSize - 1, kNameTableSize, destBuffer) == 1);
    // Trying to start reading at an offset past table start.
    REPORTER_ASSERT(reporter,
                    testTypeface->getTableData(nameTableTag, 0, kNameTableSize + 10, destBuffer) ==
                            kNameTableSize);
    // Restricting length without target buffer.
    REPORTER_ASSERT(reporter,
                    testTypeface->getTableData(nameTableTag, 0, kTestLength, nullptr) ==
                            kTestLength);

    // Trying to access non-existant table.
    REPORTER_ASSERT(reporter,
                    testTypeface->getTableData(nonExistantTag, 0, kNameTableSize, destBuffer) ==
                            0);
    REPORTER_ASSERT(reporter,
                    testTypeface->getTableData(nonExistantTag, 0, 0, nullptr) ==
                            0);
    REPORTER_ASSERT(reporter,
                    testTypeface->getTableData(nonExistantTag, kTestOffset, 0, nullptr) == 0);
}

DEF_TEST(Fontations_TableTags, reporter) {
    constexpr size_t kNumTags = 11;
    SkFourByteTag tagsBuffer[kNumTags] = {0};
    sk_sp<SkTypeface> testTypeface(
            SkTypeface_Make_Fontations(GetResourceAsStream(kFontResource), SkFontArguments()));
    SkFourByteTag firstTag = SkSetFourByteTag('O', 'S', '/', '2');
    SkFourByteTag lastTag = SkSetFourByteTag('p', 'o', 's', 't');

    // Keep these in the old ptr style (not readTableTags) until we're sure
    // we've tested that adaptor through chrome (e.g. on 32bit machines)
    REPORTER_ASSERT(reporter, testTypeface->countTables() == kNumTags);

    REPORTER_ASSERT(reporter, testTypeface->readTableTags(tagsBuffer) == kNumTags);
    REPORTER_ASSERT(reporter, tagsBuffer[0] == firstTag);
    REPORTER_ASSERT(reporter, tagsBuffer[kNumTags - 1] == lastTag);
}

DEF_TEST(Fontations_VariationPosition, reporter) {
    sk_sp<SkTypeface> variableTypeface(
            SkTypeface_Make_Fontations(GetResourceAsStream(kVariableResource), SkFontArguments()));
    // Everything at default.
    const int numAxes = variableTypeface->getVariationDesignPosition({});
    REPORTER_ASSERT(reporter, numAxes == kNumVariableAxes, "numAxes: %d", numAxes);

    SkFontArguments::VariationPosition::Coordinate kSwpsCoordinateFirst = {SkSetFourByteTag('S', 'W', 'P', 'S'), 25};
    SkFontArguments::VariationPosition::Coordinate kSwpsCoordinateSecond = {SkSetFourByteTag('S', 'W', 'P', 'S'), 55};
    SkFontArguments::VariationPosition::Coordinate kSwpeCoordinate = {SkSetFourByteTag('S', 'W', 'P', 'E'), 45};
    SkFontArguments::VariationPosition::Coordinate kInvalidCoordinate = {SkSetFourByteTag('_', '_', '_', '_'), 0};

    // 'SWPS' and 'SWPE' exist. Second 'SWPS' should override first, invalid tag should be stripped.
    SkFontArguments::VariationPosition::Coordinate cloneCoordinates[4] = {
            kSwpsCoordinateFirst, kSwpsCoordinateSecond, kSwpeCoordinate, kInvalidCoordinate};

    SkFontArguments::VariationPosition clonePosition;
    clonePosition.coordinates = cloneCoordinates;
    clonePosition.coordinateCount = 4;

    sk_sp<SkTypeface> cloneTypeface = variableTypeface->makeClone(
            SkFontArguments().setVariationDesignPosition(clonePosition));
    const int cloneNumAxes = cloneTypeface->getVariationDesignPosition({});
    REPORTER_ASSERT(reporter, cloneNumAxes == kNumVariableAxes, "clonedNumAxes: %d", cloneNumAxes);

    SkFontArguments::VariationPosition::Coordinate retrieveCoordinates[kNumVariableAxes] = {};

    // Error when providing too little space.
    const int badClonedNumAxes = cloneTypeface->getVariationDesignPosition({retrieveCoordinates,1});
    REPORTER_ASSERT(reporter, badClonedNumAxes == -1, "badClonedNumAxes: %d", badClonedNumAxes);

    const int retrievedClonedNumAxes =
            cloneTypeface->getVariationDesignPosition(retrieveCoordinates);
    REPORTER_ASSERT(reporter, retrievedClonedNumAxes == kNumVariableAxes,
                    "retrievedClonedNumAxes: %d", retrievedClonedNumAxes);
    REPORTER_ASSERT(reporter,
                    retrieveCoordinates[0].axis  == kSwpsCoordinateSecond.axis &&
                    retrieveCoordinates[0].value == kSwpsCoordinateSecond.value);
    REPORTER_ASSERT(reporter,
                    retrieveCoordinates[1].axis  == kSwpeCoordinate.axis &&
                    retrieveCoordinates[1].value == kSwpeCoordinate.value);
}

DEF_TEST(Fontations_VariationParameters, reporter) {
    sk_sp<SkTypeface> variableTypeface(
            SkTypeface_Make_Fontations(GetResourceAsStream(kVariableResource), SkFontArguments()));
    REPORTER_ASSERT(reporter,
                    variableTypeface->getVariationDesignParameters({}) == kNumVariableAxes);

    SkFontParameters::Variation::Axis axes[kNumVariableAxes] = {};
    REPORTER_ASSERT(reporter,
                    variableTypeface->getVariationDesignParameters(axes) == kNumVariableAxes);

    for (size_t i = 0; i < kNumVariableAxes; ++i) {
        REPORTER_ASSERT(reporter, axes[i].tag == axisExpectations[i].tag);
        REPORTER_ASSERT(reporter, axes[i].min == axisExpectations[i].minValue);
        REPORTER_ASSERT(reporter, axes[i].def == axisExpectations[i].defValue);
        REPORTER_ASSERT(reporter, axes[i].max == axisExpectations[i].maxValue);
    }
}

DEF_TEST(Fontations_VariationParameters_BufferTooSmall, reporter) {
    sk_sp<SkTypeface> variableTypeface(
            SkTypeface_Make_Fontations(GetResourceAsStream(kVariableResource), SkFontArguments()));
    REPORTER_ASSERT(reporter,
                    variableTypeface->getVariationDesignParameters({}) == kNumVariableAxes);

    constexpr size_t kArrayTooSmall = 3;
    SkFontParameters::Variation::Axis axes[kArrayTooSmall] = {};
    REPORTER_ASSERT(reporter,
                    variableTypeface->getVariationDesignParameters(axes) == -1);
}

DEF_TEST(Fontations_SyntheticCapHeight, reporter) {
    sk_sp<SkTypeface> noCapHeightTypeface(SkTypeface_Make_Fontations(
            GetResourceAsStream(kNoCapHeightResource), SkFontArguments()));
    sk_sp<SkTypeface> noCapHeightNoHxTypeface(SkTypeface_Make_Fontations(
            GetResourceAsStream(kNoCapHeightNoHxResource), SkFontArguments()));
    SkASSERT_RELEASE(noCapHeightTypeface);
    SkASSERT_RELEASE(noCapHeightNoHxTypeface);

    SkFont capHeightFont(noCapHeightTypeface);
    SkFont capHeightFontNoHx(noCapHeightNoHxTypeface);

    capHeightFont.setSize(12);
    capHeightFontNoHx.setSize(12);

    SkFontMetrics metrics;

    capHeightFont.getMetrics(&metrics);
    const SkScalar kHCharHeight = 9.0;
    REPORTER_ASSERT(reporter, metrics.fCapHeight == kHCharHeight);

    capHeightFontNoHx.getMetrics(&metrics);
    SkGlyphID glyphId = noCapHeightNoHxTypeface->unicharToGlyph('H');
    REPORTER_ASSERT(reporter, glyphId == 0, "Glyph lookup for H should fail, but was: %u", glyphId);

    const SkScalar kExpected = 11.138672;
    REPORTER_ASSERT(reporter, metrics.fCapHeight == kExpected, "Metrics mismatch: %f vs. %f", kExpected, metrics.fCapHeight);
}

DEF_TEST(Fontations_SyntheticXHeight, reporter) {
    sk_sp<SkTypeface> noXHeightTypeface(SkTypeface_Make_Fontations(
            GetResourceAsStream(kNoCapHeightResource), SkFontArguments()));
    sk_sp<SkTypeface> noXHeightNoHxTypeface(SkTypeface_Make_Fontations(
            GetResourceAsStream(kNoCapHeightNoHxResource), SkFontArguments()));
    SkASSERT_RELEASE(noXHeightTypeface);
    SkASSERT_RELEASE(noXHeightNoHxTypeface);

    SkFont xHeightFont(noXHeightTypeface);
    SkFont xHeightFontNoHx(noXHeightNoHxTypeface);

    xHeightFont.setSize(12);
    xHeightFontNoHx.setSize(12);

    SkFontMetrics metrics;

    xHeightFont.getMetrics(&metrics);
    const SkScalar kXCharHeight = 7.0;
    REPORTER_ASSERT(reporter,
                    metrics.fXHeight == kXCharHeight,
                    "Expected: %f vs actual: %f\n",
                    kXCharHeight,
                    metrics.fXHeight);

    xHeightFontNoHx.getMetrics(&metrics);
    SkGlyphID glyphId = noXHeightNoHxTypeface->unicharToGlyph('x');
    REPORTER_ASSERT(reporter, glyphId == 0, "Glyph lookup for x should fail, but was: %u", glyphId);

    // xHeight falls back to ascent as well.
    const SkScalar kExpected = 11.138672;
    REPORTER_ASSERT(reporter, metrics.fXHeight == kExpected, "Metrics mismatch: %f vs. %f", kExpected, metrics.fXHeight);
}

DEF_TEST(Fontations_CffLinearAdvanceWidth, reporter) {
    for (const char* resource : {"fonts/7630.otf", "fonts/NotoSansCJK-VF-subset.otf.ttc"}) {
        sk_sp<SkTypeface> typeface(
                SkTypeface_Make_Fontations(GetResourceAsStream(resource), SkFontArguments()));
        SkASSERT_RELEASE(typeface);

        SkFont unhintedFont(typeface, 12.5f);
        unhintedFont.setEdging(SkFont::Edging::kAntiAlias);
        unhintedFont.setSubpixel(true);
        unhintedFont.setHinting(SkFontHinting::kNone);

        SkFont hintedFont(typeface, 12.5f);
        hintedFont.setEdging(SkFont::Edging::kAntiAlias);
        hintedFont.setSubpixel(true);
        hintedFont.setHinting(SkFontHinting::kNormal);

        const SkGlyphID glyphId = 1;
        SkScalar unhintedAdvance = 0.0f;
        SkScalar hintedAdvance = 0.0f;
        unhintedFont.getWidths({&glyphId, 1}, {&unhintedAdvance, 1});
        hintedFont.getWidths({&glyphId, 1}, {&hintedAdvance, 1});

        REPORTER_ASSERT(reporter,
                        SkScalarFraction(unhintedAdvance) != 0.0f,
                        "Expected fractional advance for %s, got %f",
                        resource,
                        unhintedAdvance);
        REPORTER_ASSERT(reporter,
                        hintedAdvance == unhintedAdvance,
                        "Expected CFF/CFF2 hinted advance to match linear advance for %s: %f vs %f",
                        resource,
                        hintedAdvance,
                        unhintedAdvance);
    }
}

// crbug.com/588506638: a COLRv1 radial end radius that turns slightly negative after stop
// normalization puts the zero-radius stop exactly on the last stop in float; the glyph must draw
// in bounds with the last color
DEF_TEST(Fontations_ColrRadialZeroRadiusAtLastStop, reporter) {
    sk_sp<SkTypeface> typeface = SkTypeface_Make_Fontations(
            GetResourceAsStream(kColrRadialZeroRadiusResource), SkFontArguments());
    REPORTER_ASSERT(reporter, typeface);
    if (!typeface) {
        return;
    }
    // The glyph is an 80px square at this size; its center is the gradient center
    SkFont font(typeface, 100);
    SkBitmap bitmap;
    bitmap.allocN32Pixels(100, 100);
    bitmap.eraseColor(SK_ColorWHITE);
    SkCanvas canvas(bitmap);
    canvas.drawSimpleText("A", 1, SkTextEncoding::kUTF8, 10, 90, font, SkPaint());

    // Every pixel near the center lies past the zero-radius stop, so it takes the last color
    SkColor center = bitmap.getColor(50, 50);
    REPORTER_ASSERT(reporter,
                    SkColorGetB(center) > 200 && SkColorGetR(center) < 60 &&
                            SkColorGetG(center) < 60,
                    "Expected the last stop color (blue) at the center, got 0x%08x",
                    center);
}

DEF_TEST(Fontations_ComputeBounds, reporter) {
    static_assert(sizeof(SkRect) == 4 * sizeof(SkScalar) && std::is_trivially_copyable_v<SkRect>);
    auto assertRectBitEqual = [&](const char* label, const SkRect& actual, const SkRect& expected) {
        REPORTER_ASSERT(reporter,
                        std::memcmp(&actual, &expected, sizeof(SkRect)) == 0,
                        "%s: bounds mismatch actual=(%g,%g,%g,%g) expected=(%g,%g,%g,%g)",
                        label,
                        actual.fLeft,
                        actual.fTop,
                        actual.fRight,
                        actual.fBottom,
                        expected.fLeft,
                        expected.fTop,
                        expected.fRight,
                        expected.fBottom);
    };

    auto checkParity = [&](const char* label,
                           const sk_sp<SkTypeface>& typeface,
                           bool expectValidBounds) {
        REPORTER_ASSERT(reporter, typeface != nullptr, "%s: failed to create typeface", label);
        if (!typeface) {
            return;
        }
        const SkRect actual = typeface->getBounds();

        SkFont font(typeface, 2048.f);
        font.setLinearMetrics(true);
        SkFontMetrics fm;
        font.getMetrics(&fm);

        REPORTER_ASSERT(reporter,
                        fm.hasBounds() == expectValidBounds,
                        "%s: unexpected hasBounds()=%d",
                        label,
                        fm.hasBounds());

        constexpr SkScalar kInvTextSize = 1.f / 2048.f;
        SkRect expected = SkRect::MakeEmpty();
        if (fm.hasBounds()) {
            expected.setLTRB(fm.fXMin * kInvTextSize,
                             fm.fTop * kInvTextSize,
                             fm.fXMax * kInvTextSize,
                             fm.fBottom * kInvTextSize);
        }
        assertRectBitEqual(label, actual, expected);
    };

    const struct {
        const char* resource;
        int collectionIndex;
        bool expectValidBounds;
    } kCases[] = {
            {kFontResource, 0, true},
            {kNoCapHeightResource, 0, true},
            {kNoCapHeightNoHxResource, 0, true},
            {"fonts/hintgasp.ttf", 0, true},
            {"fonts/Roboto-Regular.ttf", 0, true},
            {"fonts/7630.otf", 0, true},
            {"fonts/colr.ttf", 0, true},
            {"fonts/cbdt.ttf", 0, true},
            {"fonts/sbix.ttf", 0, true},
            {"fonts/ebdt_glyf.ttf", 0, true},
            {"fonts/SampleSVG.ttf", 0, true},
            {kTtcResource, 0, true},
            {kTtcResource, 1, true},
            {"fonts/Variable.ttf", 0, false},
            {"fonts/Distortable.ttf", 0, false},
            {kVariableResource, 0, false},
            {kVariableCollectionResource, 1, false},
    };

    for (const auto& c : kCases) {
        SkFontArguments args;
        args.setCollectionIndex(c.collectionIndex);
        sk_sp<SkTypeface> tf = SkTypeface_Make_Fontations(GetResourceAsStream(c.resource), args);
        checkParity(c.resource, tf, c.expectValidBounds);
        if (tf && c.expectValidBounds) {
            REPORTER_ASSERT(reporter, !tf->getBounds().isEmpty(), "%s: empty bounds", c.resource);
        }
    }

    // Cloned variable font at a non-default axis coordinate must also report invalid/empty bounds.
    {
        SkFontArguments args;
        args.setCollectionIndex(1);
        sk_sp<SkTypeface> tf =
                SkTypeface_Make_Fontations(GetResourceAsStream(kVariableCollectionResource), args);
        REPORTER_ASSERT(reporter, tf != nullptr);
        if (tf) {
            SkFontArguments::VariationPosition::Coordinate wght = {
                    SkSetFourByteTag('w', 'g', 'h', 't'), 700.0f};
            SkFontArguments cloneArgs;
            cloneArgs.setCollectionIndex(1);
            cloneArgs.setVariationDesignPosition({&wght, 1});
            checkParity("NotoSansCJK-VF-clone", tf->makeClone(cloneArgs), false);
        }
    }

    // Mutated SFNT edge cases: unitsPerEm == 0, missing 'head', 0-byte 'fvar', non-empty 'fvar'.
    sk_sp<SkData> baseData = GetResourceAsData(kFontResource);
    REPORTER_ASSERT(reporter, baseData != nullptr && baseData->size() > 12);
    if (!baseData || baseData->size() <= 12) {
        return;
    }

    auto readBE16 = [](const std::vector<uint8_t>& buf, size_t off) -> uint16_t {
        return (static_cast<uint16_t>(buf[off]) << 8) | buf[off + 1];
    };
    auto readBE32 = [](const std::vector<uint8_t>& buf, size_t off) -> uint32_t {
        return (static_cast<uint32_t>(buf[off]) << 24) |
               (static_cast<uint32_t>(buf[off + 1]) << 16) |
               (static_cast<uint32_t>(buf[off + 2]) << 8) | buf[off + 3];
    };
    auto findTableRecord = [&](const std::vector<uint8_t>& buf,
                               const char tag[4]) -> std::optional<size_t> {
        if (buf.size() < 12) {
            return std::nullopt;
        }
        const size_t numTables = readBE16(buf, 4);
        if (buf.size() < 12 + numTables * 16) {
            return std::nullopt;
        }
        for (size_t i = 0; i < numTables; ++i) {
            const size_t recOff = 12 + i * 16;
            if (buf[recOff] == static_cast<uint8_t>(tag[0]) &&
                buf[recOff + 1] == static_cast<uint8_t>(tag[1]) &&
                buf[recOff + 2] == static_cast<uint8_t>(tag[2]) &&
                buf[recOff + 3] == static_cast<uint8_t>(tag[3])) {
                return recOff;
            }
        }
        return std::nullopt;
    };
    auto sortSfntRecords = [&](std::vector<uint8_t>& buf) {
        const size_t numTables = readBE16(buf, 4);
        if (buf.size() < 12 + numTables * 16) {
            return;
        }
        std::vector<std::array<uint8_t, 16>> recs(numTables);
        for (size_t i = 0; i < numTables; ++i) {
            std::copy_n(buf.begin() + 12 + i * 16, 16, recs[i].begin());
        }
        std::sort(recs.begin(), recs.end(), [](const auto& a, const auto& b) {
            return std::lexicographical_compare(a.begin(), a.begin() + 4, b.begin(), b.begin() + 4);
        });
        for (size_t i = 0; i < numTables; ++i) {
            std::copy_n(recs[i].begin(), 16, buf.begin() + 12 + i * 16);
        }
    };

    // 1. unitsPerEm == 0 in 'head': Size::linear_scale(0) returns 1.0, so 2048.f * (1/2048.f)
    // must divide raw font-unit bounds by 2048 rather than returning unscaled values. Bypass
    // checkParity because SkFont::getMetrics canonicalizes 2048 pt to 64 pt and rescales by 32x,
    // which diverges when unitsPerEm == 0.
    {
        std::vector<uint8_t> buf(baseData->bytes(), baseData->bytes() + baseData->size());
        std::optional<size_t> recOff = findTableRecord(buf, "head");
        REPORTER_ASSERT(reporter, recOff.has_value());
        if (recOff.has_value()) {
            const size_t offset = readBE32(buf, *recOff + 8);
            REPORTER_ASSERT(reporter, offset + 44 <= buf.size());
            if (offset + 44 <= buf.size()) {
                buf[offset + 18] = 0;
                buf[offset + 19] = 0;
                const int16_t headXMin = static_cast<int16_t>(readBE16(buf, offset + 36));
                const int16_t headYMin = static_cast<int16_t>(readBE16(buf, offset + 38));
                const int16_t headXMax = static_cast<int16_t>(readBE16(buf, offset + 40));
                const int16_t headYMax = static_cast<int16_t>(readBE16(buf, offset + 42));
                sk_sp<SkTypeface> tf = SkTypeface_Make_Fontations(
                        SkData::MakeWithCopy(buf.data(), buf.size()), SkFontArguments());
                REPORTER_ASSERT(reporter, tf && tf->getUnitsPerEm() == 0);
                if (tf) {
                    constexpr SkScalar kInvTextSize = 1.f / 2048.f;
                    const SkRect expected = SkRect::MakeLTRB(headXMin * kInvTextSize,
                                                             -headYMax * kInvTextSize,
                                                             headXMax * kInvTextSize,
                                                             -headYMin * kInvTextSize);
                    assertRectBitEqual("synthetic_upem_zero", tf->getBounds(), expected);
                }
            }
        }
    }

    // 2. Missing 'head' table: bounds are {0, -0, 0, -0} with exact sign bits.
    {
        std::vector<uint8_t> buf(baseData->bytes(), baseData->bytes() + baseData->size());
        std::optional<size_t> recOff = findTableRecord(buf, "head");
        REPORTER_ASSERT(reporter, recOff.has_value());
        if (recOff.has_value()) {
            buf[*recOff] = 'x';
            buf[*recOff + 1] = 'x';
            buf[*recOff + 2] = 'x';
            buf[*recOff + 3] = 'x';
            sortSfntRecords(buf);
        }
        sk_sp<SkTypeface> tf = SkTypeface_Make_Fontations(
                SkData::MakeWithCopy(buf.data(), buf.size()), SkFontArguments());
        checkParity("synthetic_missing_head", tf, true);
        if (tf) {
            assertRectBitEqual("synthetic_missing_head_zeros",
                               tf->getBounds(),
                               SkRect::MakeLTRB(0.f, -0.f, 0.f, -0.f));
        }
    }

    // 3. 0-byte 'fvar' table (bounds remain valid) vs non-empty 'fvar' table (bounds invalid).
    for (bool zeroLen : {true, false}) {
        std::vector<uint8_t> buf(baseData->bytes(), baseData->bytes() + baseData->size());
        std::optional<size_t> recOff = findTableRecord(buf, "name");
        REPORTER_ASSERT(reporter, recOff.has_value());
        if (recOff.has_value()) {
            buf[*recOff] = 'f';
            buf[*recOff + 1] = 'v';
            buf[*recOff + 2] = 'a';
            buf[*recOff + 3] = 'r';
            if (zeroLen) {
                buf[*recOff + 12] = buf[*recOff + 13] = buf[*recOff + 14] = buf[*recOff + 15] = 0;
            }
            sortSfntRecords(buf);
        }
        sk_sp<SkTypeface> tf = SkTypeface_Make_Fontations(
                SkData::MakeWithCopy(buf.data(), buf.size()), SkFontArguments());
        checkParity(zeroLen ? "synthetic_fvar_zero_len" : "synthetic_fvar_nonempty", tf, zeroLen);
    }
}

// Verifies that caching hinting_reliant() per SkTypeface_Fontations matches a fresh typeface
// bit-for-bit across repeated strikes and hinting modes, for both a plain TrueType face and a
// synthetic hinting-reliant ("DFKai-SB") copy whose 'name' table forces hinting under kNone.
DEF_TEST(Fontations_HintingReliantCache, reporter) {
    sk_sp<SkData> hintgaspData = GetResourceAsData("fonts/hintgasp.ttf");
    REPORTER_ASSERT(reporter, hintgaspData != nullptr);
    if (!hintgaspData) {
        return;
    }

    // Patch "hintgasp" -> "DFKai-SB" (same 8-char length, listed in skrifa's HINT_RELIANT_NAMES)
    // within the SFNT 'name' table so the synthetic copy takes the hinting_reliant() == true path.
    auto makeTrickyCopy = [&](const SkData& src) -> sk_sp<SkData> {
        std::vector<uint8_t> buf(src.bytes(), src.bytes() + src.size());
        auto be16 = [&](size_t o) -> uint16_t { return (uint16_t(buf[o]) << 8) | buf[o + 1]; };
        auto be32 = [&](size_t o) -> uint32_t { return (uint32_t(be16(o)) << 16) | be16(o + 2); };
        size_t nameOff = 0, nameLen = 0;
        if (buf.size() >= 12) {
            const size_t numTables = be16(4);
            for (size_t i = 0; i < numTables && 12 + (i + 1) * 16 <= buf.size(); ++i) {
                const size_t rec = 12 + i * 16;
                if (std::memcmp(buf.data() + rec, "name", 4) == 0) {
                    nameOff = be32(rec + 8);
                    nameLen = be32(rec + 12);
                    break;
                }
            }
        }
        REPORTER_ASSERT(reporter,
                        nameLen > 0 && nameOff <= buf.size() && nameLen <= buf.size() - nameOff);
        if (nameLen == 0 || nameOff > buf.size() || nameLen > buf.size() - nameOff) {
            return nullptr;
        }
        auto replaceInName = [&](const uint8_t* from, const uint8_t* to, size_t len) {
            int count = 0;
            for (size_t i = nameOff; i + len <= nameOff + nameLen; ++i) {
                if (std::memcmp(buf.data() + i, from, len) == 0) {
                    std::memcpy(buf.data() + i, to, len);
                    ++count;
                }
            }
            return count;
        };
        static constexpr uint8_t kOrigAscii[] = {'h', 'i', 'n', 't', 'g', 'a', 's', 'p'};
        static constexpr uint8_t kTrickyAscii[] = {'D', 'F', 'K', 'a', 'i', '-', 'S', 'B'};
        static constexpr uint8_t kOrigUtf16[] = {
                0, 'h', 0, 'i', 0, 'n', 0, 't', 0, 'g', 0, 'a', 0, 's', 0, 'p'};
        static constexpr uint8_t kTrickyUtf16[] = {
                0, 'D', 0, 'F', 0, 'K', 0, 'a', 0, 'i', 0, '-', 0, 'S', 0, 'B'};
        REPORTER_ASSERT(reporter, replaceInName(kOrigAscii, kTrickyAscii, sizeof(kOrigAscii)) > 0);
        REPORTER_ASSERT(reporter, replaceInName(kOrigUtf16, kTrickyUtf16, sizeof(kOrigUtf16)) > 0);
        return SkData::MakeWithCopy(buf.data(), buf.size());
    };

    sk_sp<SkData> trickyData = makeTrickyCopy(*hintgaspData);
    sk_sp<SkTypeface> normalTf = SkTypeface_Make_Fontations(hintgaspData, SkFontArguments());
    sk_sp<SkTypeface> trickyTf =
            trickyData ? SkTypeface_Make_Fontations(trickyData, SkFontArguments()) : nullptr;
    REPORTER_ASSERT(reporter, normalTf && trickyTf);
    if (!normalTf || !trickyTf) {
        return;
    }

    const int n = std::min(normalTf->countGlyphs(), 24);
    std::vector<SkGlyphID> glyphs(n);
    for (int i = 0; i < n; ++i) {
        glyphs[i] = static_cast<SkGlyphID>(i);
    }
    auto measure = [&](const sk_sp<SkTypeface>& tf,
                       SkScalar size,
                       SkFontHinting hinting,
                       std::vector<SkScalar>& widths,
                       std::vector<SkRect>& bounds) {
        SkFont font(tf, size);
        font.setHinting(hinting);
        font.setLinearMetrics(hinting == SkFontHinting::kNone);
        font.setEdging(SkFont::Edging::kAntiAlias);
        widths.resize(glyphs.size());
        bounds.resize(glyphs.size());
        font.getWidthsBounds(glyphs, widths, bounds, nullptr);
    };

    // Confirm the synthetic tricky copy forces hinted metrics under kNone+linear.
    std::vector<SkScalar> normW, trickyW;
    std::vector<SkRect> normB, trickyB;
    measure(normalTf, 13.f, SkFontHinting::kNone, normW, normB);
    measure(trickyTf, 13.f, SkFontHinting::kNone, trickyW, trickyB);
    const bool differs =
            std::memcmp(normW.data(), trickyW.data(), normW.size() * sizeof(SkScalar)) != 0 ||
            std::memcmp(normB.data(), trickyB.data(), normB.size() * sizeof(SkRect)) != 0;
    REPORTER_ASSERT(reporter, differs, "Expected synthetic hinting-reliant font to force hinting");

    struct FaceCase {
        const char* label;
        sk_sp<SkData> data;
        sk_sp<SkTypeface> sharedTf;
    };
    const FaceCase kFaces[] = {
            {"hintgasp_normal", hintgaspData, normalTf},
            {"hintgasp_tricky", trickyData, trickyTf},
    };
    for (const FaceCase& fc : kFaces) {
        for (SkFontHinting hinting :
             {SkFontHinting::kNone, SkFontHinting::kSlight, SkFontHinting::kNormal}) {
            for (SkScalar size : {11.f, 14.f, 18.f, 24.f}) {
                std::vector<SkScalar> cachedW, freshW;
                std::vector<SkRect> cachedB, freshB;
                measure(fc.sharedTf, size, hinting, cachedW, cachedB);
                sk_sp<SkTypeface> freshTf = SkTypeface_Make_Fontations(fc.data, SkFontArguments());
                REPORTER_ASSERT(reporter, freshTf != nullptr);
                if (!freshTf) {
                    continue;
                }
                measure(freshTf, size, hinting, freshW, freshB);
                REPORTER_ASSERT(reporter,
                                std::memcmp(cachedW.data(),
                                            freshW.data(),
                                            cachedW.size() * sizeof(SkScalar)) == 0 &&
                                        std::memcmp(cachedB.data(),
                                                    freshB.data(),
                                                    cachedB.size() * sizeof(SkRect)) == 0,
                                "%s: cached vs fresh mismatch at size=%g hinting=%d",
                                fc.label,
                                size,
                                static_cast<int>(hinting));
            }
        }
    }
}

DEF_TEST(Fontations_GlyphAdvanceParity, reporter) {
    struct FontCase {
        const char* resource;
        SkFourByteTag axisTag;
        float axisValue;
        bool checkPositiveSpace;
        bool enableEmbeddedBitmaps;
        float expectedGid0Advance;  // If > 0, assert exact advance for gid 0 (when !skewed).
        int positiveFallbackGid;    // If >= 0, assert advance > 0 for this glyph (COLR/bitmap).
    };
    static constexpr FontCase kCases[] = {
            {kFontResource, 0, 0.0f, false, false, 0.0f, -1},
            {kNoCapHeightResource, 0, 0.0f, true, false, 0.0f, -1},
            {"fonts/Roboto-Regular.ttf", 0, 0.0f, true, false, 0.0f, -1},
            {"fonts/hintgasp.ttf", 0, 0.0f, false, false, 0.0f, -1},
            {"fonts/7630.otf", 0, 0.0f, false, false, 0.0f, -1},
            {kVariableCollectionResource, 0, 0.0f, false, false, 0.0f, -1},
            {kVariableCollectionResource,
             SkSetFourByteTag('w', 'g', 'h', 't'),
             700.0f,
             false,
             false,
             0.0f,
             -1},
            {kVariableResource, 0, 0.0f, false, false, 0.0f, 8},
            {"fonts/Variable.ttf",
             SkSetFourByteTag('w', 'g', 'h', 't'),
             600.0f,
             false,
             false,
             0.0f,
             -1},
            {"fonts/cbdt.ttf", 0, 0.0f, false, false, 12.0f, 1},
            {"fonts/sbix.ttf", 0, 0.0f, false, false, 0.0f, 0},
            {"fonts/ebdt_glyf.ttf", 0, 0.0f, false, true, 12.0f, 1},
    };
    // MakeCanonicalized uses default SkSurfaceProps (kUnknown pixel geometry), which collapses
    // kSubpixelAntiAlias to kAntiAlias and kFull to kNormal.
    static constexpr SkFontHinting kHintings[] = {
            SkFontHinting::kNone,
            SkFontHinting::kSlight,
            SkFontHinting::kNormal,
    };
    static constexpr SkFont::Edging kEdgings[] = {
            SkFont::Edging::kAlias,
            SkFont::Edging::kAntiAlias,
    };

    auto makeTypeface = [](const sk_sp<SkData>& data, const FontCase& fc) {
        SkFontArguments args;
        SkFontArguments::VariationPosition::Coordinate coord{fc.axisTag, fc.axisValue};
        if (fc.axisTag != 0) {
            args.setVariationDesignPosition({&coord, 1});
        }
        return SkTypeface_Make_Fontations(data, args);
    };

    for (const FontCase& fc : kCases) {
        sk_sp<SkData> fontData = GetResourceAsData(fc.resource);
        REPORTER_ASSERT(reporter, fontData, "Missing test resource %s", fc.resource);
        if (!fontData) {
            continue;
        }
        sk_sp<SkTypeface> batchTf = makeTypeface(fontData, fc);
        REPORTER_ASSERT(reporter, batchTf, "Failed to create typeface for %s", fc.resource);
        if (!batchTf) {
            continue;
        }

        const int glyphCount = std::min(batchTf->countGlyphs(), 24);
        std::vector<SkGlyphID> glyphs;
        glyphs.reserve(static_cast<size_t>(glyphCount) + 2);
        for (int i = 0; i < glyphCount; ++i) {
            glyphs.push_back(static_cast<SkGlyphID>(i));
        }
        const SkGlyphID spaceGlyph = batchTf->unicharToGlyph(' ');
        if (spaceGlyph != 0 &&
            std::find(glyphs.begin(), glyphs.end(), spaceGlyph) == glyphs.end()) {
            glyphs.push_back(spaceGlyph);
        }
        // Exercise out-of-range glyph ID handling.
        const bool hasOob = batchTf->countGlyphs() < 65530;
        if (hasOob) {
            glyphs.push_back(static_cast<SkGlyphID>(batchTf->countGlyphs() + 1));
        }

        // Fresh single-glyph strikes use distinct SkTypefaceIDs to bypass SkStrikeCache.
        auto configureFont = [&](SkFont& font,
                                 SkFontHinting hinting,
                                 SkFont::Edging edging,
                                 bool linear,
                                 bool forceAutoHint,
                                 bool skewed) {
            font.setHinting(hinting);
            font.setEdging(edging);
            font.setLinearMetrics(linear);
            font.setForceAutoHinting(forceAutoHint);
            font.setEmbeddedBitmaps(fc.enableEmbeddedBitmaps);
            font.setSubpixel(hinting == SkFontHinting::kSlight || hinting == SkFontHinting::kNone);
            if (skewed) {
                font.setScaleX(1.25f);
                font.setSkewX(-0.2f);
            }
        };

        for (SkFontHinting hinting : kHintings) {
            for (SkFont::Edging edging : kEdgings) {
                for (bool linear : {false, true}) {
                    for (bool forceAutoHint : {false, true}) {
                        // Only run forceAutoHint / skewed matrix on a targeted subset to keep
                        // runtime tight while exercising both code paths.
                        if (forceAutoHint && (linear || edging != SkFont::Edging::kAntiAlias ||
                                              hinting != SkFontHinting::kNormal)) {
                            continue;
                        }
                        const bool skewed = (fc.axisTag != 0 && !forceAutoHint &&
                                             edging == SkFont::Edging::kAntiAlias &&
                                             hinting == SkFontHinting::kNone);
                        SkFont batchFont(batchTf, 16.0f);
                        configureFont(batchFont, hinting, edging, linear, forceAutoHint, skewed);

                        std::vector<SkScalar> batchWidths(glyphs.size(), -1.0f);
                        batchFont.getWidths(glyphs, batchWidths);

                        if (hasOob) {
                            REPORTER_ASSERT(reporter,
                                            batchWidths.back() == 0.0f,
                                            "Expected 0 advance for OOB glyph in %s, got %f",
                                            fc.resource,
                                            batchWidths.back());
                        }
                        // Pin Roboto-Regular.ttf gid 0 unhinted hmtx advance (908 * 16 / 2048 =
                        // 7.09375) whenever Fontations uses linear metrics (BW/kAlias with
                        // hinting != kNone forces mono hinting to 7.0).
                        if (!skewed && std::strcmp(fc.resource, "fonts/Roboto-Regular.ttf") == 0 &&
                            !batchWidths.empty()) {
                            const bool expectLinear = (linear || hinting == SkFontHinting::kNone) &&
                                                      (edging != SkFont::Edging::kAlias ||
                                                       hinting == SkFontHinting::kNone);
                            if (expectLinear) {
                                REPORTER_ASSERT(reporter,
                                                batchWidths[0] == 7.09375f,
                                                "Expected Roboto gid 0 advance 7.09375, got %f",
                                                batchWidths[0]);
                            }
                        }
                        if (!skewed && fc.expectedGid0Advance > 0.0f && !batchWidths.empty()) {
                            REPORTER_ASSERT(reporter,
                                            batchWidths[0] == fc.expectedGid0Advance,
                                            "Expected gid 0 advance %f for %s, got %f",
                                            fc.expectedGid0Advance,
                                            fc.resource,
                                            batchWidths[0]);
                        }
                        if (fc.positiveFallbackGid >= 0 &&
                            static_cast<size_t>(fc.positiveFallbackGid) < batchWidths.size()) {
                            REPORTER_ASSERT(
                                    reporter,
                                    batchWidths[fc.positiveFallbackGid] > 0.0f,
                                    "Expected positive advance for %s gid=%d hinting=%d, got %f",
                                    fc.resource,
                                    fc.positiveFallbackGid,
                                    static_cast<int>(hinting),
                                    batchWidths[fc.positiveFallbackGid]);
                        }

                        // Space glyph must retain a positive advance under all hinting modes
                        // (verifies fontations#905 zero-advance contourless glyph fallback).
                        if (fc.checkPositiveSpace && spaceGlyph != 0) {
                            SkScalar spaceWidth = 0.0f;
                            batchFont.getWidths({&spaceGlyph, 1}, {&spaceWidth, 1});
                            REPORTER_ASSERT(reporter,
                                            spaceWidth > 0.0f,
                                            "Expected positive space advance for %s hinting=%d",
                                            fc.resource,
                                            static_cast<int>(hinting));
                        }

                        // Verify every queried glyph against a fresh 1-glyph strike.
                        for (size_t idx = 0; idx < glyphs.size(); ++idx) {
                            sk_sp<SkTypeface> singleTf = makeTypeface(fontData, fc);
                            SkFont singleFont(singleTf, 16.0f);
                            configureFont(
                                    singleFont, hinting, edging, linear, forceAutoHint, skewed);
                            SkScalar singleWidth = -1.0f;
                            singleFont.getWidths({&glyphs[idx], 1}, {&singleWidth, 1});
                            REPORTER_ASSERT(
                                    reporter,
                                    std::memcmp(
                                            &batchWidths[idx], &singleWidth, sizeof(SkScalar)) == 0,
                                    "Advance mismatch for %s hinting=%d edging=%d linear=%d "
                                    "autoHint=%d gid=%u: %f vs %f",
                                    fc.resource,
                                    static_cast<int>(hinting),
                                    static_cast<int>(edging),
                                    linear,
                                    forceAutoHint,
                                    glyphs[idx],
                                    batchWidths[idx],
                                    singleWidth);
                        }
                    }
                }
            }
        }
    }

    // Exercise the undecodable-PNG bitmap early return in generateMetricsImpl(): corrupt all
    // PNG signatures in cbdt.ttf's 'CBDT' table so DeferredFromEncodedData returns null, and
    // verify the glyph falls back to its golden hmtx unhinted advance (800 * 16 / 1000 = 12.8f)
    // instead of 0 or the bitmap strike's 12.0f advance.
    sk_sp<SkData> cbdtData = GetResourceAsData("fonts/cbdt.ttf");
    REPORTER_ASSERT(reporter, cbdtData != nullptr);
    if (cbdtData) {
        std::vector<uint8_t> buf(cbdtData->bytes(), cbdtData->bytes() + cbdtData->size());
        auto be16 = [&](size_t o) -> uint16_t { return (uint16_t(buf[o]) << 8) | buf[o + 1]; };
        auto be32 = [&](size_t o) -> uint32_t { return (uint32_t(be16(o)) << 16) | be16(o + 2); };
        size_t cbdtOff = 0, cbdtLen = 0;
        if (buf.size() >= 12) {
            const size_t numTables = be16(4);
            for (size_t i = 0; i < numTables && 12 + (i + 1) * 16 <= buf.size(); ++i) {
                const size_t rec = 12 + i * 16;
                if (std::memcmp(buf.data() + rec, "CBDT", 4) == 0) {
                    cbdtOff = be32(rec + 8);
                    cbdtLen = be32(rec + 12);
                    break;
                }
            }
        }
        REPORTER_ASSERT(reporter,
                        cbdtLen > 0 && cbdtOff <= buf.size() && cbdtLen <= buf.size() - cbdtOff);
        if (cbdtLen > 0 && cbdtOff <= buf.size() && cbdtLen <= buf.size() - cbdtOff) {
            static constexpr uint8_t kPngSig[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
            int corrupted = 0;
            for (size_t i = cbdtOff; i + sizeof(kPngSig) <= cbdtOff + cbdtLen; ++i) {
                if (std::memcmp(buf.data() + i, kPngSig, sizeof(kPngSig)) == 0) {
                    buf[i] = 0x00;
                    ++corrupted;
                }
            }
            REPORTER_ASSERT(reporter, corrupted > 0);
            sk_sp<SkTypeface> corruptTf = SkTypeface_Make_Fontations(
                    SkData::MakeWithCopy(buf.data(), buf.size()), SkFontArguments());
            REPORTER_ASSERT(reporter, corruptTf != nullptr);
            if (corruptTf) {
                const SkGlyphID gid = 0;
                for (SkFontHinting hinting : kHintings) {
                    SkFont font(corruptTf, 16.0f);
                    font.setHinting(hinting);
                    SkScalar width = -1.0f;
                    SkRect bounds = SkRect::MakeWH(1.0f, 1.0f);
                    font.getWidthsBounds({&gid, 1}, {&width, 1}, {&bounds, 1}, nullptr);
                    REPORTER_ASSERT(reporter,
                                    bounds.isEmpty(),
                                    "Expected empty bounds on corrupt CBDT PNG (hinting=%d)",
                                    static_cast<int>(hinting));
                    REPORTER_ASSERT(reporter,
                                    SkScalarNearlyEqual(width, 12.8f, 0.01f),
                                    "Expected hmtx fallback advance ~12.8 on corrupt CBDT PNG "
                                    "(hinting=%d), got %f",
                                    static_cast<int>(hinting),
                                    width);
                }
            }
        }
    }
}
