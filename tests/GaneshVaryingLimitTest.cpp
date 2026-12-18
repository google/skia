/*
 * Copyright 2026 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkAlphaType.h"
#include "include/core/SkBlendMode.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkColorType.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkMatrix.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPoint.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkShader.h"
#include "include/core/SkString.h"
#include "include/core/SkSurface.h"
#include "include/core/SkSurfaceProps.h"
#include "include/core/SkTileMode.h"
#include "include/core/SkTypes.h"
#include "include/effects/SkGradient.h"
#include "include/gpu/GpuTypes.h"
#include "include/gpu/ganesh/GrContextOptions.h"
#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/ganesh/SkSurfaceGanesh.h"
#include "include/gpu/ganesh/mock/GrMockTypes.h"
#include "include/private/gpu/ganesh/GrTypesPriv.h"
#include "src/core/SkArenaAlloc.h"
#include "src/core/SkPointPriv.h"
#include "src/core/SkSLTypeShared.h"
#include "src/gpu/KeyBuilder.h"
#include "src/gpu/SkBackingFit.h"
#include "src/gpu/ganesh/GrAppliedClip.h"
#include "src/gpu/ganesh/GrCaps.h"
#include "src/gpu/ganesh/GrDirectContextPriv.h"
#include "src/gpu/ganesh/GrGeometryProcessor.h"
#include "src/gpu/ganesh/GrGpu.h"
#include "src/gpu/ganesh/GrOpFlushState.h"
#include "src/gpu/ganesh/GrPipeline.h"
#include "src/gpu/ganesh/GrProcessorSet.h"
#include "src/gpu/ganesh/GrProgramInfo.h"
#include "src/gpu/ganesh/GrShaderCaps.h"
#include "src/gpu/ganesh/SurfaceDrawContext.h"
#include "src/gpu/ganesh/glsl/GrGLSLFragmentShaderBuilder.h"
#include "src/gpu/ganesh/glsl/GrGLSLVarying.h"
#include "src/gpu/ganesh/glsl/GrGLSLVertexGeoBuilder.h"
#include "src/gpu/ganesh/ops/GrMeshDrawOp.h"
#include "src/gpu/ganesh/ops/GrOp.h"
#include "src/gpu/ganesh/ops/GrSimpleMeshDrawOpHelper.h"
#include "tests/CtsEnforcement.h"
#include "tests/Test.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

class GrDstProxyView;
class GrGLSLProgramDataManager;
class GrMeshDrawTarget;
class GrRecordingContext;
class GrSurfaceProxyView;
enum class GrXferBarrierFlags;
struct GrSimpleMesh;

namespace {

class VaryingCountOp : public GrMeshDrawOp {
public:
    DEFINE_OP_CLASS_ID

    const char* name() const override { return "VaryingCountOp"; }

    static GrOp::Owner Make(GrRecordingContext* rContext, int numVaryings) {
        return GrOp::Make<VaryingCountOp>(rContext, numVaryings);
    }

    FixedFunctionFlags fixedFunctionFlags() const override { return FixedFunctionFlags::kNone; }

    GrProcessorSet::Analysis finalize(const GrCaps&, const GrAppliedClip*, GrClampType) override {
        return GrProcessorSet::EmptySetAnalysis();
    }

private:
    friend class ::GrOp;

    explicit VaryingCountOp(int numVaryings) : INHERITED(ClassID()), fNumVaryings(numVaryings) {
        this->setBounds(SkRect::MakeWH(1.f, 1.f), HasAABloat::kNo, IsHairline::kNo);
    }

    GrProgramInfo* programInfo() override { return fProgramInfo; }

    void onCreateProgramInfo(const GrCaps* caps,
                             SkArenaAlloc* arena,
                             const GrSurfaceProxyView& writeView,
                             bool usesMSAASurface,
                             GrAppliedClip&& appliedClip,
                             const GrDstProxyView& dstProxyView,
                             GrXferBarrierFlags renderPassXferBarriers,
                             GrLoadOp colorLoadOp) override {
        class GP : public GrGeometryProcessor {
        public:
            static GrGeometryProcessor* Make(SkArenaAlloc* arena, int numVaryings) {
                return arena->make([&](void* ptr) { return new (ptr) GP(numVaryings); });
            }

            const char* name() const override { return "VaryingCountGP"; }

            void addToKey(const GrShaderCaps&, skgpu::KeyBuilder* b) const override {
                b->add32(fNumVaryings);
            }

            std::unique_ptr<ProgramImpl> makeProgramImpl(const GrShaderCaps&) const override {
                class Impl : public ProgramImpl {
                public:
                    void setData(const GrGLSLProgramDataManager&,
                                 const GrShaderCaps&,
                                 const GrGeometryProcessor&) override {}

                private:
                    void onEmitCode(EmitArgs& args, GrGPArgs* gpArgs) override {
                        const GP& gp = args.fGeomProc.cast<GP>();
                        args.fVaryingHandler->emitAttributes(gp);
                        WriteOutputPosition(args.fVertBuilder, gpArgs, gp.fPos.name());

                        args.fFragBuilder->codeAppend("float4 sum = float4(0);");
                        for (int i = 0; i < gp.fNumVaryings; ++i) {
                            GrGLSLVarying v(SkSLType::kFloat4);
                            SkString name = SkStringPrintf("var%d", i);
                            args.fVaryingHandler->addVarying(name.c_str(), &v);
                            args.fVertBuilder->codeAppendf("%s = float4(%s.x, %s.y, %.6f, 1.0);",
                                                           v.vsOut(),
                                                           gp.fPos.name(),
                                                           gp.fPos.name(),
                                                           (i + 1) * 0.01f);
                            args.fFragBuilder->codeAppendf("sum += %s;", v.fsIn());
                        }
                        args.fFragBuilder->codeAppendf("half4 %s = half4(sum);", args.fOutputColor);
                        args.fFragBuilder->codeAppendf(
                                "const half4 %s = half4(1);", args.fOutputCoverage);
                    }
                };
                return std::make_unique<Impl>();
            }

        private:
            explicit GP(int numVaryings)
                    : INHERITED(kGP_ClassID)
                    , fNumVaryings(numVaryings)
                    , fPos("pos", kFloat2_GrVertexAttribType, SkSLType::kFloat2) {
                this->setVertexAttributesWithImplicitOffsets(&fPos, 1);
            }

            int fNumVaryings;
            Attribute fPos;

            using INHERITED = GrGeometryProcessor;
        };

        fProgramInfo = GrSimpleMeshDrawOpHelper::CreateProgramInfo(caps,
                                                                   arena,
                                                                   writeView,
                                                                   usesMSAASurface,
                                                                   std::move(appliedClip),
                                                                   dstProxyView,
                                                                   GP::Make(arena, fNumVaryings),
                                                                   GrProcessorSet::MakeEmptySet(),
                                                                   GrPrimitiveType::kTriangles,
                                                                   renderPassXferBarriers,
                                                                   colorLoadOp,
                                                                   GrPipeline::InputFlags::kNone);
    }

    bool onPrepareDraws(GrMeshDrawTarget* target) override {
        if (!fProgramInfo) {
            this->createProgramInfo(target);
            if (!fProgramInfo) {
                return false;
            }
        }
        size_t vertexStride = fProgramInfo->geomProc().vertexStride();
        QuadHelper helper(target, vertexStride, 1);
        if (!helper.vertices()) {
            return false;
        }
        SkPointPriv::SetRectTriStrip(
                reinterpret_cast<SkPoint*>(helper.vertices()), 0.f, 0.f, 1.f, 1.f, vertexStride);
        fMesh = helper.mesh();
        return true;
    }

    bool onExecute(GrOpFlushState* flushState, const SkRect& chainBounds) override {
        if (!fMesh) {
            return true;
        }
        if (!fProgramInfo) {
            return false;
        }
        flushState->bindPipelineAndScissorClip(*fProgramInfo, chainBounds);
        flushState->bindTextures(fProgramInfo->geomProc(), nullptr, fProgramInfo->pipeline());
        return flushState->drawMesh(*fMesh);
    }

    int fNumVaryings;
    GrSimpleMesh* fMesh = nullptr;
    GrProgramInfo* fProgramInfo = nullptr;

    using INHERITED = GrMeshDrawOp;
};

sk_sp<SkShader> make_perspective_gradient_tree(int leafCount) {
    SkASSERT(leafCount > 0);
    std::vector<sk_sp<SkShader>> nodes;
    nodes.reserve(leafCount);
    const SkPoint pts[2] = {{0.f, 0.f}, {16.f, 16.f}};
    for (int i = 0; i < leafCount; ++i) {
        float t = static_cast<float>(i + 1) / static_cast<float>(leafCount + 1);
        const SkColor4f colors[2] = {
                {t, 0.3f, 1.0f - t, 0.5f},
                {1.0f - t, 0.7f, t, 0.5f},
        };
        SkMatrix lm;
        lm.setTranslate(static_cast<SkScalar>(i % 7), static_cast<SkScalar>(i / 7));
        lm.setPerspX(1e-4f * (i + 1));
        lm.setPerspY(-5e-5f * (i + 1));
        nodes.push_back(SkShaders::LinearGradient(
                pts, SkGradient(SkGradient::Colors(colors, SkTileMode::kClamp), {}), &lm));
    }
    while (nodes.size() > 1) {
        std::vector<sk_sp<SkShader>> next;
        next.reserve((nodes.size() + 1) / 2);
        for (size_t i = 0; i < nodes.size(); i += 2) {
            if (i + 1 < nodes.size()) {
                next.push_back(SkShaders::Blend(SkBlendMode::kSrcOver, nodes[i], nodes[i + 1]));
            } else {
                next.push_back(std::move(nodes[i]));
            }
        }
        nodes = std::move(next);
    }
    return std::move(nodes[0]);
}

void run_gp_varying_test(skiatest::Reporter* reporter,
                         const sk_gpu_test::ContextInfo& ctxInfo,
                         int delta,
                         bool expectSuccess) {
    GrDirectContext* dContext = ctxInfo.directContext();
    const int maxVaryings = dContext->priv().caps()->shaderCaps()->fMaxVaryings;
    REPORTER_ASSERT(reporter, maxVaryings > 0 && maxVaryings <= 64);
    if (maxVaryings <= 0) {
        return;
    }

    auto sdc = skgpu::ganesh::SurfaceDrawContext::Make(dContext,
                                                       GrColorType::kRGBA_8888,
                                                       nullptr,
                                                       SkBackingFit::kApprox,
                                                       {1, 1},
                                                       SkSurfaceProps(),
                                                       /*label=*/{});
    REPORTER_ASSERT(reporter, sdc);
    if (!sdc) {
        return;
    }

    dContext->flushAndSubmit();
    dContext->priv().resetGpuStats();
    sdc->discard();
    sdc->addDrawOp(VaryingCountOp::Make(dContext, maxVaryings + delta));
    REPORTER_ASSERT(reporter, dContext->flushAndSubmit().fSuccess == expectSuccess);
#if GR_GPU_STATS
    const GrGpu::Stats* stats = dContext->priv().getGpu()->stats();
    if (expectSuccess) {
        REPORTER_ASSERT(reporter, stats->numDraws() == 1);
        REPORTER_ASSERT(reporter, stats->numFailedDraws() == 0);
    } else {
        REPORTER_ASSERT(reporter, stats->numDraws() == 0);
        REPORTER_ASSERT(reporter, stats->numFailedDraws() == 1);
    }
#endif
}

}  // namespace

DEF_GANESH_TEST(GaneshVaryingLimit_MockCaps, reporter, options, CtsEnforcement::kNever) {
    GrMockOptions defaultOpts;
    sk_sp<GrDirectContext> defaultCtx = GrDirectContext::MakeMock(&defaultOpts, options);
    REPORTER_ASSERT(reporter, defaultCtx);
    if (defaultCtx) {
        REPORTER_ASSERT(reporter,
                        defaultCtx->priv().caps()->shaderCaps()->fMaxVaryings ==
                                defaultOpts.fMaxVaryings);
    }

    GrMockOptions customOpts;
    customOpts.fMaxVaryings = 12;
    sk_sp<GrDirectContext> customCtx = GrDirectContext::MakeMock(&customOpts, options);
    REPORTER_ASSERT(reporter, customCtx);
    if (customCtx) {
        REPORTER_ASSERT(reporter, customCtx->priv().caps()->shaderCaps()->fMaxVaryings == 12);
    }
}

DEF_GANESH_TEST(GaneshVaryingLimit_GeometryProcessorAtLimit,
                reporter,
                options,
                CtsEnforcement::kNever) {
    skiatest::RunWithGaneshTestContexts(
            [](skiatest::Reporter* r, const sk_gpu_test::ContextInfo& ctxInfo) {
                run_gp_varying_test(r, ctxInfo, /*delta=*/0, /*expectSuccess=*/true);
            },
            &skgpu::IsRenderingContext,
            reporter,
            options);
}

DEF_GANESH_TEST(GaneshVaryingLimit_GeometryProcessorOverLimit,
                reporter,
                options,
                CtsEnforcement::kNever) {
    GrContextOptions opts = options;
    opts.fSuppressPrints = true;
    skiatest::RunWithGaneshTestContexts(
            [](skiatest::Reporter* r, const sk_gpu_test::ContextInfo& ctxInfo) {
                run_gp_varying_test(r, ctxInfo, /*delta=*/1, /*expectSuccess=*/false);
            },
            &skgpu::IsRenderingContext,
            reporter,
            opts);
}

DEF_GANESH_TEST(GaneshVaryingLimit_BlendGradientTreeOverLimit,
                reporter,
                options,
                CtsEnforcement::kNever) {
    GrContextOptions opts = options;
    opts.fSuppressPrints = true;
    skiatest::RunWithGaneshTestContexts(
            [](skiatest::Reporter* r, const sk_gpu_test::ContextInfo& ctxInfo) {
                GrDirectContext* dContext = ctxInfo.directContext();
                SkImageInfo info = SkImageInfo::Make(16,
                                                     16,
                                                     kRGBA_8888_SkColorType,
                                                     kPremul_SkAlphaType,
                                                     SkColorSpace::MakeSRGB());
                sk_sp<SkSurface> surface =
                        SkSurfaces::RenderTarget(dContext, skgpu::Budgeted::kYes, info);
                REPORTER_ASSERT(r, surface);
                if (!surface) {
                    return;
                }

                // Control: small tree stays within varying limits.
                SkPaint smallPaint;
                smallPaint.setShader(make_perspective_gradient_tree(2));
                surface->getCanvas()->drawRect(SkRect::MakeWH(16, 16), smallPaint);
                REPORTER_ASSERT(r, skgpu::ganesh::Flush(surface.get()).fSuccess);

                // 96 perspective-matrix gradients exceed kMaxSaneVaryings (64) on every backend
                // and must be rejected cleanly before reaching the driver.
                dContext->priv().resetGpuStats();
                SkPaint largePaint;
                largePaint.setShader(make_perspective_gradient_tree(96));
                surface->getCanvas()->drawRect(SkRect::MakeWH(16, 16), largePaint);
                REPORTER_ASSERT(r, !skgpu::ganesh::Flush(surface.get()).fSuccess);
#if GR_GPU_STATS
                const GrGpu::Stats* stats = dContext->priv().getGpu()->stats();
                REPORTER_ASSERT(r, stats->numDraws() == 0);
                REPORTER_ASSERT(r, stats->numFailedDraws() == 1);
#endif
            },
            &skgpu::IsRenderingContext,
            reporter,
            opts);
}
