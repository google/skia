/*
 * Copyright 2026 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "tests/Test.h"

#include "include/core/SkSpan.h"
#include "include/gpu/graphite/Context.h"
#include "include/gpu/graphite/Recorder.h"
#include "include/gpu/graphite/Recording.h"
#include "src/gpu/BufferWriter.h"
#include "src/gpu/graphite/Caps.h"
#include "src/gpu/graphite/ContextPriv.h"
#include "src/gpu/graphite/RecorderPriv.h"
#include "src/gpu/graphite/ResourceProvider.h"
#include "src/gpu/graphite/buffer/Buffer.h"
#include "src/gpu/graphite/compute/ComputeStep.h"
#include "src/gpu/graphite/compute/DispatchGroup.h"
#include "src/gpu/graphite/task/ComputeTask.h"
#include "src/gpu/graphite/task/CopyTask.h"
#include "src/gpu/graphite/task/SynchronizeToCpuTask.h"
#include "src/sksl/SkSLUtil.h"

#include "tools/graphite/GraphiteTestContext.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace skgpu::graphite;
using namespace skiatest::graphite;

// These tests run the SkSL subgroup builtins and intrinsics on the GPU. They're skipped when the
// context doesn't report Caps::subgroupSupport().
//
// Subgroup size and layout are implementation-defined. The size can change between dispatches,
// invocations aren't guaranteed to be assigned to subgroups contiguously by
// sk_LocalInvocationIndex, and a subgroup may be partially filled. So every invocation records its
// sk_SubgroupID, sk_SubgroupInvocationID and sk_SubgroupSize next to its result, and the expected
// values are computed from the subgroups as the GPU actually formed them.
//
// Subgroup operations outside the reconvergence tests are called from uniform control flow, so
// they run without requiring subgroup uniform control flow or maximal reconvergence.

namespace {

// A single workgroup, so sk_LocalInvocationIndex identifies an invocation and sk_SubgroupID
// identifies a subgroup across the whole dispatch. 128 is the minimum
// maxComputeWorkGroupInvocations on Vulkan.
constexpr uint32_t kWorkgroupSize = 128;

enum class ValueType { kInt, kUInt, kFloat };

const char* sksl_input_block(ValueType type) {
    // ComputeStep::ResourceDesc keeps a raw pointer to its SkSL, so these must be string literals.
    switch (type) {
        case ValueType::kInt:   return "inputBlock { int inData[]; }";
        case ValueType::kUInt:  return "inputBlock { uint inData[]; }";
        case ValueType::kFloat: return "inputBlock { float inData[]; }";
    }
    SkUNREACHABLE;
}

const char* type_name(ValueType type) {
    switch (type) {
        case ValueType::kInt:   return "int";
        case ValueType::kUInt:  return "uint";
        case ValueType::kFloat: return "float";
    }
    SkUNREACHABLE;
}

// Returns SkSL that converts `expr`, of `type`, to a uint with the same bit pattern, so results of
// every type can be compared exactly.
std::string sksl_bits(ValueType type, const std::string& expr) {
    return type == ValueType::kFloat ? "floatBitsToUint(" + expr + ")" : "uint(" + expr + ")";
}

float bits_to_float(uint32_t bits) {
    float f;
    memcpy(&f, &bits, sizeof(f));
    return f;
}

uint32_t float_to_bits(float f) {
    uint32_t bits;
    memcpy(&bits, &f, sizeof(bits));
    return bits;
}

// Returns the bit pattern of a pseudo-random test value in [-125, 125] (shifted to [0, 250] for
// uint). The float values are multiples of 1/256, so they're exact.
uint32_t test_value_bits(ValueType type, uint32_t index) {
    const int32_t v = (int32_t)((index * 17 + 1) % 251) - 125;
    switch (type) {
        case ValueType::kInt:
            return (uint32_t)v;
        case ValueType::kUInt:
            return (uint32_t)(v + 125);
        case ValueType::kFloat:
            return float_to_bits(v / 256.0f);
    }
    SkUNREACHABLE;
}

std::vector<uint32_t> test_values(ValueType type) {
    std::vector<uint32_t> values(kWorkgroupSize);
    for (uint32_t i = 0; i < kWorkgroupSize; ++i) {
        values[i] = test_value_bits(type, i);
    }
    return values;
}

// One entry per invocation, matching `uint4 outData[]`.
struct InvocationResult {
    uint32_t fSubgroupID;
    uint32_t fInvocationID;
    uint32_t fSubgroupSize;
    uint32_t fResult;
};
static_assert(sizeof(InvocationResult) == 4 * sizeof(uint32_t));

// A subgroup as the GPU formed it.
struct Subgroup {
    uint32_t fID = 0;
    uint32_t fSize = 0;
    // Maps sk_SubgroupInvocationID to sk_LocalInvocationIndex for each invocation in the subgroup.
    std::map<uint32_t, uint32_t> fInvocations;
};

class SubgroupTestStep final : public ComputeStep {
public:
    // `body` must assign the uint `result`. It may read `inData[i]`, which holds `input[i]`.
    SubgroupTestStep(const Caps* caps,
                     ValueType type,
                     std::vector<uint32_t> input,
                     std::string body,
                     Requirements requirements = {})
            : ComputeStep(caps,
                          /*name=*/"SubgroupTestStep",
                          /*localDispatchSize=*/{kWorkgroupSize, 1, 1},
                          /*resources=*/
                          {{
                                   /*type=*/ResourceType::kStorageBuffer,
                                   /*flow=*/DataFlow::kPrivate,
                                   /*policy=*/ResourcePolicy::kMapped,
                                   /*sksl=*/sksl_input_block(type),
                           },
                           {
                                   /*type=*/ResourceType::kStorageBuffer,
                                   /*flow=*/DataFlow::kShared,
                                   /*policy=*/ResourcePolicy::kMapped,  // mappable for read-back
                                   /*slot=*/0,
                                   /*sksl=*/"outputBlock { uint4 outData[]; }",
                           }},
                          /*workgroupBuffers=*/{},
                          Flags::kRequiresSubgroups,
                          requirements)
            , fInput(std::move(input))
            , fBody(std::move(body)) {
        SkASSERT(fInput.size() == kWorkgroupSize);
    }

    std::string computeSkSL() const override {
        return "void main() {\n"
               "    uint i = sk_LocalInvocationIndex;\n"
               "    uint result = 0;\n" +
               fBody +
               "\n"
               "    outData[i] = uint4(sk_SubgroupID, sk_SubgroupInvocationID, sk_SubgroupSize,"
               " result);\n"
               "}\n";
    }

    size_t calculateBufferSize(int index, const ResourceDesc&) const override {
        return index == 0 ? kWorkgroupSize * sizeof(uint32_t)
                          : kWorkgroupSize * sizeof(InvocationResult);
    }

    void prepareStorageBuffer(int resourceIndex,
                              const ResourceDesc&,
                              skgpu::BufferWriter&& writer) const override {
        if (resourceIndex == 0) {
            writer.write(fInput.data(), fInput.size() * sizeof(uint32_t));
        }
    }

    WorkgroupSize calculateGlobalDispatchSize() const override { return WorkgroupSize(1, 1, 1); }

private:
    std::vector<uint32_t> fInput;
    std::string fBody;
};

void* map_buffer(Context* context, GraphiteTestContext* testContext, Buffer* buffer,
                 size_t offset) {
    SkASSERT(buffer);
    if (context->priv().caps()->bufferMapsAreAsync()) {
        buffer->asyncMap();
        while (!buffer->isMapped()) {
            testContext->tick();
        }
    }
    std::byte* ptr = static_cast<std::byte*>(buffer->map());
    SkASSERT(ptr);
    return ptr + offset;
}

sk_sp<Buffer> sync_buffer_to_cpu(Recorder* recorder, const Buffer* buffer) {
    if (recorder->priv().caps()->drawBufferCanBeMappedForReadback()) {
        // `buffer` can be mapped directly, but it may still need an API-level synchronization
        // (e.g. a managed buffer in Metal), which SynchronizeToCpuTask handles.
        recorder->priv().add(SynchronizeToCpuTask::Make(sk_ref_sp(buffer)));
        return sk_ref_sp(buffer);
    }

    // The backend requires a transfer buffer for CPU read-back.
    sk_sp<Buffer> xferBuffer = recorder->priv().resourceProvider()->findOrCreateNonShareableBuffer(
            buffer->size(),
            BufferType::kXferGpuToCpu,
            AccessPattern::kHostVisible,
            "SubgroupComputeTest_TransferToCpu");
    if (!xferBuffer) {
        return nullptr;
    }
    recorder->priv().add(CopyBufferToBufferTask::Make(buffer,
                                                      /*srcOffset=*/0,
                                                      xferBuffer,
                                                      /*dstOffset=*/0,
                                                      buffer->size()));
    return xferBuffer;
}

// Dispatches `step` and returns one result per invocation, or nothing on failure.
std::vector<InvocationResult> dispatch(skiatest::Reporter* reporter,
                                       Context* context,
                                       GraphiteTestContext* testContext,
                                       SubgroupTestStep* step) {
    std::unique_ptr<Recorder> recorder = context->makeRecorder();
    DispatchGroup::Builder builder(recorder.get());
    if (!builder.appendStep(step)) {
        ERRORF(reporter, "Failed to add ComputeStep to DispatchGroup");
        return {};
    }
    BindBufferInfo outputInfo = builder.getSharedBufferResource(0);
    if (!outputInfo) {
        ERRORF(reporter, "Failed to allocate an output buffer at slot 0");
        return {};
    }

    ComputeTask::DispatchGroupList groups;
    groups.push_back(builder.finalize());
    recorder->priv().add(ComputeTask::Make(std::move(groups)));

    // Keep a ref to the read-back buffer until its contents have been copied out.
    sk_sp<Buffer> readback = sync_buffer_to_cpu(recorder.get(), outputInfo.fBuffer);
    if (!readback) {
        ERRORF(reporter, "Failed to create a read-back buffer");
        return {};
    }

    std::unique_ptr<Recording> recording = recorder->snap();
    if (!recording) {
        ERRORF(reporter, "Failed to make recording");
        return {};
    }
    InsertRecordingInfo insertInfo;
    insertInfo.fRecording = recording.get();
    if (!context->insertRecording(insertInfo)) {
        ERRORF(reporter, "Failed to insert recording");
        return {};
    }
    testContext->syncedSubmit(context);

    // The shared buffer may be suballocated, so honor its offset.
    const auto* data = static_cast<const InvocationResult*>(
            map_buffer(context, testContext, readback.get(), outputInfo.fOffset));
    std::vector<InvocationResult> results(data, data + kWorkgroupSize);
    readback->unmap();
    return results;
}

constexpr bool is_pow2(uint32_t x) { return x != 0 && (x & (x - 1)) == 0; }

// Groups the invocations by subgroup and checks that the subgroup builtins are consistent.
std::map<uint32_t, Subgroup> group_by_subgroup(skiatest::Reporter* reporter,
                                               const std::vector<InvocationResult>& results) {
    std::map<uint32_t, Subgroup> subgroups;
    for (uint32_t i = 0; i < results.size(); ++i) {
        const InvocationResult& r = results[i];
        Subgroup& subgroup = subgroups[r.fSubgroupID];
        if (subgroup.fInvocations.empty()) {
            subgroup.fID = r.fSubgroupID;
            subgroup.fSize = r.fSubgroupSize;
        }
        // Vulkan, Metal and WGSL all guarantee a power-of-two subgroup size; WGSL caps it at 128.
        REPORTER_ASSERT(reporter, is_pow2(r.fSubgroupSize) && r.fSubgroupSize <= 128,
                        "invocation %u: bad sk_SubgroupSize %u", i, r.fSubgroupSize);
        REPORTER_ASSERT(reporter, r.fSubgroupSize == subgroup.fSize,
                        "invocation %u: sk_SubgroupSize %u differs within subgroup %u (%u)",
                        i, r.fSubgroupSize, r.fSubgroupID, subgroup.fSize);
        REPORTER_ASSERT(reporter, r.fInvocationID < r.fSubgroupSize,
                        "invocation %u: sk_SubgroupInvocationID %u >= sk_SubgroupSize %u",
                        i, r.fInvocationID, r.fSubgroupSize);
        const bool inserted = subgroup.fInvocations.emplace(r.fInvocationID, i).second;
        REPORTER_ASSERT(reporter, inserted,
                        "invocation %u: sk_SubgroupInvocationID %u repeats in subgroup %u",
                        i, r.fInvocationID, r.fSubgroupID);
    }
    return subgroups;
}

// Floats are compared by value, so +0 and -0 match; every other type is compared bit for bit.
bool results_match(ValueType type, uint32_t a, uint32_t b) {
    return type == ValueType::kFloat ? bits_to_float(a) == bits_to_float(b) : a == b;
}

enum class ArithOp { kAdd, kMin, kMax };

// Applies `op` to two values of `type`, given and returned as bit patterns. Integer addition wraps.
uint32_t apply(ValueType type, ArithOp op, uint32_t a, uint32_t b) {
    switch (type) {
        case ValueType::kInt:
            switch (op) {
                case ArithOp::kAdd:
                    return a + b;
                case ArithOp::kMin:
                    return (uint32_t)std::min((int32_t)a, (int32_t)b);
                case ArithOp::kMax:
                    return (uint32_t)std::max((int32_t)a, (int32_t)b);
            }
            break;
        case ValueType::kUInt:
            switch (op) {
                case ArithOp::kAdd:
                    return a + b;
                case ArithOp::kMin:
                    return std::min(a, b);
                case ArithOp::kMax:
                    return std::max(a, b);
            }
            break;
        case ValueType::kFloat: {
            const float x = bits_to_float(a), y = bits_to_float(b);
            switch (op) {
                case ArithOp::kAdd:
                    return float_to_bits(x + y);
                case ArithOp::kMin:
                    return float_to_bits(std::min(x, y));
                case ArithOp::kMax:
                    return float_to_bits(std::max(x, y));
            }
            break;
        }
    }
    SkUNREACHABLE;
}

// Returns the expected result for one invocation, or nothing if its result is undefined.
using ExpectedFn =
        std::function<std::optional<uint32_t>(const Subgroup&, uint32_t invocationID)>;

void run_subgroup_test(skiatest::Reporter* reporter,
                       Context* context,
                       GraphiteTestContext* testContext,
                       ValueType type,
                       const std::vector<uint32_t>& input,
                       const std::string& body,
                       const ExpectedFn& expected,
                       ComputeStep::Requirements requirements = {}) {
    SubgroupTestStep step(context->priv().caps(), type, input, body, requirements);
    if (!step.isValid()) {
        return;
    }
    std::vector<InvocationResult> results = dispatch(reporter, context, testContext, &step);
    if (results.empty()) {
        return;
    }
    for (const auto& [subgroupID, subgroup] : group_by_subgroup(reporter, results)) {
        for (const auto& [invocationID, index] : subgroup.fInvocations) {
            std::optional<uint32_t> want = expected(subgroup, invocationID);
            const uint32_t got = results[index].fResult;
            if (want && !results_match(type, *want, got)) {
                ERRORF(reporter,
                       "%s, %s: subgroup %u (size %u), invocation %u: expected 0x%08x, got 0x%08x",
                       body.c_str(), type_name(type), subgroupID, subgroup.fSize, invocationID,
                       *want, got);
            }
        }
    }
}

bool is_compute_supported_context_type(skiatest::GpuContextType ctxType) {
    return skiatest::IsDawnContextType(ctxType) || skiatest::IsMetalContextType(ctxType) ||
           skiatest::IsVulkanContextType(ctxType);
}

constexpr ValueType kAllTypes[] = {ValueType::kInt, ValueType::kUInt, ValueType::kFloat};

enum class ArithScope { kReduce, kInclusiveScan, kExclusiveScan };

// Checks `function` on each type against `op` folded over the subgroup's invocations in id order.
// For a reduction that's every invocation; for a scan, it's the invocations with a lower id (and,
// if inclusive, the invocation itself). An empty exclusive scan is 0, the identity of addition.
// The float inputs are small multiples of 1/256, so every partial sum is exact and the result
// doesn't depend on the implementation-defined order of operations.
void run_arithmetic_test(skiatest::Reporter* reporter,
                         Context* context,
                         GraphiteTestContext* testContext,
                         const char* function,
                         ArithOp op,
                         ArithScope scope) {
    for (ValueType type : kAllTypes) {
        const std::vector<uint32_t> input = test_values(type);
        const std::string call = std::string(function) + "(inData[i])";
        run_subgroup_test(
                reporter,
                context,
                testContext,
                type,
                input,
                "result = " + sksl_bits(type, call) + ";",
                [&](const Subgroup& subgroup, uint32_t invocationID) -> std::optional<uint32_t> {
                    std::optional<uint32_t> acc;
                    for (const auto& [id, index] : subgroup.fInvocations) {
                        if ((scope == ArithScope::kInclusiveScan && id > invocationID) ||
                            (scope == ArithScope::kExclusiveScan && id >= invocationID)) {
                            break;
                        }
                        acc = acc ? apply(type, op, *acc, input[index]) : input[index];
                    }
                    SkASSERT(acc || scope == ArithScope::kExclusiveScan);
                    return acc.value_or(0);
                });
    }
}

}  // anonymous namespace

#define DEF_SUBGROUP_TEST(name, reporter, context, testContext) \
    DEF_GRAPHITE_TEST_FOR_CONTEXTS(name,                         \
                                   is_compute_supported_context_type, \
                                   reporter,                     \
                                   context,                      \
                                   testContext,                  \
                                   CtsEnforcement::kNever)

// Checks only the builtins, which run_subgroup_test validates for every test.
DEF_SUBGROUP_TEST(SubgroupBuiltinsTest, reporter, context, testContext) {
    run_subgroup_test(reporter, context, testContext, ValueType::kUInt,
                      test_values(ValueType::kUInt), "",
                      [](const Subgroup&, uint32_t) -> std::optional<uint32_t> { return 0; });
}

// For both vote tests, the first half of the workgroup is all true and the second half
// alternates, so with contiguous subgroups (the common case) both outcomes are exercised.
DEF_SUBGROUP_TEST(SubgroupAllTest, reporter, context, testContext) {
    std::vector<uint32_t> input(kWorkgroupSize);
    for (uint32_t i = 0; i < kWorkgroupSize; ++i) {
        input[i] = (i < kWorkgroupSize / 2) ? 1 : (i % 2);
    }
    run_subgroup_test(reporter, context, testContext, ValueType::kInt, input,
                      "result = uint(subgroupAll(inData[i] != 0));",
                      [&](const Subgroup& subgroup, uint32_t) -> std::optional<uint32_t> {
                          bool all = true;
                          for (const auto& [_, index] : subgroup.fInvocations) {
                              all &= input[index] != 0;
                          }
                          return all;
                      });
}

DEF_SUBGROUP_TEST(SubgroupAnyTest, reporter, context, testContext) {
    std::vector<uint32_t> input(kWorkgroupSize);
    for (uint32_t i = 0; i < kWorkgroupSize; ++i) {
        input[i] = (i < kWorkgroupSize / 2) ? 0 : (i % 2);
    }
    run_subgroup_test(reporter, context, testContext, ValueType::kInt, input,
                      "result = uint(subgroupAny(inData[i] != 0));",
                      [&](const Subgroup& subgroup, uint32_t) -> std::optional<uint32_t> {
                          bool any = false;
                          for (const auto& [_, index] : subgroup.fInvocations) {
                              any |= input[index] != 0;
                          }
                          return any;
                      });
}

// Each invocation reports word (sk_SubgroupInvocationID % 4) of the ballot, so every word is
// checked, including the words above the subgroup size, which must be zero.
DEF_SUBGROUP_TEST(SubgroupBallotTest, reporter, context, testContext) {
    const std::vector<uint32_t> input = test_values(ValueType::kInt);
    run_subgroup_test(reporter, context, testContext, ValueType::kInt, input,
                      "uint4 ballot = subgroupBallot(inData[i] > 0);\n"
                      "result = ballot[sk_SubgroupInvocationID % 4];",
                      [&](const Subgroup& subgroup,
                          uint32_t invocationID) -> std::optional<uint32_t> {
                          uint32_t words[4] = {};
                          for (const auto& [id, index] : subgroup.fInvocations) {
                              if ((int32_t)input[index] > 0) {
                                  words[id / 32] |= 1u << (id % 32);
                              }
                          }
                          return words[invocationID % 4];
                      });
}

DEF_SUBGROUP_TEST(SubgroupBroadcastTest, reporter, context, testContext) {
    for (ValueType type : kAllTypes) {
        const std::vector<uint32_t> input = test_values(type);
        for (uint32_t lane : {0u, 3u}) {
            const std::string call =
                    "subgroupBroadcast(inData[i], " + std::to_string(lane) + "u)";
            run_subgroup_test(reporter, context, testContext, type, input,
                              "result = " + sksl_bits(type, call) + ";",
                              [&](const Subgroup& subgroup,
                                  uint32_t) -> std::optional<uint32_t> {
                                  // Broadcasting from an inactive or nonexistent invocation is
                                  // undefined.
                                  auto source = subgroup.fInvocations.find(lane);
                                  if (source == subgroup.fInvocations.end()) {
                                      return std::nullopt;
                                  }
                                  return input[source->second];
                              });
        }
    }
}

DEF_SUBGROUP_TEST(SubgroupBroadcastFirstTest, reporter, context, testContext) {
    for (ValueType type : kAllTypes) {
        const std::vector<uint32_t> input = test_values(type);
        run_subgroup_test(reporter, context, testContext, type, input,
                          "result = " + sksl_bits(type, "subgroupBroadcastFirst(inData[i])") + ";",
                          [&](const Subgroup& subgroup, uint32_t) -> std::optional<uint32_t> {
                              // In uniform control flow every invocation in the subgroup is
                              // active, so the first is the one with the lowest id.
                              return input[subgroup.fInvocations.begin()->second];
                          });
    }
}

DEF_SUBGROUP_TEST(SubgroupAddTest, reporter, context, testContext) {
    run_arithmetic_test(
            reporter, context, testContext, "subgroupAdd", ArithOp::kAdd, ArithScope::kReduce);
}

DEF_SUBGROUP_TEST(SubgroupMinTest, reporter, context, testContext) {
    run_arithmetic_test(
            reporter, context, testContext, "subgroupMin", ArithOp::kMin, ArithScope::kReduce);
}

DEF_SUBGROUP_TEST(SubgroupMaxTest, reporter, context, testContext) {
    run_arithmetic_test(
            reporter, context, testContext, "subgroupMax", ArithOp::kMax, ArithScope::kReduce);
}

DEF_SUBGROUP_TEST(SubgroupInclusiveAddTest, reporter, context, testContext) {
    run_arithmetic_test(reporter,
                        context,
                        testContext,
                        "subgroupInclusiveAdd",
                        ArithOp::kAdd,
                        ArithScope::kInclusiveScan);
}

DEF_SUBGROUP_TEST(SubgroupExclusiveAddTest, reporter, context, testContext) {
    run_arithmetic_test(reporter,
                        context,
                        testContext,
                        "subgroupExclusiveAdd",
                        ArithOp::kAdd,
                        ArithScope::kExclusiveScan);
}

// Shuffles with a constant id, ids that are a pattern of sk_SubgroupInvocationID, and an id that
// depends on the data. The result is undefined when the source invocation doesn't exist.
DEF_SUBGROUP_TEST(SubgroupShuffleTest, reporter, context, testContext) {
    // Returns the id an invocation reads from, given its id, its subgroup's size and its input.
    using SourceFn = uint32_t (*)(uint32_t invocationID, uint32_t subgroupSize, uint32_t input);
    for (ValueType type : kAllTypes) {
        const std::pair<std::string, SourceFn> kCases[] = {
                {"3u", [](uint32_t, uint32_t, uint32_t) { return 3u; }},
                {"sk_SubgroupInvocationID ^ 1u",
                 [](uint32_t id, uint32_t, uint32_t) { return id ^ 1; }},
                {"sk_SubgroupSize - 1u - sk_SubgroupInvocationID",
                 [](uint32_t id, uint32_t size, uint32_t) { return size - 1 - id; }},
                // Many-to-one: the low bits of the input's bit pattern.
                {sksl_bits(type, "inData[i]") + " % sk_SubgroupSize",
                 [](uint32_t, uint32_t size, uint32_t input) { return input % size; }},
        };
        const std::vector<uint32_t> input = test_values(type);
        for (const auto& [id, fn] : kCases) {
            const std::string call = "subgroupShuffle(inData[i], " + id + ")";
            const SourceFn sourceID = fn;  // C++17 lambdas can't capture structured bindings.
            run_subgroup_test(reporter,
                              context,
                              testContext,
                              type,
                              input,
                              "result = " + sksl_bits(type, call) + ";",
                              [&](const Subgroup& subgroup,
                                  uint32_t invocationID) -> std::optional<uint32_t> {
                                  const uint32_t self = subgroup.fInvocations.at(invocationID);
                                  auto source = subgroup.fInvocations.find(
                                          sourceID(invocationID, subgroup.fSize, input[self]));
                                  if (source == subgroup.fInvocations.end()) {
                                      return std::nullopt;
                                  }
                                  return input[source->second];
                              });
        }
    }
}

// Exercises subgroup operations inside subgroup-uniform branches and loops (requiring
// SubgroupReconvergence::kUniformControlFlow).
DEF_SUBGROUP_TEST(SubgroupUniformControlFlowTest, reporter, context, testContext) {
    if (context->priv().caps()->subgroupReconvergence() <
        SubgroupReconvergence::kUniformControlFlow) {
        return;
    }
    const std::vector<uint32_t> input = test_values(ValueType::kUInt);
    const std::string body =
            "uint v = inData[i];\n"
            "if ((sk_SubgroupID & 1u) == 0u) {\n"
            "    v = subgroupInclusiveAdd(v);\n"
            "} else {\n"
            "    v = subgroupBroadcastFirst(v);\n"
            "}\n"
            "uint steps = (sk_SubgroupID & 3u) + 1u;\n"
            "for (uint step = 0u; step < steps; ++step) {\n"
            "    v += subgroupExclusiveAdd(uint(1)) + 16u;\n"
            "}\n"
            "result = v;";
    ComputeStep::Requirements reqs;
    reqs.fRequiredSubgroupReconvergence = SubgroupReconvergence::kUniformControlFlow;
    run_subgroup_test(
            reporter,
            context,
            testContext,
            ValueType::kUInt,
            input,
            body,
            [&](const Subgroup& subgroup, uint32_t invocationID) -> std::optional<uint32_t> {
                std::map<uint32_t, uint32_t> vals;
                if ((subgroup.fID & 1u) == 0u) {
                    uint32_t sum = 0;
                    for (const auto& [id, idx] : subgroup.fInvocations) {
                        sum += input[idx];
                        vals[id] = sum;
                    }
                } else {
                    const uint32_t first = input[subgroup.fInvocations.begin()->second];
                    for (const auto& [id, _] : subgroup.fInvocations) {
                        vals[id] = first;
                    }
                }
                const uint32_t steps = (subgroup.fID & 3u) + 1u;
                for (uint32_t step = 0; step < steps; ++step) {
                    uint32_t rank = 0;
                    for (auto& [_, v] : vals) {
                        v += rank + 16u;
                        ++rank;
                    }
                }
                return vals.at(invocationID);
            },
            reqs);
}

// Exercises subgroup operations inside an intra-subgroup divergent branch and after its merge
// point (requiring SubgroupReconvergence::kMaximal). Both arms intentionally execute an identical
// `subgroupAdd(v)`: maximal reconvergence forbids hoisting or sinking the call out of the branch
// (which would sum all lanes together and double the outer `subgroupAdd(v)` — a failure observed
// with Metal's shader compiler, so MtlCaps/DawnCaps only advertise kUniformControlFlow on Metal),
// while the outer `subgroupAdd(v)` requires all lanes to have reconverged after the merge point.
DEF_SUBGROUP_TEST(SubgroupMaximalReconvergenceTest, reporter, context, testContext) {
    if (context->priv().caps()->subgroupReconvergence() < SubgroupReconvergence::kMaximal) {
        return;
    }
    const std::vector<uint32_t> input = test_values(ValueType::kUInt);
    const std::string body =
            "uint v = inData[i];\n"
            "if ((sk_SubgroupInvocationID & 1u) == 0u) {\n"
            "    v = subgroupAdd(v);\n"
            "} else {\n"
            "    v = subgroupAdd(v);\n"
            "}\n"
            "result = subgroupAdd(v);";
    ComputeStep::Requirements reqs;
    reqs.fRequiredSubgroupReconvergence = SubgroupReconvergence::kMaximal;
    run_subgroup_test(
            reporter,
            context,
            testContext,
            ValueType::kUInt,
            input,
            body,
            [&](const Subgroup& subgroup, uint32_t) -> std::optional<uint32_t> {
                uint32_t evenSum = 0, evenCount = 0;
                uint32_t oddSum = 0, oddCount = 0;
                for (const auto& [id, idx] : subgroup.fInvocations) {
                    if ((id & 1u) == 0u) {
                        evenSum += input[idx];
                        ++evenCount;
                    } else {
                        oddSum += input[idx];
                        ++oddCount;
                    }
                }
                return evenCount * evenSum + oddCount * oddSum;
            },
            reqs);
}

// Graphite only enables compute when the device meets ComputeCaps' minimum limits. Subgroup
// support is optional on top of compute, and is never exposed when compute is disabled.
DEF_GRAPHITE_TEST_FOR_ALL_CONTEXTS(ComputeSupportRequirementsTest,
                                   reporter,
                                   context,
                                   CtsEnforcement::kNever) {
    const Caps* caps = context->priv().caps();
    const SkSL::ShaderCaps* shaderCaps = caps->shaderCaps();
    const std::optional<ComputeCaps>& compute = caps->computeCaps();
    const bool subgroupSupport = caps->subgroupSupport();
    REPORTER_ASSERT(reporter, caps->computeSupport() == compute.has_value());
    REPORTER_ASSERT(reporter, subgroupSupport == shaderCaps->fSubgroupSupport);
    REPORTER_ASSERT(reporter, !subgroupSupport || compute.has_value());
    REPORTER_ASSERT(reporter, !subgroupSupport || compute->fSubgroupSizeRange.has_value());
    REPORTER_ASSERT(reporter, !shaderCaps->fSubgroupUniformControlFlow || subgroupSupport);
    REPORTER_ASSERT(reporter, !shaderCaps->fSubgroupMaximalReconvergence || subgroupSupport);
    const SubgroupReconvergence reconv = caps->subgroupReconvergence();
    if (shaderCaps->fSubgroupMaximalReconvergence) {
        REPORTER_ASSERT(reporter, reconv == SubgroupReconvergence::kMaximal);
    } else if (shaderCaps->fSubgroupUniformControlFlow) {
        REPORTER_ASSERT(reporter, reconv == SubgroupReconvergence::kUniformControlFlow);
    } else {
        REPORTER_ASSERT(reporter, reconv == SubgroupReconvergence::kNone);
    }
    if (compute) {
        REPORTER_ASSERT(reporter, compute->meetsMinimumLimits());
        REPORTER_ASSERT(reporter,
                        !compute->fSubgroupSizeRange || compute->fSubgroupSizeRange->isValid());
        REPORTER_ASSERT(reporter,
                        !compute->fMaxWorkgroupSubgroups ||
                                (compute->fSubgroupSizeRange.has_value() &&
                                 *compute->fMaxWorkgroupSubgroups > 0));
    }
}

// A required subgroup size range is supported when the device's ComputeCaps::fSubgroupSizeRange is
// already inside it (no locking needed), or on Vulkan with subgroup size control when a valid
// power-of-two in the intersection fits within ComputeCaps::fMaxWorkgroupSubgroups. Unsupported
// ranges are flagged invalid by ComputeStep::isValid() and rejected by DispatchGroup::Builder.
DEF_SUBGROUP_TEST(SubgroupRequiredSizeRangeTest, reporter, context, testContext) {
    for (SubgroupSizeRange invalid : {SubgroupSizeRange{0, 0},
                                      SubgroupSizeRange{0, 32},
                                      SubgroupSizeRange{32, 16},
                                      SubgroupSizeRange{24, 24},
                                      SubgroupSizeRange{16, 24}}) {
        REPORTER_ASSERT(reporter, !invalid.isValid());
    }
    for (SubgroupSizeRange valid : {SubgroupSizeRange::Exact(32), SubgroupSizeRange{8, 64}}) {
        REPORTER_ASSERT(reporter, valid.isValid());
    }

    const Caps* caps = context->priv().caps();
    const std::optional<ComputeCaps>& compute = caps->computeCaps();
    const std::optional<SubgroupSizeRange> devRange =
            compute ? compute->fSubgroupSizeRange : std::nullopt;
    const bool sizeControl = compute && compute->supportsSubgroupSizeControl();

    // Test supported ranges and verify the GPU executes with full subgroups whose sizes fall
    // inside the range (and at the exact locked size whenever Vulkan locks a size).
    if (caps->subgroupSupport()) {
        SkASSERT(devRange);
        std::vector<SubgroupSizeRange> ranges = {
                *devRange,
                {std::max(1u, devRange->fMin / 2), devRange->fMax * 2},
        };
        if (sizeControl && devRange->fMin < devRange->fMax) {
            ranges.push_back(SubgroupSizeRange::Exact(devRange->fMin));
            ranges.push_back(SubgroupSizeRange::Exact(devRange->fMax));
            if (devRange->fMin * 2 <= devRange->fMax) {
                ranges.push_back({devRange->fMin * 2, devRange->fMax});
            }
        }

        for (SubgroupSizeRange required : ranges) {
            ComputeStep::Requirements reqs;
            reqs.fRequiredSubgroupSizeRange = required;
            SubgroupTestStep step(caps,
                                  ValueType::kUInt,
                                  test_values(ValueType::kUInt),
                                  "result = sk_SubgroupSize;",
                                  reqs);
            REPORTER_ASSERT(reporter, step.requiresSubgroups());
            if (!step.isValid()) {
                continue;
            }
            const bool alreadyContained = required.contains(*devRange);
            const std::optional<uint32_t> resolved = step.requiredSubgroupSize();
            if (alreadyContained || !sizeControl) {
                REPORTER_ASSERT(reporter, !resolved.has_value());
            } else {
                REPORTER_ASSERT(reporter, resolved.has_value() && required.contains(*resolved));
            }
            std::vector<InvocationResult> results = dispatch(reporter, context, testContext, &step);
            if (results.empty()) {
                return;
            }
            for (const auto& [subgroupID, subgroup] : group_by_subgroup(reporter, results)) {
                REPORTER_ASSERT(reporter,
                                required.contains(subgroup.fSize),
                                "required [%u, %u]: subgroup %u has size %u",
                                required.fMin,
                                required.fMax,
                                subgroupID,
                                subgroup.fSize);
                if (resolved) {
                    REPORTER_ASSERT(reporter,
                                    subgroup.fSize == *resolved,
                                    "required [%u, %u]: subgroup %u has size %u, expected %u",
                                    required.fMin,
                                    required.fMax,
                                    subgroupID,
                                    subgroup.fSize,
                                    *resolved);
                }
                REPORTER_ASSERT(reporter,
                                subgroup.fInvocations.size() == subgroup.fSize,
                                "required [%u, %u]: subgroup %u has %zu of %u invocations",
                                required.fMin,
                                required.fMax,
                                subgroupID,
                                subgroup.fInvocations.size(),
                                subgroup.fSize);
            }
        }
    } else {
        // Without subgroupSupport(), a step with Flags::kRequiresSubgroups must be rejected even
        // when no subgroup size range is specified.
        SubgroupTestStep step(
                caps, ValueType::kUInt, test_values(ValueType::kUInt), "result = 0u;");
        REPORTER_ASSERT(reporter, step.requiresSubgroups());
        REPORTER_ASSERT(reporter, !step.isValid());
        REPORTER_ASSERT(reporter, !step.requiredSubgroupSize().has_value());
        std::unique_ptr<Recorder> recorder = context->makeRecorder();
        DispatchGroup::Builder builder(recorder.get());
        REPORTER_ASSERT(reporter, !builder.appendStep(&step));
    }

    // A required subgroup size range is independent of Flags::kRequiresSubgroups: a non-subgroup
    // step may declare one even with a workgroup width that isn't a multiple of the subgroup size.
    if (devRange) {
        class NonSubgroupRangeStep final : public ComputeStep {
        public:
            NonSubgroupRangeStep(const Caps* c, SubgroupSizeRange range)
                    : ComputeStep(c,
                                  /*name=*/"NonSubgroupRangeStep",
                                  /*localDispatchSize=*/{4, 1, 1},
                                  /*resources=*/{{
                                          /*type=*/ResourceType::kStorageBuffer,
                                          /*flow=*/DataFlow::kShared,
                                          /*policy=*/ResourcePolicy::kMapped,
                                          /*slot=*/0,
                                          /*sksl=*/"outputBlock { uint outData[]; }",
                                  }},
                                  /*workgroupBuffers=*/{},
                                  Flags::kNone,
                                  Requirements{range}) {}

            std::string computeSkSL() const override {
                return "void main() { outData[sk_LocalInvocationIndex] = 1u; }\n";
            }
            size_t calculateBufferSize(int, const ResourceDesc&) const override {
                return 4 * sizeof(uint32_t);
            }
        };

        NonSubgroupRangeStep step(caps, *devRange);
        REPORTER_ASSERT(reporter, !step.requiresSubgroups());
        REPORTER_ASSERT(reporter, step.isValid());
        REPORTER_ASSERT(reporter, !step.requiredSubgroupSize().has_value());
        if (sizeControl && devRange->fMin < devRange->fMax) {
            NonSubgroupRangeStep lockedStep(caps, SubgroupSizeRange::Exact(devRange->fMin));
            REPORTER_ASSERT(reporter, !lockedStep.requiresSubgroups());
            REPORTER_ASSERT(reporter, lockedStep.isValid());
            REPORTER_ASSERT(reporter, lockedStep.requiredSubgroupSize() == devRange->fMin);
        }
    }

    // Test valid but unsupported ranges: ComputeStep and DispatchGroup::Builder must reject them.
    std::vector<SubgroupSizeRange> unsupported;
    if (!devRange) {
        unsupported.push_back(SubgroupSizeRange::Exact(32));
    } else {
        if (devRange->fMax < 1024) {
            unsupported.push_back(SubgroupSizeRange::Exact(1024));
        }
        if (devRange->fMin > 1) {
            unsupported.push_back(SubgroupSizeRange::Exact(devRange->fMin / 2));
        }
        unsupported.push_back(SubgroupSizeRange::Exact(devRange->fMax * 2));
        if (!sizeControl && devRange->fMin < devRange->fMax) {
            unsupported.push_back(SubgroupSizeRange::Exact(devRange->fMin));
            unsupported.push_back(SubgroupSizeRange::Exact(devRange->fMax));
        }
    }
    for (SubgroupSizeRange badRange : unsupported) {
        ComputeStep::Requirements reqs;
        reqs.fRequiredSubgroupSizeRange = badRange;
        SubgroupTestStep step(
                caps, ValueType::kUInt, test_values(ValueType::kUInt), "result = 0u;", reqs);
        REPORTER_ASSERT(reporter, !step.isValid());
        REPORTER_ASSERT(reporter, !step.requiredSubgroupSize().has_value());
        std::unique_ptr<Recorder> recorder = context->makeRecorder();
        DispatchGroup::Builder builder(recorder.get());
        REPORTER_ASSERT(reporter, !builder.appendStep(&step));
    }
}

// Verifies that ComputeStep validates Requirements::fRequiredSubgroupReconvergence against
// Caps::subgroupReconvergence() and causes DispatchGroup::Builder to reject unsupported steps.
DEF_SUBGROUP_TEST(SubgroupRequiredReconvergenceTest, reporter, context, testContext) {
    const Caps* caps = context->priv().caps();
    const std::optional<ComputeCaps>& compute = caps->computeCaps();
    const std::vector<uint32_t> input = test_values(ValueType::kUInt);
    const bool hasCompute = caps->computeSupport();
    const bool hasSubgroups = caps->subgroupSupport();
    const bool fullSubgroupsAligned =
            !hasSubgroups || (compute && compute->fSubgroupSizeRange &&
                              kWorkgroupSize % compute->fSubgroupSizeRange->fMax == 0);
    const SubgroupReconvergence devReconv = caps->subgroupReconvergence();

    for (SubgroupReconvergence required : {SubgroupReconvergence::kNone,
                                           SubgroupReconvergence::kUniformControlFlow,
                                           SubgroupReconvergence::kMaximal}) {
        ComputeStep::Requirements reqs;
        reqs.fRequiredSubgroupReconvergence = required;
        SubgroupTestStep step(caps, ValueType::kUInt, input, "result = 0u;", reqs);
        const bool expectedValid =
                hasCompute && hasSubgroups && fullSubgroupsAligned && devReconv >= required;
        REPORTER_ASSERT(reporter, step.requiresSubgroups());
        REPORTER_ASSERT(reporter, step.requiredSubgroupReconvergence() == required);
        REPORTER_ASSERT(reporter, step.isValid() == expectedValid);
        if (!expectedValid) {
            REPORTER_ASSERT(reporter, !step.requiredSubgroupSize().has_value());
            std::unique_ptr<Recorder> recorder = context->makeRecorder();
            DispatchGroup::Builder builder(recorder.get());
            REPORTER_ASSERT(reporter, !builder.appendStep(&step));
        }
    }
}
