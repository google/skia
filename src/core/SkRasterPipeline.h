/*
 * Copyright 2016 Google Inc.
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#ifndef SkRasterPipeline_DEFINED
#define SkRasterPipeline_DEFINED

#include "include/core/SkColor.h"
#include "include/core/SkSpan.h"
#include "include/core/SkTypes.h"
#include "include/private/SkMacros.h"
#include "include/private/SkTArray.h"
#include "src/core/SkArenaAlloc.h"
#include "src/core/SkRasterPipelineOpContexts.h"
#include "src/partition_alloc/raw_ptr_exclusion.h"

#include <cstddef>
#include <cstdint>

class SkMatrix;
enum class SkRasterPipelineOp;
enum SkColorType : int;
struct SkImageInfo;
struct skcms_TransferFunction;

#if __has_cpp_attribute(clang::musttail) && !defined(__EMSCRIPTEN__) && !defined(SK_CPU_ARM32) && \
        !defined(SK_CPU_LOONGARCH) && !defined(SK_CPU_PPC) && \
        !(defined(_WIN32) && defined(SK_BUILD_FOR_ANDROID_FRAMEWORK))
    // [[clang::musttail]] is disabled for the Android version of Skia running on Windows as it
    // causes crashes (This is probably related to http://crbug.com/1505442).
    #define SK_HAS_MUSTTAIL 1
#else
    #define SK_HAS_MUSTTAIL 0
#endif

/**
 * SkRasterPipeline provides a cheap way to chain together a pixel processing pipeline.
 *
 * It's particularly designed for situations where the potential pipeline is extremely
 * combinatoric: {N dst formats} x {M source formats} x {K mask formats} x {C transfer modes} ...
 * No one wants to write specialized routines for all those combinations, and if we did, we'd
 * end up bloating our code size dramatically.  SkRasterPipeline stages can be chained together
 * at runtime, so we can scale this problem linearly rather than combinatorically.
 *
 * Each stage is represented by a function conforming to a common interface and by an
 * arbitrary context pointer.  The stage function arguments and calling convention are
 * designed to maximize the amount of data we can pass along the pipeline cheaply, and
 * vary depending on CPU feature detection.
 */

// Raster pipeline programs are stored as a contiguous array of SkRasterPipelineStages.
SK_BEGIN_REQUIRE_DENSE
struct SkRasterPipelineStage {
    // `fn` holds a function pointer from `ops_lowp` or `ops_highp` in SkOpts.cpp. These functions
    // correspond to operations from the SkRasterPipelineOp enum in SkRasterPipelineOpList.h. The
    // exact function pointer type varies depending on architecture (specifically, look for `using
    // Stage =` in SkRasterPipeline_opts.h).
    void (*fn)();

    // `ctx` holds data used by the stage function.
    // Most context structures are declared in SkRasterPipelineOpContexts.h, and have names ending
    // in Ctx (e.g. "SkRasterPipelineContexts::SamplerCtx"). Some Raster Pipeline stages pack
    // non-pointer data into this field using `SkRPCtxUtils::Pack`.
    RAW_PTR_EXCLUSION void* ctx;  // RAW_PTR_EXCLUSION: pointer used to pack integers.
};
SK_END_REQUIRE_DENSE

class SkRasterPipeline {
public:
    explicit SkRasterPipeline(SkArenaAlloc*);

    SkRasterPipeline(const SkRasterPipeline&) = delete;
    SkRasterPipeline(SkRasterPipeline&&)      = default;

    SkRasterPipeline& operator=(const SkRasterPipeline&) = delete;
    SkRasterPipeline& operator=(SkRasterPipeline&&)      = default;

    void reset();

    void append(SkRasterPipelineOp, void* = nullptr);
    void append(SkRasterPipelineOp op, const void* ctx) { this->append(op,const_cast<void*>(ctx)); }
    void append(SkRasterPipelineOp, uintptr_t ctx);

    // Append all stages to this pipeline.
    void extend(const SkRasterPipeline&);

    // Runs the pipeline in 2d from (x,y) inclusive to (x+w,y+h) exclusive.
    void run(size_t x, size_t y, size_t w, size_t h) const;

    // A lightweight, trivially copyable handle returned by compile(). It points into the
    // pipeline's SkArenaAlloc and must not outlive it.
    class CompiledPipeline {
    public:
        CompiledPipeline() = default;

        explicit operator bool() const { return fStartPipeline != nullptr; }

        void operator()(size_t x, size_t y, size_t w, size_t h) const {
            SkASSERT(fStartPipeline);
            fStartPipeline(
                    x, y, x + w, y + h, fProgram, SkSpan{fPatches, fNumPatches}, fTailPointer);
        }

    private:
        friend class SkRasterPipeline;

        using StartPipelineFn = void (*)(size_t,
                                         size_t,
                                         size_t,
                                         size_t,
                                         SkRasterPipelineStage* program,
                                         SkSpan<SkRasterPipelineContexts::MemoryCtxPatch>,
                                         uint8_t*);

        CompiledPipeline(StartPipelineFn startPipeline,
                         SkRasterPipelineStage* program,
                         SkSpan<SkRasterPipelineContexts::MemoryCtxPatch> patches,
                         uint8_t* tailPointer)
                : fStartPipeline(startPipeline)
                , fProgram(program)
                , fPatches(patches.data())
                , fTailPointer(tailPointer)
                , fNumPatches(patches.size()) {}

        StartPipelineFn fStartPipeline = nullptr;
        // RAW_PTR_EXCLUSION: Points into SkArenaAlloc; keep trivially destructible.
        RAW_PTR_EXCLUSION SkRasterPipelineStage* fProgram = nullptr;
        RAW_PTR_EXCLUSION SkRasterPipelineContexts::MemoryCtxPatch* fPatches = nullptr;
        RAW_PTR_EXCLUSION uint8_t* fTailPointer = nullptr;
        size_t fNumPatches = 0;
    };

    // Builds the program in alloc once, amortizing run() setup cost across calls.
    CompiledPipeline compile() const;

    // Callers can inspect the stage list for debugging purposes.
    struct StageList {
        // RAW_PTR_EXCLUSION: Allocated via SkArenaAlloc::makeArrayDefault(), destructors aren't run
        RAW_PTR_EXCLUSION StageList* prev;
        SkRasterPipelineOp  stage;
        RAW_PTR_EXCLUSION void* ctx;  // RAW_PTR_EXCLUSION: pointer used to pack integers.
    };

    static const char* GetOpName(SkRasterPipelineOp op);
    const StageList* getStageList() const { return fStages; }
    int getNumStages() const { return fNumStages; }

    // Prints the entire StageList using SkDebugf.
    void dump() const;

    // Appends a stage for the specified matrix.
    // Tries to optimize the stage by analyzing the type of matrix.
    void appendMatrix(SkArenaAlloc*, const SkMatrix&);

    // Appends a stage for a constant uniform color.
    // Tries to optimize the stage based on the color.
    void appendConstantColor(SkArenaAlloc*, const float rgba[4]);

    void appendConstantColor(SkArenaAlloc* alloc, const SkColor4f& color) {
        this->appendConstantColor(alloc, color.vec());
    }

    // Like appendConstantColor() but only affecting r,g,b, ignoring the alpha channel.
    void appendSetRGB(SkArenaAlloc*, const float rgb[3]);

    void appendSetRGB(SkArenaAlloc* alloc, const SkColor4f& color) {
        this->appendSetRGB(alloc, color.vec());
    }

    void appendLoad(SkColorType, const SkRasterPipelineContexts::MemoryCtx*);
    void appendLoadDst(SkColorType, const SkRasterPipelineContexts::MemoryCtx*);
    void appendStore(SkColorType, const SkRasterPipelineContexts::MemoryCtx*);

    void appendClampIfNormalized(const SkImageInfo&);

    void appendTransferFunction(const skcms_TransferFunction&);

    void appendStackRewind();

    bool empty() const { return fStages == nullptr; }

private:
    bool buildLowpPipeline(SkRasterPipelineStage* ip) const;
    void buildHighpPipeline(SkRasterPipelineStage* ip) const;

    using StartPipelineFn = CompiledPipeline::StartPipelineFn;
    StartPipelineFn buildPipeline(SkRasterPipelineStage*) const;

    void uncheckedAppend(SkRasterPipelineOp, void*);
    int stagesNeeded() const;

    void addMemoryContext(SkRasterPipelineContexts::MemoryCtx*,
                          int bytesPerPixel,
                          bool load,
                          bool store);
    uint8_t* tailPointer();

    // RAW_PTR_EXCLUSION: Performance: +43% on runtime_filtercolor4f.
    RAW_PTR_EXCLUSION SkArenaAlloc*                        fAlloc;
    RAW_PTR_EXCLUSION SkRasterPipelineContexts::RewindCtx* fRewindCtx;
    // A linked list of stages. fStages and getStageList() return the latest stage.
    RAW_PTR_EXCLUSION StageList* fStages;
    RAW_PTR_EXCLUSION uint8_t*   fTailPointer;
    int                         fNumStages;

    // Only 1 in 2 million CPU-backend pipelines used more than two MemoryCtxs.
    // (See the comment in SkRasterPipelineOpContexts.h for how MemoryCtx patching works)
    skia_private::STArray<2, SkRasterPipelineContexts::MemoryCtxInfo> fMemoryCtxInfos;
};

template <size_t bytes>
class SkRasterPipeline_ : public SkRasterPipeline {
public:
    SkRasterPipeline_()
        : SkRasterPipeline(&fBuiltinAlloc) {}

private:
    SkSTArenaAlloc<bytes> fBuiltinAlloc;
};


#endif//SkRasterPipeline_DEFINED
