/*
 * Copyright 2022 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "tests/Test.h"

#include "include/core/SkBlendMode.h"
#include "src/core/SkArenaAlloc.h"
#include "src/core/SkSLTypeShared.h"
#include "src/gpu/MaskFormat.h"
#include "src/gpu/Swizzle.h"
#include "src/gpu/graphite/BuiltInCodeSnippetID.h"
#include "src/gpu/graphite/Caps.h"
#include "src/gpu/graphite/ContextPriv.h"
#include "src/gpu/graphite/ContextUtils.h"
#include "src/gpu/graphite/PaintParamsKey.h"
#include "src/gpu/graphite/RenderPassDesc.h"
#include "src/gpu/graphite/Renderer.h"
#include "src/gpu/graphite/RendererProvider.h"
#include "src/gpu/graphite/RuntimeEffectDictionary.h"
#include "src/gpu/graphite/ShaderCodeDictionary.h"
#include "src/gpu/graphite/ShaderInfo.h"
#include "src/gpu/graphite/TextureFormat.h"
#include "src/gpu/graphite/layout/Attribute.h"

#include <string_view>

using namespace skgpu::graphite;

namespace {

void add_block(PaintParamsKeyBuilder* builder, int snippetID) {
    builder->beginBlock(snippetID);
    builder->endBlock();
}

PaintParamsKey create_key(const ShaderCodeDictionary* dict, int snippetID, SkArenaAlloc* arena) {
    PaintParamsKeyBuilder builder{dict};
    add_block(&builder, snippetID);

    AutoLockBuilderAsKey keyView{&builder};
    return keyView->clone(arena);
}

bool coeff_equal(SkBlendModeCoeff skCoeff, skgpu::BlendCoeff gpuCoeff) {
    switch(skCoeff) {
        case SkBlendModeCoeff::kZero: return skgpu::BlendCoeff::kZero == gpuCoeff;
        case SkBlendModeCoeff::kOne:  return skgpu::BlendCoeff::kOne == gpuCoeff;
        case SkBlendModeCoeff::kSC:   return skgpu::BlendCoeff::kSC == gpuCoeff;
        case SkBlendModeCoeff::kISC:  return skgpu::BlendCoeff::kISC == gpuCoeff;
        case SkBlendModeCoeff::kDC:   return skgpu::BlendCoeff::kDC == gpuCoeff;
        case SkBlendModeCoeff::kIDC:  return skgpu::BlendCoeff::kIDC == gpuCoeff;
        case SkBlendModeCoeff::kSA:   return skgpu::BlendCoeff::kSA == gpuCoeff;
        case SkBlendModeCoeff::kISA:  return skgpu::BlendCoeff::kISA == gpuCoeff;
        case SkBlendModeCoeff::kDA:   return skgpu::BlendCoeff::kDA == gpuCoeff;
        case SkBlendModeCoeff::kIDA:  return skgpu::BlendCoeff::kIDA == gpuCoeff;
        default:                      return false;
    }
}

} // anonymous namespace

// These are intended to be unit tests of the PaintParamsKeyBuilder and PaintParamsKey.
DEF_GRAPHITE_TEST_FOR_ALL_CONTEXTS(KeyWithInvalidCodeSnippetIDTest, reporter, context,
                                   CtsEnforcement::kApiLevel_202404) {
    SkArenaAlloc arena{256};
    ShaderCodeDictionary* dict = context->priv().shaderCodeDictionary();
    const Caps* caps = context->priv().caps();

    // A builder without any data is invalid. The Builder and the PaintParamKeys can include
    // invalid IDs without themselves becoming invalid. Normally adding an invalid ID triggers an
    // assert in debug builds, since the properly functioning key system should never encounter an
    // invalid ID.
    PaintParamsKeyBuilder builder(dict);
    AutoLockBuilderAsKey keyView{&builder};
    REPORTER_ASSERT(reporter, !keyView->isValid());
    REPORTER_ASSERT(reporter, !PaintParamsKey::Invalid().isValid());

    // However, if the program gets in a malformed state on release builds, the key
    // could contain an invalid ID. In that case the invalid snippet IDs are detected when
    // reconstructing the key into an effect tree for SkSL generation. To test this, we manually
    // construct an invalid span and test that it returns a null shader node tree when treated as
    // a PaintParamsKey.
    // NOTE: This is intentionally abusing memory to create a corrupt scenario and is dependent on
    // the structure of PaintParamsKey (just SkSpan<const int32_t>).
    int32_t invalidKeyData[3] = {(int32_t) BuiltInCodeSnippetID::kSolidColorShader,
                                 SkKnownRuntimeEffects::kSkiaBuiltInReservedCnt - 1,
                                 (int32_t) BuiltInCodeSnippetID::kFixedBlend_Src};
    SkSpan<const int32_t> invalidKeySpan{invalidKeyData, std::size(invalidKeyData)*sizeof(int32_t)};
    const PaintParamsKey* fakeKey = reinterpret_cast<const PaintParamsKey*>(&invalidKeySpan);
    const RuntimeEffectDictionary rteDict;
    REPORTER_ASSERT(reporter, fakeKey->getRootNodes(caps, dict, &rteDict, &arena, 0,
                                                    /*canLiftCoords=*/true).fRoots.empty());
}

DEF_GRAPHITE_TEST_FOR_ALL_CONTEXTS(KeyEqualityChecksSnippetID, reporter, context,
                                   CtsEnforcement::kApiLevel_202404) {
    SkArenaAlloc arena{256};
    ShaderCodeDictionary* dict = context->priv().shaderCodeDictionary();

    PaintParamsKey keyA = create_key(dict, (int) BuiltInCodeSnippetID::kSolidColorShader, &arena);
    PaintParamsKey keyB = create_key(dict, (int) BuiltInCodeSnippetID::kSolidColorShader, &arena);
    PaintParamsKey keyC = create_key(dict, (int) BuiltInCodeSnippetID::kRGBPaintColor, &arena);

    // Verify that keyA matches keyB, and that it does not match keyC.
    REPORTER_ASSERT(reporter, keyA == keyB);
    REPORTER_ASSERT(reporter, keyA != keyC);
    REPORTER_ASSERT(reporter, !(keyA == keyC));
    REPORTER_ASSERT(reporter, !(keyA != keyB));
}

DEF_GRAPHITE_TEST_FOR_ALL_CONTEXTS(ShaderInfoDetectsFixedFunctionBlend, reporter, context,
                                   CtsEnforcement::kApiLevel_202404) {
    ShaderCodeDictionary* dict = context->priv().shaderCodeDictionary();
    const Caps* caps = context->priv().caps();

    // Iterate over all coeff modes, plus one extra iteration to handle the manually clamped kPlus
    for (int bm = 0; bm <= (int) SkBlendMode::kLastCoeffMode + 1; ++bm) {
        SkBlendMode mode = bm > (int) SkBlendMode::kLastCoeffMode ? SkBlendMode::kPlus
                                                                  : static_cast<SkBlendMode>(bm);
        TextureFormat format = bm > (int) SkBlendMode::kLastCoeffMode ? TextureFormat::kRGBA16F
                                                                      : TextureFormat::kRGBA8;

        PaintParamsKeyBuilder builder(dict);
        // Use a solid color as the 1st root node; the 2nd root node represents the final blend.
        builder.addRootBlockHeader(RootBlockType::kSrcColor);
        add_block(&builder, (int) BuiltInCodeSnippetID::kSolidColorShader);
        builder.addRootBlockHeader(RootBlockType::kFinalBlend);
        add_block(&builder, (int) mode + kFixedBlendIDOffset);
        UniquePaintParamsID paintID = dict->findOrCreate(&builder);

        const RenderStep* renderStep = &context->priv().rendererProvider()->nonAABounds()->step(0);
        bool dstReadRequired = !CanUseHardwareBlending(caps, format, mode, renderStep->coverage());

        RenderPassDesc rpDesc;
        rpDesc.fColorAttachment.fFormat = format;
        rpDesc.fWriteSwizzle = skgpu::Swizzle::RGBA();
        rpDesc.fSampleCount = SampleCount::k1;
        rpDesc.fDstReadStrategy = dstReadRequired ? caps->getDstReadStrategy()
                                                  : DstReadStrategy::kNoneRequired;

        // ShaderInfo expects to receive a concrete determination of dstReadStrategy based upon
        // whether a dst read is needed. Therefore, we need to decide whether to pass in the
        // dstReadStrategy reported by caps OR DstReadStrategy::kNoneRequired.
        std::unique_ptr<ShaderInfo> shaderInfo =
                ShaderInfo::Make(caps,
                                 dict,
                                 /*rteDict=*/nullptr,
                                 rpDesc,
                                 renderStep,
                                 paintID);

        SkBlendMode expectedBM = mode;
        if (expectedBM == SkBlendMode::kPlus &&
            (!TextureFormatAutoClamps(format) ||
             caps->getDstReadStrategy() != DstReadStrategy::kTextureCopy)) {
            // The kPlus "coefficient" blend mode in non-clamping render targets triggers shader
            // blending to add a clamping. HW kPlus blending is an approximation when there's
            // coverage, so shader blending is used when no dst copy is required.
            // Shader-based blending always uses kSrc HW blending.
            expectedBM = SkBlendMode::kSrc;
        }
        SkBlendModeCoeff expectedSrc, expectedDst;
        REPORTER_ASSERT(reporter, SkBlendMode_AsCoeff(expectedBM, &expectedSrc, &expectedDst));
        REPORTER_ASSERT(reporter, coeff_equal(expectedSrc, shaderInfo->blendInfo().fSrcBlend));
        REPORTER_ASSERT(reporter, coeff_equal(expectedDst, shaderInfo->blendInfo().fDstBlend));

        REPORTER_ASSERT(reporter, shaderInfo->blendInfo().fEquation == skgpu::BlendEquation::kAdd);
        REPORTER_ASSERT(reporter,
                        shaderInfo->blendInfo().fBlendConstant == SK_PMColor4fTRANSPARENT);

        bool expectedWriteColor = BlendModifiesDst(skgpu::BlendEquation::kAdd,
                                                   shaderInfo->blendInfo().fSrcBlend,
                                                   shaderInfo->blendInfo().fDstBlend);
        REPORTER_ASSERT(reporter, shaderInfo->blendInfo().fWritesColor == expectedWriteColor);
    }
}

// Verify that all Graphite text RenderSteps pass the glyph atlas page index (and maskFormat for
// BitmapText) as flat integer varyings so perspective interpolation cannot introduce O(1) error
// under extreme clip-space w ratios (b/584277338).
DEF_GRAPHITE_TEST_FOR_ALL_CONTEXTS(TextRenderStepAtlasIndexInterpolation,
                                   reporter,
                                   context,
                                   CtsEnforcement::kNextRelease) {
    const Caps* caps = context->priv().caps();
    ShaderCodeDictionary* dict = context->priv().shaderCodeDictionary();
    const RendererProvider* rp = context->priv().rendererProvider();

    auto findVarying = [](const RenderStep* step, std::string_view name) -> const Varying* {
        for (const Varying& v : step->varyings()) {
            if (name == v.name()) {
                return &v;
            }
        }
        return nullptr;
    };

    PaintParamsKeyBuilder solidBuilder{dict};
    solidBuilder.addRootBlockHeader(RootBlockType::kSrcColor);
    add_block(&solidBuilder, (int) BuiltInCodeSnippetID::kSolidColorShader);
    solidBuilder.addRootBlockHeader(RootBlockType::kFinalBlend);
    add_block(&solidBuilder, (int) SkBlendMode::kSrcOver + kFixedBlendIDOffset);
    UniquePaintParamsID solidPaintID = dict->findOrCreate(&solidBuilder);

    PaintParamsKeyBuilder primColorBuilder{dict};
    primColorBuilder.addRootBlockHeader(RootBlockType::kSrcColor);
    add_block(&primColorBuilder, (int) BuiltInCodeSnippetID::kPrimitiveColor);
    primColorBuilder.addRootBlockHeader(RootBlockType::kFinalBlend);
    add_block(&primColorBuilder, (int) SkBlendMode::kSrcOver + kFixedBlendIDOffset);
    UniquePaintParamsID primColorPaintID = dict->findOrCreate(&primColorBuilder);

    struct TestCase {
        const RenderStep* fStep;
        bool fIsBitmapText;
        UniquePaintParamsID fPaintID;
    };
    const TestCase cases[] = {
        {&rp->bitmapText(/*useLCDText=*/false, skgpu::MaskFormat::kA8)->step(0),
         true, solidPaintID},
        {&rp->bitmapText(/*useLCDText=*/true, skgpu::MaskFormat::kA565)->step(0),
         true, solidPaintID},
        {&rp->bitmapText(/*useLCDText=*/false, skgpu::MaskFormat::kARGB)->step(0),
         true, primColorPaintID},
        {&rp->sdfText(/*useLCDText=*/false)->step(0), false, solidPaintID},
        {&rp->sdfText(/*useLCDText=*/true)->step(0), false, solidPaintID},
    };

    for (const TestCase& tc : cases) {
        skiatest::ReporterContext ctx(reporter, tc.fStep->name());

        const Varying* texIndex = findVarying(tc.fStep, "texIndex");
        REPORTER_ASSERT(reporter,
                        texIndex != nullptr &&
                        texIndex->gpuType() == SkSLType::kInt &&
                        texIndex->interpolation() == Interpolation::kFlat);

        const Varying* maskFormat = findVarying(tc.fStep, "maskFormat");
        REPORTER_ASSERT(reporter,
                        tc.fIsBitmapText
                                ? (maskFormat != nullptr &&
                                   maskFormat->gpuType() == SkSLType::kInt &&
                                   maskFormat->interpolation() == Interpolation::kFlat)
                                : maskFormat == nullptr);

        RenderPassDesc rpDesc;
        rpDesc.fColorAttachment.fFormat = TextureFormat::kRGBA8;
        rpDesc.fWriteSwizzle = skgpu::Swizzle::RGBA();
        rpDesc.fSampleCount = SampleCount::k1;
        rpDesc.fDstReadStrategy =
                CanUseHardwareBlending(caps, TextureFormat::kRGBA8, SkBlendMode::kSrcOver,
                                       tc.fStep->coverage())
                        ? DstReadStrategy::kNoneRequired
                        : caps->getDstReadStrategy();

        std::unique_ptr<ShaderInfo> shaderInfo = ShaderInfo::Make(caps,
                                                                  dict,
                                                                  /*rteDict=*/nullptr,
                                                                  rpDesc,
                                                                  tc.fStep,
                                                                  tc.fPaintID);
        REPORTER_ASSERT(reporter, shaderInfo != nullptr);

        const std::string& vertSkSL = shaderInfo->vertexSkSL();
        const std::string& fragSkSL = shaderInfo->fragmentSkSL();

        REPORTER_ASSERT(reporter, vertSkSL.find("out flat int texIndex;") != std::string::npos);
        REPORTER_ASSERT(reporter,
                        vertSkSL.find("texIndex = int(indexAndFlags.x);") != std::string::npos);
        REPORTER_ASSERT(reporter, fragSkSL.find("in flat int texIndex;") != std::string::npos);
        REPORTER_ASSERT(reporter, fragSkSL.find("texIndex + 0.5") == std::string::npos);

        REPORTER_ASSERT(reporter,
                        (vertSkSL.find("out flat int maskFormat;") != std::string::npos) ==
                                tc.fIsBitmapText);
        REPORTER_ASSERT(reporter,
                        (fragSkSL.find("in flat int maskFormat;") != std::string::npos) ==
                                tc.fIsBitmapText);
    }
}

// TODO: Add unit tests for converting a complex key to a ShaderInfo
