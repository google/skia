/*
 * Copyright 2026 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkTypes.h"
#include "src/sksl/SkSLCompiler.h"
#include "src/sksl/SkSLGraphiteModules.h"
#include "src/sksl/SkSLProgramKind.h"
#include "src/sksl/SkSLProgramSettings.h"
#include "src/sksl/SkSLUtil.h"
#include "src/sksl/codegen/SkSLMetalCodeGenerator.h"
#include "src/sksl/codegen/SkSLNativeShader.h"
#include "src/sksl/codegen/SkSLSPIRVCodeGenerator.h"
#include "src/sksl/codegen/SkSLWGSLCodeGenerator.h"
#include "src/sksl/ir/SkSLProgram.h"
#include "src/sksl/spirv.h"
#include "tests/Test.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace {

bool spirv_has_execution_mode(const std::vector<uint32_t>& words, SpvExecutionMode mode) {
    for (size_t i = 5; i < words.size();) {
        const uint32_t wordCount = words[i] >> 16;
        const uint32_t opcode = words[i] & 0xFFFF;
        if (wordCount == 0 || i + wordCount > words.size()) {
            return false;
        }
        if (opcode == SpvOpExecutionMode && wordCount >= 3 &&
            words[i + 2] == static_cast<uint32_t>(mode)) {
            return true;
        }
        i += wordCount;
    }
    return false;
}

}  // namespace

DEF_TEST(GraphiteComputeModuleTest, r) {
    SkSL::Loader::LoadGraphiteModules();

    constexpr const char* kBasicSrc = R"__SkSL__(
        layout(local_size_x = 64) in;
        layout(binding = 0) buffer outputBlock { uint[] values; };
        void main() {
            uint i = sk_LocalInvocationIndex;
            values[i] = div_round_up(values[i], 32u);
        }
    )__SkSL__";

    constexpr const char* kSubgroupSrc = R"__SkSL__(
        layout(local_size_x = 64) in;
        layout(binding = 0) buffer outputBlock { uint[] values; };
        void main() {
            uint i = sk_LocalInvocationIndex;
            values[i] = div_round_up(subgroupAdd(values[i]), sk_SubgroupSize);
        }
    )__SkSL__";

    // Standalone ProgramKind::kCompute must stay isolated from sksl_graphite_compute.sksl.
    {
        skiatest::ReporterContext subtest(r, "standalone kCompute isolation");
        SkSL::Compiler compiler;
        SkSL::ProgramSettings settings;
        std::unique_ptr<SkSL::Program> program =
                compiler.convertProgram(SkSL::ProgramKind::kCompute, kBasicSrc, settings);
        REPORTER_ASSERT(r, !program);
    }

    auto compileAllBackends = [&](const char* src,
                                    const SkSL::ShaderCaps& caps,
                                    SkSL::SubgroupReconvergence requested,
                                    bool expectSpvMaximal,
                                    bool expectSpvUcf,
                                    bool expectWgslDiagOff) {
        SkSL::Compiler compiler;
        SkSL::ProgramSettings settings;
        settings.fSubgroupReconvergence = requested;
        std::unique_ptr<SkSL::Program> program =
                compiler.convertProgram(SkSL::ProgramKind::kGraphiteCompute, src, settings);
        REPORTER_ASSERT(r, program, "%s", compiler.errorText().c_str());
        if (!program) {
            return;
        }

        SkSL::NativeShader spirv;
        REPORTER_ASSERT(r, SkSL::ToSPIRV(*program, &caps, &spirv));
        REPORTER_ASSERT(
                r,
                spirv_has_execution_mode(spirv.fBinary, SpvExecutionModeMaximallyReconvergesKHR) ==
                        expectSpvMaximal);
        REPORTER_ASSERT(r,
                        spirv_has_execution_mode(spirv.fBinary,
                                                 SpvExecutionModeSubgroupUniformControlFlowKHR) ==
                                expectSpvUcf);

        SkSL::NativeShader wgsl;
        REPORTER_ASSERT(r, SkSL::ToWGSL(*program, &caps, &wgsl));
        const bool hasDiagOff =
                wgsl.fText.find("diagnostic(off, subgroup_uniformity);") != std::string::npos;
        REPORTER_ASSERT(r, hasDiagOff == expectWgslDiagOff);

        SkSL::NativeShader metal;
        REPORTER_ASSERT(r, SkSL::ToMetal(*program, &caps, &metal));
    };

    const SkSL::ShaderCaps noSubgroups = *SkSL::ShaderCapsFactory::Default();
    {
        skiatest::ReporterContext subtest(r, "no subgroups / kNone");
        compileAllBackends(kBasicSrc,
                           noSubgroups,
                           SkSL::SubgroupReconvergence::kNone,
                           /*expectSpvMaximal=*/false,
                           /*expectSpvUcf=*/false,
                           /*expectWgslDiagOff=*/false);
    }

    SkSL::ShaderCaps subgroupsOnly = noSubgroups;
    subgroupsOnly.fSubgroupSupport = true;
    {
        skiatest::ReporterContext subtest(r, "subgroups only / kNone");
        compileAllBackends(kSubgroupSrc,
                           subgroupsOnly,
                           SkSL::SubgroupReconvergence::kNone,
                           /*expectSpvMaximal=*/false,
                           /*expectSpvUcf=*/false,
                           /*expectWgslDiagOff=*/false);
    }

    SkSL::ShaderCaps bothReconv = subgroupsOnly;
    bothReconv.fSubgroupUniformControlFlow = true;
    bothReconv.fSubgroupMaximalReconvergence = true;
    {
        skiatest::ReporterContext subtest(r, "both reconvergence caps / kUniformControlFlow");
        compileAllBackends(kSubgroupSrc,
                           bothReconv,
                           SkSL::SubgroupReconvergence::kUniformControlFlow,
                           /*expectSpvMaximal=*/false,
                           /*expectSpvUcf=*/true,
                           /*expectWgslDiagOff=*/false);
    }
    {
        skiatest::ReporterContext subtest(r, "both reconvergence caps / kMaximal");
        compileAllBackends(kSubgroupSrc,
                           bothReconv,
                           SkSL::SubgroupReconvergence::kMaximal,
                           /*expectSpvMaximal=*/true,
                           /*expectSpvUcf=*/false,
                           /*expectWgslDiagOff=*/true);
    }

    SkSL::ShaderCaps maximalOnly = bothReconv;
    maximalOnly.fSubgroupUniformControlFlow = false;
    {
        skiatest::ReporterContext subtest(r, "maximal only / kUniformControlFlow fallback");
        compileAllBackends(kSubgroupSrc,
                           maximalOnly,
                           SkSL::SubgroupReconvergence::kUniformControlFlow,
                           /*expectSpvMaximal=*/true,
                           /*expectSpvUcf=*/false,
                           /*expectWgslDiagOff=*/false);
    }
}
