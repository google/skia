/*
 * Copyright 2015 Google Inc.
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/private/SkTemplates.h"
#include "tests/Test.h"

#include <cstddef>
#include <functional>
#include <utility>

using namespace skia_private;

// Tests for some of the helpers in SkTemplates.h
static void test_automalloc_realloc(skiatest::Reporter* reporter) {
    AutoSTMalloc<1, int> array;

    // test we have a valid pointer, should not crash
    array[0] = 1;
    REPORTER_ASSERT(reporter, array[0] == 1);

    // using realloc for init
    array.realloc(1);

    array[0] = 1;
    REPORTER_ASSERT(reporter, array[0] == 1);

    // verify realloc can grow
    array.realloc(2);
    REPORTER_ASSERT(reporter, array[0] == 1);

    // realloc can shrink
    array.realloc(1);
    REPORTER_ASSERT(reporter, array[0] == 1);

    // should not crash
    array.realloc(0);

    // grow and shrink again
    array.realloc(10);
    for (int i = 0; i < 10; i++) {
        array[i] = 10 - i;
    }
    array.realloc(20);
    for (int i = 0; i < 10; i++) {
        REPORTER_ASSERT(reporter, array[i] == 10 - i);
    }
    array.realloc(10);
    for (int i = 0; i < 10; i++) {
        REPORTER_ASSERT(reporter, array[i] == 10 - i);
    }

    array.realloc(1);
    REPORTER_ASSERT(reporter, array[0] = 10);

    // resets mixed with realloc, below stack alloc size
    array.reset(0);
    array.realloc(1);
    array.reset(1);

    array[0] = 1;
    REPORTER_ASSERT(reporter, array[0] == 1);

    // reset and realloc > stack size
    array.reset(2);
    array.realloc(3);
    array[0] = 1;
    REPORTER_ASSERT(reporter, array[0] == 1);
    array.realloc(1);
    REPORTER_ASSERT(reporter, array[0] == 1);
}

DEF_TEST(Templates, reporter) {
    test_automalloc_realloc(reporter);
}

constexpr int static kStackPreallocCount = 10;

// Ensures the containers in SkTemplates.h all have a consistent api.
template<typename TContainer, typename TCount>
static void test_container_apis(skiatest::Reporter* reporter) {
    REPORTER_ASSERT(reporter, !TContainer((TCount)0).get());
    REPORTER_ASSERT(reporter, !TContainer((TCount)0).data());
    REPORTER_ASSERT(reporter, TContainer((TCount)1).get());
    REPORTER_ASSERT(reporter, TContainer((TCount)1).data());
    REPORTER_ASSERT(reporter, TContainer((TCount)kStackPreallocCount).get());
    REPORTER_ASSERT(reporter, TContainer((TCount)kStackPreallocCount).data());
    REPORTER_ASSERT(reporter, TContainer((TCount)kStackPreallocCount + 1).get());
    REPORTER_ASSERT(reporter, TContainer((TCount)kStackPreallocCount + 1).data());

    TContainer container;
    // The default constructor may or may not init to empty, depending on the type of container.

    auto fillToN = [](TContainer& c, int n) -> void {
        for (int i = 0; i < n; ++i) {
            c[i] = n;
        }
    };
    auto isFillToN = [](const TContainer& c, int n) -> bool {
        for (int i = 0; i < n; ++i) {
            if (c[i] != n) { return false; }
        }
        return true;
    };

    {
        container.reset((TCount)1);
        fillToN(container, 1);
        REPORTER_ASSERT(reporter, container.get());
        REPORTER_ASSERT(reporter, container.get() == container.data());
        REPORTER_ASSERT(reporter, isFillToN(container, 1));
        TContainer m(std::move(container));
        REPORTER_ASSERT(reporter, isFillToN(m, 1));
    }

    {
        container.reset((TCount)kStackPreallocCount);
        fillToN(container, kStackPreallocCount);
        REPORTER_ASSERT(reporter, container.get());
        REPORTER_ASSERT(reporter, container.get() == container.data());
        REPORTER_ASSERT(reporter, isFillToN(container, kStackPreallocCount));
        TContainer m(std::move(container));
        REPORTER_ASSERT(reporter, isFillToN(m, kStackPreallocCount));
    }

    {
        container.reset((TCount)kStackPreallocCount + 1);
        fillToN(container, kStackPreallocCount + 1);
        REPORTER_ASSERT(reporter, container.get());
        REPORTER_ASSERT(reporter, container.get() == container.data());
        REPORTER_ASSERT(reporter, isFillToN(container, kStackPreallocCount + 1));
        TContainer m(std::move(container));
        REPORTER_ASSERT(reporter, isFillToN(m, kStackPreallocCount + 1));
    }

    {
        container.reset((TCount)0);
        REPORTER_ASSERT(reporter, !container.get());
        REPORTER_ASSERT(reporter, !container.data());
        TContainer m(std::move(container));
        REPORTER_ASSERT(reporter, !m.get());
        REPORTER_ASSERT(reporter, !m.data());
    }
}

DEF_TEST(TemplateContainerAPIsTrim, reporter) {
    AutoSTArray<kStackPreallocCount, int> c;
    c.trimTo(100);
    REPORTER_ASSERT(reporter, c.size() == 0);
    c.trimTo(1);
    REPORTER_ASSERT(reporter, c.size() == 0);
    c.trimTo(0);
    REPORTER_ASSERT(reporter, c.size() == 0);

    c.reset(1);
    REPORTER_ASSERT(reporter, c.size() == 1);
    c.trimTo(2);
    REPORTER_ASSERT(reporter, c.size() == 1);
    c.trimTo(1);
    REPORTER_ASSERT(reporter, c.size() == 1);
    c.trimTo(0);
    REPORTER_ASSERT(reporter, c.size() == 0);
}

DEF_TEST(TemplateContainerAPIs, reporter) {
    test_container_apis<AutoTArray<int>, int>(reporter);
    test_container_apis<AutoSTArray<kStackPreallocCount, int>, int>(reporter);
    test_container_apis<AutoTMalloc<int>, size_t>(reporter);
    test_container_apis<AutoSTMalloc<kStackPreallocCount, int>, size_t>(reporter);
}

// Ensures that realloc(0) results in a null pointer.
template<typename TAutoMalloc> static void test_realloc_to_zero(skiatest::Reporter* reporter) {
    TAutoMalloc autoMalloc(kStackPreallocCount);
    REPORTER_ASSERT(reporter, autoMalloc.get());

    autoMalloc.realloc(0);
    REPORTER_ASSERT(reporter, !autoMalloc.get());

    autoMalloc.realloc(kStackPreallocCount + 1);
    REPORTER_ASSERT(reporter, autoMalloc.get());

    autoMalloc.realloc(0);
    REPORTER_ASSERT(reporter, !autoMalloc.get());

    autoMalloc.realloc(kStackPreallocCount);
    REPORTER_ASSERT(reporter, autoMalloc.get());
}

DEF_TEST(AutoReallocToZero, reporter) {
    test_realloc_to_zero<AutoTMalloc<int> >(reporter);
    test_realloc_to_zero<AutoSTMalloc<kStackPreallocCount, int> >(reporter);
}

DEF_TEST(AutoTMallocSelfMove, r) {
#if defined(__clang__)
    #pragma clang diagnostic push
    #pragma clang diagnostic ignored "-Wself-move"
#elif defined(__GNUC__) && __GNUC__ >= 13
    #pragma GCC diagnostic push
    #pragma GCC diagnostic ignored "-Wself-move"
#endif

    AutoTMalloc<int> foo(20);
    REPORTER_ASSERT(r, foo.get());

    foo = std::move(foo);
    REPORTER_ASSERT(r, foo.get());  // NOLINT(bugprone-use-after-move)

#if defined(__clang__)
    #pragma clang diagnostic pop
#elif defined(__GNUC__) && __GNUC__ >= 13
    #pragma GCC diagnostic pop
#endif
}

static int add_fn(int a, int b) { return a + b; }
static void accum_fn(int* out, int delta) { *out += delta; }

DEF_TEST(FunctionRef, r) {
    auto invokeInt = [](const FunctionRef<int(int, int)>& fn, int a, int b) { return fn(a, b); };
    auto invokeVoid = [](const FunctionRef<void(int*, int)>& fn, int* out, int delta) {
        fn(out, delta);
    };

    // Free function name and function pointer.
    REPORTER_ASSERT(r, invokeInt(add_fn, 3, 4) == 7);
    REPORTER_ASSERT(r, invokeInt(&add_fn, 10, -2) == 8);
    int total = 0;
    invokeVoid(accum_fn, &total, 5);
    invokeVoid(&accum_fn, &total, 6);
    REPORTER_ASSERT(r, total == 11);

    // Const lambda with large captures (> 24 bytes, exceeds libc++ std::function SBO).
    int c1 = 1, c2 = 2, c3 = 3, c4 = 4, c5 = 5, c6 = 6;
    auto largeLambda = [c1, c2, c3, c4, c5, c6](int a, int b) {
        return a + b + c1 + c2 + c3 + c4 + c5 + c6;
    };
    static_assert(sizeof(largeLambda) >= 24);
    REPORTER_ASSERT(r, invokeInt(largeLambda, 10, 20) == 51);
    const auto& constLargeLambda = largeLambda;
    REPORTER_ASSERT(r, invokeInt(constLargeLambda, 1, 2) == 24);

    // Mutable lambda (stateful lvalue).
    int calls = 0;
    auto mutLambda = [calls](int a, int b) mutable {
        calls += a + b;
        return calls;
    };
    REPORTER_ASSERT(r, invokeInt(mutLambda, 2, 3) == 5);
    REPORTER_ASSERT(r, invokeInt(mutLambda, 4, 1) == 10);

    // Void FunctionRef ignores non-void callable return value.
    auto returnsInt = [](int* out, int delta) -> int {
        *out += delta * 2;
        return *out;
    };
    invokeVoid(returnsInt, &total, 3);
    REPORTER_ASSERT(r, total == 17);

    // Wrapping an existing std::function.
    std::function<int(int, int)> stdFn = [](int a, int b) { return a * b; };
    REPORTER_ASSERT(r, invokeInt(stdFn, 6, 7) == 42);

    // Copy construction and assignment of FunctionRef.
    FunctionRef<int(int, int)> ref1(add_fn);
    FunctionRef<int(int, int)> ref2(ref1);
    REPORTER_ASSERT(r, ref2(9, 1) == 10);
    ref2 = stdFn;
    REPORTER_ASSERT(r, ref2(3, 5) == 15);
}
