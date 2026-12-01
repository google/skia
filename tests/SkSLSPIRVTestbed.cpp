/*
 * Copyright 2020 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkTypes.h"
#include "src/core/SkTHash.h"
#include "src/sksl/GLSL.std.450.h"
#include "src/sksl/SkSLCompiler.h"
#include "src/sksl/SkSLProgramKind.h"
#include "src/sksl/SkSLProgramSettings.h"
#include "src/sksl/SkSLUtil.h"
#include "src/sksl/codegen/SkSLNativeShader.h"
#include "src/sksl/codegen/SkSLSPIRVCodeGenerator.h"
#if defined(SK_ENABLE_SPIRV_VALIDATION)
#include "src/sksl/codegen/SkSLSPIRVValidator.h"
#endif
#include "src/sksl/ir/SkSLProgram.h"
#include "src/sksl/spirv.h"
#include "tests/Test.h"

#include <cstddef>
#include <cstdint>
#include <memory>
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

DEF_TEST(SkSLSPIRVClampDynamicIndex, r) {
    auto check = [r](const char* src, bool clamp, bool expectClamped) {
        SkSL::Compiler compiler;
        SkSL::ProgramSettings settings;
        settings.fClampDynamicIndices = clamp;
        std::unique_ptr<SkSL::Program> program =
                compiler.convertProgram(SkSL::ProgramKind::kFragment, src, settings);
        REPORTER_ASSERT(r, program, "%s", compiler.errorText().c_str());
        if (!program) {
            return;
        }
        SkSL::NativeShader output;
        SkSL::ValidateSPIRVProc validator = nullptr;
#if defined(SK_ENABLE_SPIRV_VALIDATION)
        validator = SkSL::ValidateSPIRV;
#endif
        REPORTER_ASSERT(
                r,
                SkSL::ToSPIRV(
                        *program, SkSL::ShaderCapsFactory::Default(), &output.fBinary, validator));

        skia_private::THashSet<uint32_t> constIds, clampedIds;
        int dynamicCount = 0, unclampedCount = 0;
        const auto& w = output.fBinary;
        for (size_t i = 5; i < w.size();) {
            uint32_t len = w[i] >> 16, op = w[i] & 0xFFFF;
            REPORTER_ASSERT(r, len >= 1 && i + len <= w.size());
            if (len == 0 || i + len > w.size()) {
                break;
            }
            if (op == SpvOpConstant && len >= 3) {
                constIds.add(w[i + 2]);
            } else if (op == SpvOpExtInst && len >= 6 &&
                       (w[i + 4] == GLSLstd450SClamp || w[i + 4] == GLSLstd450UClamp)) {
                clampedIds.add(w[i + 2]);
            } else if (op == SpvOpAccessChain || op == SpvOpVectorExtractDynamic) {
                for (size_t j = 4; j < len; ++j) {
                    if (!constIds.contains(w[i + j])) {
                        ++dynamicCount;
                        unclampedCount += !clampedIds.contains(w[i + j]);
                    }
                }
            }
            i += len;
        }
        if (expectClamped) {
            REPORTER_ASSERT(r, dynamicCount > 0 && unclampedCount == 0);
        } else {
            REPORTER_ASSERT(r, clampedIds.empty());
        }
    };

    static constexpr const char* kDynamicCases[] = {
            "uniform float4 a[4], o[1]; uniform int i;"
            "void main() { sk_FragColor = half4(a[i] + o[i]); }",
            "uniform float4 a[4]; uniform uint i;"
            "void main() { sk_FragColor = half4(a[i]); }",
            "uniform float4x4 m; uniform float4 v; uniform int i;"
            "void main() { sk_FragColor = half4(m[i] + v[i]); }",
    };
    for (const char* src : kDynamicCases) {
        check(src, /*clamp=*/false, /*expectClamped=*/false);
        check(src, /*clamp=*/true, /*expectClamped=*/true);
    }
    check("uniform float4 a[4]; void main() { sk_FragColor = half4(a[2]); }",
          /*clamp=*/true,
          /*expectClamped=*/false);
}
