/*
 * Copyright 2024 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "tests/CtsEnforcement.h"
#include "tests/Test.h"

// Basic CPU test
DEF_TEST(MyNewCPUTest, reporter) {
    REPORTER_ASSERT(reporter, true);

    // skiatest::ReporterContext helps identify which subtest failed by pushing a message
    // onto the reporter's context stack.
    {
        skiatest::ReporterContext subtest(reporter, SkString("Subtest Name"));
        REPORTER_ASSERT(reporter, 1 + 1 == 2);
    }
}

#if defined(SK_GANESH)
#include "include/gpu/ganesh/GrDirectContext.h"

// Ganesh GPU test.
// CtsEnforcement helps track which tests must pass for Android's conformance suite (CTS).
// kNever means this test is not part of CTS.
DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(MyNewGaneshTest,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNever) {
    GrDirectContext* dContext = ctxInfo.directContext();
    // If this test reads pixels back, skip the test (or guard the readPixels call) on protected
    // contexts where pixel readback is unsupported:
    // if (dContext->supportsProtectedContent()) {
    //     return;
    // }
    REPORTER_ASSERT(reporter, dContext);
}
#endif

#if defined(SK_GRAPHITE)
#include "include/gpu/graphite/Context.h"

// Graphite GPU test.
DEF_GRAPHITE_TEST_FOR_ALL_CONTEXTS(MyNewGraphiteTest, reporter, context, CtsEnforcement::kNever) {
    // If this test reads pixels back, skip the test (or guard the readPixels call) on protected
    // contexts where pixel readback is unsupported:
    // if (context->supportsProtectedContent()) {
    //     return;
    // }
    REPORTER_ASSERT(reporter, context);
}
#endif
