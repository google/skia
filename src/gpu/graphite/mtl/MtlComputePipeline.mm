/*
 * Copyright 2022 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "src/gpu/graphite/mtl/MtlComputePipeline.h"

#include "include/gpu/GpuTypes.h"
#include "include/gpu/ShaderErrorHandler.h"
#include "include/private/SkAssert.h"
#include "include/private/SkLog.h"
#include "src/gpu/graphite/Caps.h"
#include "src/gpu/graphite/ComputePipelineDesc.h"
#include "src/gpu/graphite/ContextUtils.h"
#include "src/gpu/graphite/ResourceProvider.h"
#include "src/gpu/graphite/compute/ComputeStep.h"
#include "src/gpu/graphite/mtl/MtlGraphiteUtils.h"
#include "src/gpu/graphite/mtl/MtlSharedContext.h"
#include "src/gpu/mtl/MtlUtilsPriv.h"
#include "src/sksl/SkSLCompiler.h"
#include "src/sksl/SkSLProgramKind.h"
#include "src/sksl/SkSLProgramSettings.h"
#include "src/sksl/codegen/SkSLNativeShader.h"
#include "src/sksl/ir/SkSLProgram.h"

namespace skgpu::graphite {

// static
sk_sp<MtlComputePipeline> MtlComputePipeline::Make(const MtlSharedContext* sharedContext,
                                                   const ComputePipelineDesc& pipelineDesc) {
    const Caps* caps = sharedContext->caps();
    const ComputeStep* step = pipelineDesc.computeStep();
    SkASSERT(step->matchesCaps(caps));
    SkASSERT(step->isValid());

    sk_cfp<id<MTLLibrary>> library;
    std::string entryPointName;
    ShaderErrorHandler* errorHandler = caps->shaderErrorHandler();
    if (step->supportsNativeShader()) {
        auto nativeShader = step->nativeShaderSource(ComputeStep::NativeShaderFormat::kMSL);
        library = MtlCompileShaderLibrary(
                sharedContext, step->name(), nativeShader.fSource, errorHandler);
        if (library == nil) {
            return nullptr;
        }
        entryPointName = std::move(nativeShader.fEntryPoint);
    } else {
        SkSL::NativeShader msl;
        SkSL::Program::Interface interface;
        SkSL::ProgramSettings settings;
        settings.fSubgroupReconvergence = step->requiredSubgroupReconvergence();

        SkSL::Compiler skslCompiler;
        std::string sksl = BuildComputeSkSL(caps, step, BackendApi::kMetal);
        if (!SkSLToMSL(caps->shaderCaps(),
                       sksl,
                       SkSL::ProgramKind::kGraphiteCompute,
                       settings,
                       &msl,
                       &interface,
                       errorHandler)) {
            return nullptr;
        }
        SkASSERT(!interface.fUseSubgroups || step->requiresSubgroups());
        library = MtlCompileShaderLibrary(sharedContext, step->name(), msl.fText, errorHandler);
        if (library == nil) {
            return nullptr;
        }
        entryPointName = "computeMain";
    }

    sk_cfp<MTLComputePipelineDescriptor*> psoDescriptor([MTLComputePipelineDescriptor new]);

    (*psoDescriptor).label = @(step->name());

    NSString* entryPoint = [NSString stringWithUTF8String:entryPointName.c_str()];
    (*psoDescriptor).computeFunction = [library.get() newFunctionWithName:entryPoint];

    // TODO(b/240604614): Populate input data attribute and buffer layout descriptors using the
    // `stageInputDescriptor` property based on the contents of `pipelineDesc` (on iOS 10+ or
    // macOS 10.12+).

    // TODO(b/240604614): Define input buffer mutability using the `buffers` property based on
    // the contents of `pipelineDesc` (on iOS 11+ or macOS 10.13+).

    // TODO(b/240615224): Metal docs claim that setting the
    // `threadGroupSizeIsMultipleOfThreadExecutionWidth` to YES may improve performance, IF we can
    // guarantee that the thread group size used in a dispatch command is a multiple of
    // `threadExecutionWidth` property of the pipeline state object (otherwise this will cause UB).

    NSError* error;
    sk_cfp<id<MTLComputePipelineState>> pso([sharedContext->device()
            newComputePipelineStateWithDescriptor:psoDescriptor.get()
                                          options:MTLPipelineOptionNone
                                       reflection:nil
                                            error:&error]);
    if (!pso) {
        SKIA_LOG_E("Compute pipeline creation failure:\n%s", error.debugDescription.UTF8String);
        return nullptr;
    }

    // A pipeline can support fewer threads per threadgroup than the device does, for example when
    // its shader uses many registers. Dispatching the step's workgroup size would then fail, so
    // treat it as a pipeline creation failure.
    const NSUInteger threadsPerThreadgroup = step->localDispatchSize().scalarSize();
    if (pso.get().maxTotalThreadsPerThreadgroup < threadsPerThreadgroup) {
        SKIA_LOG_E("Compute pipeline '%s' supports %lu threads per threadgroup, but needs %lu",
                   step->name(),
                   (unsigned long)pso.get().maxTotalThreadsPerThreadgroup,
                   (unsigned long)threadsPerThreadgroup);
        return nullptr;
    }

    // Verify that the compiled pipeline's SIMD-group width falls within any required subgroup size
    // range.
    if (std::optional<SubgroupSizeRange> requiredRange = step->requiredSubgroupSizeRange()) {
        const NSUInteger width = pso.get().threadExecutionWidth;
        if (width < requiredRange->fMin || width > requiredRange->fMax) {
            SKIA_LOG_E(
                    "Compute pipeline '%s' has threadExecutionWidth %lu, outside required "
                    "[%u, %u]",
                    step->name(),
                    (unsigned long)width,
                    requiredRange->fMin,
                    requiredRange->fMax);
            return nullptr;
        }
    }

    return sk_sp<MtlComputePipeline>(new MtlComputePipeline(sharedContext, std::move(pso)));
}

void MtlComputePipeline::freeGpuData() { fPipelineState.reset(); }

}  // namespace skgpu::graphite
