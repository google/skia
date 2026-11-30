/*
 * Copyright 2019 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#ifndef SKSL_DEFINES
#define SKSL_DEFINES

#include <cstddef>
#include <cstdint>

#include "include/core/SkTypes.h"
#include "include/private/SkTArray.h"

using SKSL_INT = int64_t;
using SKSL_FLOAT = float;

namespace SkSL {

class Expression;
class Statement;

class ExpressionArray : public skia_private::STArray<2, std::unique_ptr<Expression>> {
public:
    using STArray::STArray;

    /** Returns a new ExpressionArray containing a clone of every element. */
    ExpressionArray clone() const;
};

using StatementArray = skia_private::STArray<2, std::unique_ptr<Statement>>;

// Functions larger than this (measured in IR nodes) will not be inlined. This growth factor
// accounts for the number of calls being inlined--i.e., a function called five times (that is, with
// five inlining opportunities) would be considered 5x larger than if it were called once. This
// default threshold value is arbitrary, but tends to work well in practice.
static constexpr int kDefaultInlineThreshold = 50;

// A hard upper limit on the number of variable slots allowed in a function/global scope.
// This is an arbitrary limit, but is needed to prevent code generation from taking unbounded
// amounts of time or space.
static constexpr int kVariableSlotLimit = 100000;

// A hard upper limit on the number of cases in a single switch statement. This keeps switches well
// below backend limits (such as SPIR-V's 16-bit OpSwitch instruction word-count limit).
static constexpr int kSwitchCaseLimit = 10000;

// A hard upper limit on the length of a variable name in characters. This prevents oversized
// identifiers from overflowing backend instruction or name-table limits while leaving ample room
// for generated and mangled names.
static constexpr size_t kVariableNameLengthLimit = 4096;

}  // namespace SkSL

#endif
