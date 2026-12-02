/*
 * Copyright 2020 Google LLC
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
#include "src/sksl/codegen/SkSLSPIRVCodeGenerator.h"
#include "src/sksl/ir/SkSLProgram.h"
#include "tests/Test.h"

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
