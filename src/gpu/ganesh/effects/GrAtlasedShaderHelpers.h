/*
 * Copyright 2017 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#ifndef GrAtlasedShaderHelpers_DEFINED
#define GrAtlasedShaderHelpers_DEFINED

#include "include/private/SkAssert.h"
#include "src/core/SkSLTypeShared.h"
#include "src/gpu/SkBackingFit.h"
#include "src/gpu/ganesh/GrGeometryProcessor.h"
#include "src/gpu/ganesh/GrShaderCaps.h"
#include "src/gpu/ganesh/glsl/GrGLSLFragmentShaderBuilder.h"
#include "src/gpu/ganesh/glsl/GrGLSLVarying.h"
#include "src/gpu/ganesh/glsl/GrGLSLVertexGeoBuilder.h"

static inline GrGLSLVaryingHandler::Interpolation atlas_safe_flat_interpolation(
        const GrShaderCaps& shaderCaps, bool usesPerspective) {
    using Interpolation = GrGLSLVaryingHandler::Interpolation;
    // On ANGLE there is a significant cost to using an int or flat varying, so we normally allow
    // smooth interpolation via kCanBeFlat. However, under perspective interpolation with extreme
    // clip-space w ratios or nearly collinear triangles, float interpolation can produce O(1) error
    // in TexIndex that defeats the +0.5 rounding guard and selects a different atlas page.
    // Similarly it can corrupt the bounds used to clamp to specific glyphs. Force flat
    // interpolation if supported when there is perspective to avoid that.
    return (usesPerspective && shaderCaps.fFlatInterpolationSupport)
                   ? Interpolation::kMustBeFlat
                   : Interpolation::kCanBeFlat;
}

static inline GrGLSLVaryingHandler::Interpolation atlas_index_interpolation(
        const GrShaderCaps& shaderCaps, int numTextureSamplers, bool usesPerspective) {
    using Interpolation = GrGLSLVaryingHandler::Interpolation;
    // For the atlas index, it can skip being forced to flat if there is only a single texture page
    // since the index isn't used then.
    if (numTextureSamplers == 1) {
        return Interpolation::kCanBeFlat;
    }
    return atlas_safe_flat_interpolation(shaderCaps, usesPerspective);
}

static inline void append_index_uv_varyings(GrGeometryProcessor::ProgramImpl::EmitArgs& args,
                                            int numTextureSamplers,
                                            const char* inTexCoordsName,
                                            const char* inTexBoundsName,
                                            const char* atlasDimensionsInvName,
                                            GrGLSLVarying* uv,
                                            GrGLSLVarying* texIdx,
                                            GrGLSLVarying* texBounds,
                                            GrGLSLVarying* st,
                                            bool usesPerspective) {
    // This extracts the texture index and texel coordinates from the same variable
    // Packing structure: texel coordinates have the 2-bit texture page encoded in bits 13 & 14 of
    // the x coordinate. It would be nice to use bits 14 and 15, but iphone6 has problem with those
    // bits when in gles. Iphone6 works fine with bits 14 and 15 in metal.
    if (args.fShaderCaps->fIntegerSupport) {
        if (numTextureSamplers <= 1) {
            args.fVertBuilder->codeAppendf(
                "int texIdx = 0;"
                "float2 unormTexCoords = float2(%s.x, %s.y);"
           , inTexCoordsName, inTexCoordsName);
        } else {
            args.fVertBuilder->codeAppendf(
                "int2 coords = int2(%s.x, %s.y);"
                "int texIdx = coords.x >> 13;"
                "float2 unormTexCoords = float2(coords.x & 0x1FFF, coords.y);"
            , inTexCoordsName, inTexCoordsName);
        }
    } else {
        if (numTextureSamplers <= 1) {
            args.fVertBuilder->codeAppendf(
                "float texIdx = 0;"
                "float2 unormTexCoords = float2(%s.x, %s.y);"
            , inTexCoordsName, inTexCoordsName);
        } else {
            args.fVertBuilder->codeAppendf(
                "float2 coord = float2(%s.x, %s.y);"
                "float texIdx = floor(coord.x * exp2(-13));"
                "float2 unormTexCoords = float2(coord.x - texIdx * exp2(13), coord.y);"
            , inTexCoordsName, inTexCoordsName);
        }
    }

    // Multiply by 1/atlasDimensions to get normalized texture coordinates
    uv->reset(SkSLType::kFloat2);
    args.fVaryingHandler->addVarying("TextureCoords", uv);
    args.fVertBuilder->codeAppendf(
            "%s = unormTexCoords * %s;", uv->vsOut(), atlasDimensionsInvName);

    // Calculate normalized clamp bounds for the glyph in the atlas, inset by skgpu::kLinearInset
    // (capped at half the padded size so min <= max for 1px glyphs) to prevent sampling outside
    // the entry or touching an outer row or column with a weight of 0 when linear filtering.
    static_assert(skgpu::kLinearInset == 0.5f + 1.0f / 256.0f);
    texBounds->reset(SkSLType::kFloat4);
    args.fVaryingHandler->addVarying(
            "TextureBounds",
            texBounds,
            atlas_safe_flat_interpolation(*args.fShaderCaps, usesPerspective));
    args.fVertBuilder->codeAppendf(
            "float4 atlasBounds = float4(%s);"
            "float2 clampInset = min(0.5 * (atlasBounds.zw - atlasBounds.xy),"
                                    "float2(0.5 + 1.0 / 256.0));"
            "%s = float4(atlasBounds.xy + clampInset, atlasBounds.zw - clampInset) * %s.xyxy;",
            inTexBoundsName, texBounds->vsOut(), atlasDimensionsInvName);

    // On ANGLE there is a significant cost to using an int varying. We don't know of any case where
    // it is worse to use a float so for now we always do.
    texIdx->reset(SkSLType::kFloat);
    // If we computed the local var "texIdx" as an int we will need to cast it to float
    const char* cast = args.fShaderCaps->fIntegerSupport ? "float" : "";
    args.fVaryingHandler->addVarying(
            "TexIndex",
            texIdx,
            atlas_index_interpolation(*args.fShaderCaps, numTextureSamplers, usesPerspective));
    args.fVertBuilder->codeAppendf("%s = %s(texIdx);", texIdx->vsOut(), cast);

    if (st) {
        st->reset(SkSLType::kFloat2);
        args.fVaryingHandler->addVarying("IntTextureCoords", st);
        args.fVertBuilder->codeAppendf("%s = unormTexCoords;", st->vsOut());
    }
}

static inline void append_multitexture_lookup(GrGeometryProcessor::ProgramImpl::EmitArgs& args,
                                              int numTextureSamplers,
                                              const GrGLSLVarying& texIdx,
                                              const GrGLSLVarying& texBounds,
                                              const char* coordName,
                                              const char* colorName) {
    SkASSERT(numTextureSamplers > 0);
    // This shouldn't happen, but will avoid a crash if it does
    if (numTextureSamplers <= 0) {
        args.fFragBuilder->codeAppendf("%s = float4(1);", colorName);
        return;
    }

    args.fFragBuilder->codeAppendf("float2 clampedCoord = clamp(%s, %s.xy, %s.zw);",
                                   coordName, texBounds.fsIn(), texBounds.fsIn());

    // conditionally load from the indexed texture sampler
    for (int i = 0; i < numTextureSamplers-1; ++i) {
        // Add 1/2 and cast to an int to ensure floating point error during interpolation doesn't
        // cause incorrect atlas lookups (these varyings are marked kCanBeFlat, but that leaves
        // the possibility that they may still be interpolated).
        args.fFragBuilder->codeAppendf("if (int(%s + 0.5) == %d) { %s = ",
                                       texIdx.fsIn(), i, colorName);
        args.fFragBuilder->appendTextureLookup(args.fTexSamplers[i],
                                               "clampedCoord");
        args.fFragBuilder->codeAppend("; } else ");
    }
    args.fFragBuilder->codeAppendf("{ %s = ", colorName);
    args.fFragBuilder->appendTextureLookup(args.fTexSamplers[numTextureSamplers - 1],
                                           "clampedCoord");
    args.fFragBuilder->codeAppend("; }");
}

// Special lookup function for sdf lcd -- avoids duplicating conditional logic three times
static inline void append_multitexture_lookup_lcd(GrGeometryProcessor::ProgramImpl::EmitArgs& args,
                                                  int numTextureSamplers,
                                                  const GrGLSLVarying& texIdx,
                                                  const GrGLSLVarying& texBounds,
                                                  const char* coordName,
                                                  const char* offsetName,
                                                  const char* distanceName) {
    SkASSERT(numTextureSamplers > 0);
    // This shouldn't happen, but will avoid a crash if it does
    if (numTextureSamplers <= 0) {
        args.fFragBuilder->codeAppendf("%s = half3(1);", distanceName);
        return;
    }

    args.fFragBuilder->codeAppendf(
            "float2 tc0 = clamp(%s - %s, %s.xy, %s.zw);"
            "float2 tc1 = clamp(%s, %s.xy, %s.zw);"
            "float2 tc2 = clamp(%s + %s, %s.xy, %s.zw);",
            coordName, offsetName, texBounds.fsIn(), texBounds.fsIn(),
            coordName, texBounds.fsIn(), texBounds.fsIn(),
            coordName, offsetName, texBounds.fsIn(), texBounds.fsIn());

    auto appendLookup = [&](int page) {
        // red is distance to left offset
        args.fFragBuilder->codeAppendf("%s.x = ", distanceName);
        args.fFragBuilder->appendTextureLookup(args.fTexSamplers[page], "tc0");
        args.fFragBuilder->codeAppend(".r;");

        // green is distance to uv center
        args.fFragBuilder->codeAppendf("%s.y = ", distanceName);
        args.fFragBuilder->appendTextureLookup(args.fTexSamplers[page], "tc1");
        args.fFragBuilder->codeAppend(".r;");

        // blue is distance to right offset
        args.fFragBuilder->codeAppendf("%s.z = ", distanceName);
        args.fFragBuilder->appendTextureLookup(args.fTexSamplers[page], "tc2");
        args.fFragBuilder->codeAppend(".r;");
    };

    // conditionally load from the indexed texture sampler
    for (int i = 0; i < numTextureSamplers - 1; ++i) {
        args.fFragBuilder->codeAppendf("if (int(%s + 0.5) == %d) {", texIdx.fsIn(), i);
        appendLookup(i);
        args.fFragBuilder->codeAppend("} else ");
    }
    // Last lookup is unconditional, which avoids non-uniform sampling when numTextureSamplers==1
    // The appended { and } either form the else block around appendLookup's statements or creates
    // a plain scoping block when numTextureSamplers == 1
    args.fFragBuilder->codeAppend("{");
    appendLookup(numTextureSamplers - 1);
    args.fFragBuilder->codeAppend("}");
}

#endif
