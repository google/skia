/*
 * Copyright 2018 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "src/gpu/ganesh/mtl/GrMtlVaryingHandler.h"

#include "src/gpu/ganesh/GrShaderCaps.h"
#include "src/gpu/ganesh/glsl/GrGLSLProgramBuilder.h"
#include "src/gpu/ganesh/mtl/GrMtlTypesPriv.h"

#if !__has_feature(objc_arc)
#error This file must be compiled with Arc. Use -fobjc-arc flag
#endif

GR_NORETAIN_BEGIN

static void finalize_helper(GrMtlVaryingHandler::VarArray& vars,
                            [[maybe_unused]] int maxLocations,
                            [[maybe_unused]] int maxComponents) {
    int locationIndex = 0;

    SkDEBUGCODE(int componentCount = 0);
    for (GrShaderVar& var : vars.items()) {
        // Metal only allows scalars (including bool and char) and vectors as varyings
        SkASSERT(SkSLTypeVecLength(var.getType()) != -1);
        SkDEBUGCODE(componentCount += SkSLTypeVecLength(var.getType()));

        SkString location;
        location.appendf("location = %d", locationIndex);
        var.addLayoutQualifier(location.c_str());
        ++locationIndex;
    }
    SkASSERT(locationIndex <= maxLocations);
    SkASSERT(componentCount <= maxComponents);
}

void GrMtlVaryingHandler::onFinalize() {
    // Inter-stage varyings are checked in release builds by checkVaryingCounts() against
    // fMaxVaryings; vertex inputs and fragment outputs keep their pre-existing conservative bounds
    // (32 locations from macOS, 60 components from iOS).
    constexpr int kMaxNonVaryingLocations = 32;
    constexpr int kMaxNonVaryingComponents = 60;
    const int maxVaryings = fProgramBuilder->shaderCaps()->fMaxVaryings;
    finalize_helper(fVertexInputs, kMaxNonVaryingLocations, kMaxNonVaryingComponents);
    finalize_helper(fVertexOutputs, maxVaryings, maxVaryings * 4);
    finalize_helper(fFragInputs, maxVaryings, maxVaryings * 4);
    finalize_helper(fFragOutputs, kMaxNonVaryingLocations, kMaxNonVaryingComponents);
}

GR_NORETAIN_END
