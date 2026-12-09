/*
 * Copyright 2023 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkTypes.h"
#include "src/sksl/SkSLCompiler.h"
#include "src/sksl/SkSLProgramKind.h"
#include "src/sksl/SkSLProgramSettings.h"
#include "src/sksl/SkSLUtil.h"
#include "src/sksl/codegen/SkSLNativeShader.h"
#include "src/sksl/codegen/SkSLWGSLCodeGenerator.h"
#include "src/sksl/ir/SkSLProgram.h"
#include "tests/Test.h"

#include <memory>
#include <optional>
#include <string>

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
        REPORTER_ASSERT(r, SkSL::ToWGSL(*program, SkSL::ShaderCapsFactory::Default(), &output));
        REPORTER_ASSERT(r, output.fText != "");
        //SkDebugf("WGSL output:\n\n%s", output.fText.c_str());
    }
}

DEF_TEST(SkSLWGSLTestbed, r) {
    // Add in your SkSL here.
    test(r,
         R"__SkSL__(
             void main() {
                 sk_FragColor = half4(0);
             }
         )__SkSL__");
}

DEF_TEST(SkSLWGSLSubgroupIdParam, r) {
    SkSL::ShaderCaps caps = *SkSL::ShaderCapsFactory::Default();
    caps.fSubgroupSupport = true;

    // When sk_SubgroupID is used alongside non-uniform builtins, it must be passed as a separate
    // entry-point parameter rather than inside CSIn so Tint does not taint it as non-uniform.
    {
        const char* src = R"__SkSL__(
            layout(local_size_x = 64) in;
            layout(set=0, binding=0) buffer outputBlock { uint[] values; };
            noinline uint helper() {
                return sk_SubgroupID;
            }
            void main() {
                uint id = sk_LocalInvocationID.x;
                if ((helper() & 1u) == 0u) {
                    values[id] = subgroupAdd(values[id]);
                }
            }
        )__SkSL__";
        SkSL::Compiler compiler;
        SkSL::ProgramSettings settings;
        std::unique_ptr<SkSL::Program> program =
                compiler.convertProgram(SkSL::ProgramKind::kCompute, src, settings);
        REPORTER_ASSERT(r, program);
        if (program) {
            SkSL::NativeShader output;
            REPORTER_ASSERT(r, SkSL::ToWGSL(*program, &caps, &output));
            REPORTER_ASSERT(r, output.fText.find("struct CSIn") != std::string::npos);
            REPORTER_ASSERT(r,
                            output.fText.find("_stageIn.sk_SubgroupID") == std::string::npos);
            REPORTER_ASSERT(
                    r,
                    output.fText.find("@builtin(subgroup_id) sk_SubgroupID: u32") !=
                            std::string::npos);
            REPORTER_ASSERT(r,
                            output.fText.find("fn helper_I(sk_SubgroupID: u32)") !=
                                    std::string::npos);
            REPORTER_ASSERT(
                    r,
                    output.fText.find("fn _skslMain(_stageIn: CSIn, sk_SubgroupID: u32)") !=
                            std::string::npos);
        }
    }

    // When sk_SubgroupID is the only compute input builtin, no empty CSIn struct is emitted.
    {
        const char* src = R"__SkSL__(
            layout(local_size_x = 64) in;
            layout(set=0, binding=0) buffer outputBlock { uint[] values; };
            void main() {
                values[sk_SubgroupID] = subgroupAdd(values[sk_SubgroupID]);
            }
        )__SkSL__";
        SkSL::Compiler compiler;
        SkSL::ProgramSettings settings;
        std::unique_ptr<SkSL::Program> program =
                compiler.convertProgram(SkSL::ProgramKind::kCompute, src, settings);
        REPORTER_ASSERT(r, program);
        if (program) {
            SkSL::NativeShader output;
            REPORTER_ASSERT(r, SkSL::ToWGSL(*program, &caps, &output));
            REPORTER_ASSERT(r, output.fText.find("struct CSIn") == std::string::npos);
            REPORTER_ASSERT(
                    r,
                    output.fText.find("fn main(@builtin(subgroup_id) sk_SubgroupID: u32)") !=
                            std::string::npos);
            REPORTER_ASSERT(
                    r, output.fText.find("fn _skslMain(sk_SubgroupID: u32)") != std::string::npos);
        }
    }
}

DEF_TEST(SkSLWGSLSubgroupReconvergence, r) {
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
                     bool expectDiagnosticOff) {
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
        REPORTER_ASSERT(r, SkSL::ToWGSL(*program, &caps, &output));
        REPORTER_ASSERT(r, output.fText.find("enable subgroups;") != std::string::npos);
        const bool hasDiagnosticOff =
                output.fText.find("diagnostic(off, subgroup_uniformity);") != std::string::npos;
        REPORTER_ASSERT(r, hasDiagnosticOff == expectDiagnosticOff);
    };

    // Device supporting maximal reconvergence: only disable subgroup_uniformity when kMaximal is
    // requested (or unset); keep the diagnostic on for kNone and kUniformControlFlow.
    SkSL::ShaderCaps maximalCaps = *SkSL::ShaderCapsFactory::Default();
    maximalCaps.fSubgroupSupport = true;
    maximalCaps.fSubgroupMaximalReconvergence = true;
    maximalCaps.fSubgroupUniformControlFlow = true;

    check(maximalCaps, std::nullopt, /*expectDiagnosticOff=*/true);
    check(maximalCaps, SkSL::SubgroupReconvergence::kNone, /*expectDiagnosticOff=*/false);
    check(maximalCaps,
          SkSL::SubgroupReconvergence::kUniformControlFlow,
          /*expectDiagnosticOff=*/false);
    check(maximalCaps, SkSL::SubgroupReconvergence::kMaximal, /*expectDiagnosticOff=*/true);

    // Device supporting only subgroup uniform control flow: never disable subgroup_uniformity.
    SkSL::ShaderCaps ucfOnlyCaps = maximalCaps;
    ucfOnlyCaps.fSubgroupMaximalReconvergence = false;

    check(ucfOnlyCaps, std::nullopt, /*expectDiagnosticOff=*/false);
    check(ucfOnlyCaps, SkSL::SubgroupReconvergence::kNone, /*expectDiagnosticOff=*/false);
    check(ucfOnlyCaps,
          SkSL::SubgroupReconvergence::kUniformControlFlow,
          /*expectDiagnosticOff=*/false);

    // Device supporting subgroups with neither reconvergence cap: never disable
    // subgroup_uniformity.
    SkSL::ShaderCaps noReconvCaps = maximalCaps;
    noReconvCaps.fSubgroupMaximalReconvergence = false;
    noReconvCaps.fSubgroupUniformControlFlow = false;

    check(noReconvCaps, std::nullopt, /*expectDiagnosticOff=*/false);
    check(noReconvCaps, SkSL::SubgroupReconvergence::kNone, /*expectDiagnosticOff=*/false);
}
