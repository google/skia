/*
 * Copyright 2020 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkSpan.h"
#include "include/core/SkTypes.h"
#include "src/sksl/SkSLCompiler.h"
#include "src/sksl/SkSLProgramKind.h"
#include "src/sksl/SkSLProgramSettings.h"
#include "src/sksl/SkSLUtil.h"
#include "src/sksl/codegen/SkSLNativeShader.h"
#include "src/sksl/codegen/SkSLSPIRVCodeGenerator.h"
#include "src/sksl/ir/SkSLProgram.h"
#include "src/sksl/spirv.h"
#include "tests/Test.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

static void test(skiatest::Reporter* r,
                 const char* src,
                 SkSL::ProgramKind kind = SkSL::ProgramKind::kFragment) {
    SkSL::Compiler compiler;
    SkSL::ProgramSettings settings;
    std::unique_ptr<SkSL::Program> program = compiler.convertProgram(kind, std::string(src),
                                                                     settings);
    if (!program) {
        SkDebugf("Unexpected error compiling %s\n%s", src, compiler.errorText().c_str());
        REPORTER_ASSERT(r, program);
    } else {
        SkSL::NativeShader output;
        REPORTER_ASSERT(r, SkSL::ToSPIRV(*program, SkSL::ShaderCapsFactory::Default(), &output));
        REPORTER_ASSERT(r, !output.fBinary.empty());
    }
}

DEF_TEST(SkSLSPIRVTestbed, r) {
    // Add in your SkSL here.
    test(r,
         R"__SkSL__(
             void main() {
                 sk_FragColor = half4(0);
             }
         )__SkSL__");
}

DEF_TEST(SkSLSPIRVWordCountLimit, r) {
    // Exercise the SPIRVCodeGenerator::writeOpCode 16-bit word-count backstop directly via a
    // function name whose OpName instruction exceeds SPIR-V's maximum word count (0xFFFF).
    {
        std::string longFuncName(262200, 'f');
        std::string src = "half4 " + longFuncName +
                          "() { return half4(1); }\n"
                          "void main() { sk_FragColor = " +
                          longFuncName + "(); }\n";

        SkSL::Compiler compiler;
        SkSL::ProgramSettings settings;
        settings.fValidateSPIRV = false;
        settings.fForceNoInline = true;
        std::unique_ptr<SkSL::Program> program =
                compiler.convertProgram(SkSL::ProgramKind::kFragment, std::move(src), settings);
        REPORTER_ASSERT(r, program);
        if (program) {
            SkSL::NativeShader output;
            bool ok = SkSL::ToSPIRV(*program, SkSL::ShaderCapsFactory::Default(), &output);
            REPORTER_ASSERT(r, !ok, "Expected SPIR-V codegen to reject oversized OpName");
            REPORTER_ASSERT(r, output.fBinary.empty());
            REPORTER_ASSERT(r, !compiler.errorText().empty());
        }
    }

    // A normal switch statement within the limits still compiles cleanly to SPIR-V.
    {
        std::string src =
                "uniform int u;\nvoid main() {\n    half4 c = half4(0);\n"
                "    switch (u) {\n";
        for (int i = 0; i < 16; ++i) {
            src += "case ";
            src += std::to_string(i);
            src += ": c = half4(1); break;\n";
        }
        src += "    }\n    sk_FragColor = c;\n}\n";
        test(r, src.c_str());
    }
}

DEF_TEST(SkSLSPIRVSubgroupReconvergence, r) {
    auto spv_string_equals = [](SkSpan<const uint32_t> words, std::string_view expected) {
        if (words.size() != (expected.size() + 4) / 4) {
            return false;
        }
        for (size_t i = 0; i <= expected.size(); ++i) {
            const char ch = static_cast<char>((words[i / 4] >> ((i % 4) * 8)) & 0xFF);
            if (ch != (i < expected.size() ? expected[i] : '\0')) {
                return false;
            }
        }
        return true;
    };

    const char* kComputeSrc = R"__SkSL__(
        layout(local_size_x = 64) in;
        layout(set=0, binding=0) buffer outputBlock { uint[] values; };
        void main() {
            uint i = sk_LocalInvocationID.x;
            values[i] = subgroupAdd(values[i]);
        }
    )__SkSL__";

    auto check = [&](const SkSL::ShaderCaps& caps,
                     std::optional<SkSL::SubgroupReconvergence> requested,
                     bool expectMaximal,
                     bool expectUniformControlFlow) {
        SkSL::Compiler compiler;
        SkSL::ProgramSettings settings;
        settings.fSubgroupReconvergence = requested;
        std::unique_ptr<SkSL::Program> program =
                compiler.convertProgram(SkSL::ProgramKind::kCompute, kComputeSrc, settings);
        REPORTER_ASSERT(r, program);
        if (!program) {
            return;
        }
        SkSL::NativeShader output;
        REPORTER_ASSERT(r, SkSL::ToSPIRV(*program, &caps, &output));

        bool hasMaximalMode = false, hasUcfMode = false;
        bool hasMaximalExt = false, hasUcfExt = false;
        const SkSpan<const uint32_t> words(output.fBinary);
        for (size_t i = 5; i < words.size();) {
            const uint32_t wordCount = words[i] >> 16;
            const uint32_t opcode = words[i] & 0xFFFF;
            if (wordCount == 0 || i + wordCount > words.size()) {
                break;
            }
            if (opcode == SpvOpExecutionMode && wordCount >= 3) {
                hasMaximalMode |= words[i + 2] == SpvExecutionModeMaximallyReconvergesKHR;
                hasUcfMode |= words[i + 2] == SpvExecutionModeSubgroupUniformControlFlowKHR;
            } else if (opcode == SpvOpExtension && wordCount > 1) {
                const SkSpan<const uint32_t> extWords = words.subspan(i + 1, wordCount - 1);
                hasMaximalExt |= spv_string_equals(extWords, "SPV_KHR_maximal_reconvergence");
                hasUcfExt |= spv_string_equals(extWords, "SPV_KHR_subgroup_uniform_control_flow");
            }
            i += wordCount;
        }
        REPORTER_ASSERT(r, hasMaximalMode == expectMaximal);
        REPORTER_ASSERT(r, hasMaximalExt == expectMaximal);
        REPORTER_ASSERT(r, hasUcfMode == expectUniformControlFlow);
        REPORTER_ASSERT(r, hasUcfExt == expectUniformControlFlow);
    };

    // Device supporting both maximal reconvergence and subgroup uniform control flow.
    SkSL::ShaderCaps bothCaps = *SkSL::ShaderCapsFactory::Default();
    bothCaps.fSubgroupSupport = true;
    bothCaps.fSubgroupMaximalReconvergence = true;
    bothCaps.fSubgroupUniformControlFlow = true;

    check(bothCaps, std::nullopt, /*expectMaximal=*/true, /*expectUniformControlFlow=*/false);
    check(bothCaps, SkSL::SubgroupReconvergence::kNone, false, false);
    check(bothCaps, SkSL::SubgroupReconvergence::kUniformControlFlow, false, true);
    check(bothCaps, SkSL::SubgroupReconvergence::kMaximal, true, false);

    // Device supporting only maximal reconvergence (without the uniform control flow extension):
    // requesting kUniformControlFlow must fall back to MaximallyReconvergesKHR so the SPIR-V stays
    // valid on that device.
    SkSL::ShaderCaps maximalOnlyCaps = bothCaps;
    maximalOnlyCaps.fSubgroupUniformControlFlow = false;

    check(maximalOnlyCaps, SkSL::SubgroupReconvergence::kNone, false, false);
    check(maximalOnlyCaps, SkSL::SubgroupReconvergence::kUniformControlFlow, true, false);
    check(maximalOnlyCaps, SkSL::SubgroupReconvergence::kMaximal, true, false);

    // Device supporting only subgroup uniform control flow.
    SkSL::ShaderCaps ucfOnlyCaps = bothCaps;
    ucfOnlyCaps.fSubgroupMaximalReconvergence = false;

    check(ucfOnlyCaps, std::nullopt, false, true);
    check(ucfOnlyCaps, SkSL::SubgroupReconvergence::kNone, false, false);
    check(ucfOnlyCaps, SkSL::SubgroupReconvergence::kUniformControlFlow, false, true);

    // Device supporting subgroups with neither reconvergence extension.
    SkSL::ShaderCaps noReconvCaps = bothCaps;
    noReconvCaps.fSubgroupMaximalReconvergence = false;
    noReconvCaps.fSubgroupUniformControlFlow = false;

    check(noReconvCaps, std::nullopt, false, false);
    check(noReconvCaps, SkSL::SubgroupReconvergence::kNone, false, false);
}
