/*
 * Copyright 2011 Google Inc.
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */
#include "src/gpu/ganesh/ops/DefaultPathRenderer.h"

#include "include/core/SkMatrix.h"
#include "include/core/SkPath.h"
#include "include/core/SkPathTypes.h"
#include "include/core/SkPoint.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkScalar.h"
#include "include/core/SkString.h"
#include "include/gpu/ganesh/GrRecordingContext.h"
#include "include/private/SkAssert.h"
#include "include/private/SkDebug.h"
#include "include/private/SkLog.h"
#include "include/private/SkOnlyStackAllocatable.h"
#include "include/private/SkTArray.h"
#include "include/private/SkTDArray.h"
#include "include/private/SkTo.h"
#include "include/private/gpu/ganesh/GrTypesPriv.h"
#include "src/core/SkArenaAlloc.h"
#include "src/core/SkColorData.h"
#include "src/core/SkGeometry.h"
#include "src/core/SkMatrixPriv.h"
#include "src/gpu/ganesh/GrAppliedClip.h"
#include "src/gpu/ganesh/GrAuditTrail.h"
#include "src/gpu/ganesh/GrBuffer.h"
#include "src/gpu/ganesh/GrCaps.h"
#include "src/gpu/ganesh/GrClip.h"
#include "src/gpu/ganesh/GrDefaultGeoProcFactory.h"
#include "src/gpu/ganesh/GrGeometryProcessor.h"
#include "src/gpu/ganesh/GrMeshDrawTarget.h"
#include "src/gpu/ganesh/GrOpFlushState.h"
#include "src/gpu/ganesh/GrPaint.h"
#include "src/gpu/ganesh/GrPipeline.h"
#include "src/gpu/ganesh/GrProcessorAnalysis.h"
#include "src/gpu/ganesh/GrProcessorSet.h"
#include "src/gpu/ganesh/GrProgramInfo.h"
#include "src/gpu/ganesh/GrRecordingContextPriv.h"
#include "src/gpu/ganesh/GrRenderTargetProxy.h"
#include "src/gpu/ganesh/GrSimpleMesh.h"
#include "src/gpu/ganesh/GrStyle.h"
#include "src/gpu/ganesh/GrTestUtils.h"
#include "src/gpu/ganesh/GrUserStencilSettings.h"
#include "src/gpu/ganesh/GrUtil.h"
#include "src/gpu/ganesh/SurfaceDrawContext.h"
#include "src/gpu/ganesh/effects/GrDisableColorXP.h"
#include "src/gpu/ganesh/geometry/GrPathUtils.h"
#include "src/gpu/ganesh/geometry/GrRect.h"
#include "src/gpu/ganesh/geometry/GrStyledShape.h"
#include "src/gpu/ganesh/ops/GrMeshDrawOp.h"
#include "src/gpu/ganesh/ops/GrOp.h"
#include "src/gpu/ganesh/ops/GrPathStencilSettings.h"
#include "src/gpu/ganesh/ops/GrSimpleMeshDrawOpHelper.h"
#include "src/gpu/ganesh/ops/GrSimpleMeshDrawOpHelperWithStencil.h"
#include "src/partition_alloc/raw_ptr.h"
#include "src/partition_alloc/raw_ptr_exclusion.h"

#if defined(GPU_TEST_UTILS)
#include "src/core/SkRandom.h"
#include "src/gpu/ganesh/GrDrawOpTest.h"
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>

class GrDstProxyView;
class GrSurfaceProxyView;
enum class GrXferBarrierFlags;

using namespace skia_private;

////////////////////////////////////////////////////////////////////////////////
// Helpers for drawPath

namespace {

#define STENCIL_OFF     0   // Always disable stencil (even when needed)

inline bool single_pass_shape(const GrStyledShape& shape) {
#if STENCIL_OFF
    return true;
#else
    // Inverse fill is always two pass.
    if (shape.inverseFilled()) {
        return false;
    }
    // This path renderer only accepts simple fill paths or stroke paths that are either hairline
    // or have a stroke width small enough to treat as hairline. Hairline paths are always single
    // pass. Filled paths are single pass if they're convex.
    if (shape.style().isSimpleFill()) {
        return shape.knownToBeConvex();
    }
    return true;
#endif
}

class PathGeoBuilder {
public:
    SK_ONLY_STACK_ALLOCATABLE;

    PathGeoBuilder(GrPrimitiveType primitiveType,
                   GrMeshDrawTarget* target,
                   SkTDArray<GrSimpleMesh*>* meshes)
            : fPrimitiveType(primitiveType)
            , fTarget(target)
            , fVertexStride(sizeof(SkPoint))
            , fFirstIndex(0)
            , fIndicesInChunk(0)
            , fIndices(nullptr)
            , fMeshes(meshes) {
        this->allocNewBuffers();
    }

    ~PathGeoBuilder() {
        this->createMeshAndPutBackReserve();
    }

    /**
     *  Path verbs
     */
    void moveTo(const SkPoint& p) {
        if (!this->ensureSpace(1)) {
            return;
        }

        if (!this->isHairline()) {
            fSubpathIndexStart = this->currentIndex();
            fSubpathStartPoint = p;
        }
        *(fCurVert++) = p;
    }

    void addLine(const SkPoint pts[]) {
        if (!this->ensureSpace(1, this->indexScale(), &pts[0])) {
            return;
        }

        if (this->isIndexed()) {
            uint16_t prevIdx = this->currentIndex() - 1;
            this->appendCountourEdgeIndices(prevIdx);
        }
        *(fCurVert++) = pts[1];
    }

    void addQuad(const SkPoint pts[], SkScalar srcSpaceTolSqd, SkScalar srcSpaceTol) {
        if (!this->ensureSpace(GrPathUtils::kMaxPointsPerCurve,
                             GrPathUtils::kMaxPointsPerCurve * this->indexScale(),
                             &pts[0])) {
            return;
        }

        // First pt of quad is the pt we ended on in previous step
        uint16_t firstQPtIdx = this->currentIndex() - 1;
        uint16_t numPts = (uint16_t)GrPathUtils::generateQuadraticPoints(
                pts[0], pts[1], pts[2], srcSpaceTolSqd, &fCurVert,
                GrPathUtils::quadraticPointCount(pts, srcSpaceTol));
        if (this->isIndexed()) {
            for (uint16_t i = 0; i < numPts; ++i) {
                this->appendCountourEdgeIndices(firstQPtIdx + i);
            }
        }
    }

    void addConic(SkScalar weight, const SkPoint pts[], SkScalar srcSpaceTolSqd,
                  SkScalar srcSpaceTol) {
        SkAutoConicToQuads converter;
        const SkPoint* quadPts = converter.computeQuads(pts, weight, srcSpaceTol);
        for (int i = 0; i < converter.countQuads(); ++i) {
            this->addQuad(quadPts + i * 2, srcSpaceTolSqd, srcSpaceTol);
        }
    }

    void addCubic(const SkPoint pts[], SkScalar srcSpaceTolSqd, SkScalar srcSpaceTol) {
        if (!this->ensureSpace(GrPathUtils::kMaxPointsPerCurve,
                             GrPathUtils::kMaxPointsPerCurve * this->indexScale(),
                             &pts[0])) {
            return;
        }

        // First pt of cubic is the pt we ended on in previous step
        uint16_t firstCPtIdx = this->currentIndex() - 1;
        uint16_t numPts = (uint16_t) GrPathUtils::generateCubicPoints(
                pts[0], pts[1], pts[2], pts[3], srcSpaceTolSqd, &fCurVert,
                GrPathUtils::cubicPointCount(pts, srcSpaceTol));
        if (this->isIndexed()) {
            for (uint16_t i = 0; i < numPts; ++i) {
                this->appendCountourEdgeIndices(firstCPtIdx + i);
            }
        }
    }

    void addPath(const SkPath& path, SkScalar srcSpaceTol) {
        SkScalar srcSpaceTolSqd = srcSpaceTol * srcSpaceTol;

        SkPath::Iter iter(path, false);
        while (auto rec = iter.next()) {
            const SkPoint* pts = rec->fPoints.data();
            switch (rec->fVerb) {
                case SkPathVerb::kMove:
                    this->moveTo(pts[0]);
                    break;
                case SkPathVerb::kLine:
                    this->addLine(pts);
                    break;
                case SkPathVerb::kConic:
                    this->addConic(rec->conicWeight(), pts, srcSpaceTolSqd, srcSpaceTol);
                    break;
                case SkPathVerb::kQuad:
                    this->addQuad(pts, srcSpaceTolSqd, srcSpaceTol);
                    break;
                case SkPathVerb::kCubic:
                    this->addCubic(pts, srcSpaceTolSqd, srcSpaceTol);
                    break;
                case SkPathVerb::kClose:
                    break;
            }
        }
    }

    static bool PathHasMultipleSubpaths(const SkPath& path) {
        bool first = true;

        SkPath::Iter iter(path, false);
        while (auto rec = iter.next()) {
            if (SkPathVerb::kMove == rec->fVerb && !first) {
                return true;
            }
            first = false;
        }
        return false;
    }

    bool isValid() const { return fValid; }

private:
    /**
     *  Derived properties
     *  TODO: Cache some of these for better performance, rather than re-computing?
     */
    bool isIndexed() const {
        return GrPrimitiveType::kLines == fPrimitiveType ||
               GrPrimitiveType::kTriangles == fPrimitiveType;
    }
    bool isHairline() const {
        return GrPrimitiveType::kLines == fPrimitiveType ||
               GrPrimitiveType::kLineStrip == fPrimitiveType;
    }
    int indexScale() const {
        switch (fPrimitiveType) {
            case GrPrimitiveType::kLines:
                return 2;
            case GrPrimitiveType::kTriangles:
                return 3;
            default:
                return 0;
        }
    }

    uint16_t currentIndex() const { return fCurVert - fVertices; }

    // Allocate vertex and (possibly) index buffers
    void allocNewBuffers() {
        SkASSERT(fValid);

        // Ensure that we always get enough verts for a worst-case quad/cubic, plus leftover points
        // from previous mesh piece (up to two verts to continue fanning). If we can't get that
        // many, ask for a much larger number. This needs to be fairly big to handle  quads/cubics,
        // which have a worst-case of 1k points.
        static const int kMinVerticesPerChunk = GrPathUtils::kMaxPointsPerCurve + 2;
        static const int kFallbackVerticesPerChunk = 16384;

        fVertices = static_cast<SkPoint*>(fTarget->makeVertexSpaceAtLeast(fVertexStride,
                                                                          kMinVerticesPerChunk,
                                                                          kFallbackVerticesPerChunk,
                                                                          &fVertexBuffer,
                                                                          &fFirstVertex,
                                                                          &fVerticesInChunk));
        if (!fVertices) {
            SKIA_LOG_E("Failed to allocate vertex buffer for DefaultPathRenderer");
            fCurVert = nullptr;
            fCurIdx = fIndices = nullptr;
            fSubpathIndexStart = 0;
            fValid = false;
            return;
        }

        if (this->isIndexed()) {
            // Similar to above: Ensure we get enough indices for one worst-case quad/cubic.
            // No extra indices are needed for stitching, though. If we can't get that many, ask
            // for enough to match our large vertex request.
            const int kMinIndicesPerChunk = GrPathUtils::kMaxPointsPerCurve * this->indexScale();
            const int kFallbackIndicesPerChunk = kFallbackVerticesPerChunk * this->indexScale();

            fIndices = fTarget->makeIndexSpaceAtLeast(kMinIndicesPerChunk, kFallbackIndicesPerChunk,
                                                      &fIndexBuffer, &fFirstIndex,
                                                      &fIndicesInChunk);
            if (!fIndices) {
                SKIA_LOG_E("Failed to allocate index buffer for DefaultPathRenderer");
                fVertices = nullptr;
                fValid = false;
            }
        }

        fCurVert = fVertices;
        fCurIdx = fIndices;
        fSubpathIndexStart = 0;
    }

    void appendCountourEdgeIndices(uint16_t edgeV0Idx) {
        SkASSERT(fCurIdx);

        // When drawing lines we're appending line segments along the countour. When applying the
        // other fill rules we're drawing triangle fans around the start of the current (sub)path.
        if (!this->isHairline()) {
            *(fCurIdx++) = fSubpathIndexStart;
        }
        *(fCurIdx++) = edgeV0Idx;
        *(fCurIdx++) = edgeV0Idx + 1;
    }

    // Emits a single draw with all accumulated vertex/index data
    void createMeshAndPutBackReserve() {
        if (!fValid) {
            return;
        }

        int vertexCount = fCurVert - fVertices;
        int indexCount = fCurIdx - fIndices;
        SkASSERT(vertexCount <= fVerticesInChunk);
        SkASSERT(indexCount <= fIndicesInChunk);

        GrSimpleMesh* mesh = nullptr;
        if (this->isIndexed() ? SkToBool(indexCount) : SkToBool(vertexCount)) {
            mesh = fTarget->allocMesh();
            if (!this->isIndexed()) {
                mesh->set(std::move(fVertexBuffer), vertexCount, fFirstVertex);
            } else {
                mesh->setIndexed(std::move(fIndexBuffer), indexCount, fFirstIndex, 0,
                                 vertexCount - 1, GrPrimitiveRestart::kNo, std::move(fVertexBuffer),
                                 fFirstVertex);
            }
        }

        fTarget->putBackIndices((size_t)(fIndicesInChunk - indexCount));
        fTarget->putBackVertices((size_t)(fVerticesInChunk - vertexCount), fVertexStride);

        if (mesh) {
            fMeshes->push_back(mesh);
        }
    }

    bool ensureSpace(int vertsNeeded, int indicesNeeded = 0, const SkPoint* lastPoint = nullptr) {
        if (!fValid) {
            return false;
        }

        if (fCurVert + vertsNeeded > fVertices + fVerticesInChunk ||
            fCurIdx + indicesNeeded > fIndices + fIndicesInChunk) {
            // We are about to run out of space (possibly)

#ifdef SK_DEBUG
            // To maintain continuity, we need to remember one or two points from the current mesh.
            // Lines only need the last point, fills need the first point from the current contour.
            // We always grab both here, and append the ones we need at the end of this process.
            SkASSERT(fSubpathIndexStart < fVerticesInChunk);
            // This assert is reading from the gpu buffer fVertices and will be slow, but for debug
            // that is okay.
            if (!this->isHairline()) {
                SkASSERT(fSubpathStartPoint == fVertices[fSubpathIndexStart]);
            }
            if (lastPoint) {
                SkASSERT(*(fCurVert - 1) == *lastPoint);
            }
#endif

            // Draw the mesh we've accumulated, and put back any unused space
            this->createMeshAndPutBackReserve();

            // Get new buffers
            this->allocNewBuffers();
            if (!fValid) {
                return false;
            }

            // On moves we don't need to copy over any points to the new buffer and we pass in a
            // null lastPoint.
            if (lastPoint) {
                // Append copies of the points we saved so the two meshes will weld properly
                if (!this->isHairline()) {
                    *(fCurVert++) = fSubpathStartPoint;
                }
                *(fCurVert++) = *lastPoint;
            }
        }

        return true;
    }

    GrPrimitiveType fPrimitiveType;
    GrMeshDrawTarget* fTarget;
    size_t fVertexStride;

    sk_sp<const GrBuffer> fVertexBuffer;
    int fFirstVertex;
    int fVerticesInChunk;
    SkPoint* fVertices;
    SkPoint* fCurVert;

    sk_sp<const GrBuffer> fIndexBuffer;
    int fFirstIndex;
    int fIndicesInChunk;
    uint16_t* fIndices;
    uint16_t* fCurIdx;
    uint16_t fSubpathIndexStart;
    SkPoint fSubpathStartPoint;

    bool fValid = true;
    SkTDArray<GrSimpleMesh*>* fMeshes;
};

class DefaultPathOp final : public GrMeshDrawOp {
private:
    using Helper = GrSimpleMeshDrawOpHelperWithStencil;

public:
    DEFINE_OP_CLASS_ID

    // When stencilPassSettings is non-null, this op runs stencil-then-cover in a single op:
    // stencilPassSettings stencils the path triangle fans (color disabled, hard clip only) and
    // stencilSettings covers the path bounds (or backing store for inverse fills) with the real
    // paint and full clip so dst-read OpsTask splits cannot separate the two passes.
    static GrOp::Owner Make(GrRecordingContext* context,
                            GrPaint&& paint,
                            const SkPath& path,
                            SkScalar tolerance,
                            uint8_t coverage,
                            const SkMatrix& viewMatrix,
                            bool isHairline,
                            GrAAType aaType,
                            const SkRect& devBounds,
                            const GrUserStencilSettings* stencilSettings,
                            const GrUserStencilSettings* stencilPassSettings = nullptr,
                            const SkMatrix& coverLocalMatrix = SkMatrix::I()) {
        return Helper::FactoryHelper<DefaultPathOp>(context, std::move(paint), path, tolerance,
                                                    coverage, viewMatrix, isHairline, aaType,
                                                    devBounds, stencilSettings, stencilPassSettings,
                                                    coverLocalMatrix);
    }

    const char* name() const override { return "DefaultPathOp"; }

    void visitProxies(const GrVisitProxyFunc& func) const override {
        if (fProgramInfo) {
            fProgramInfo->visitFPProxies(func);
        } else {
            fHelper.visitProxies(func);
        }
    }

    DefaultPathOp(GrProcessorSet* processorSet, const SkPMColor4f& color, const SkPath& path,
                  SkScalar tolerance, uint8_t coverage, const SkMatrix& viewMatrix, bool isHairline,
                  GrAAType aaType, const SkRect& devBounds,
                  const GrUserStencilSettings* stencilSettings,
                  const GrUserStencilSettings* stencilPassSettings,
                  const SkMatrix& coverLocalMatrix)
            : INHERITED(ClassID())
            , fHelper(processorSet, aaType, stencilSettings)
            , fStencilPassSettings(stencilPassSettings)
            , fViewMatrix(viewMatrix)
            , fCoverLocalMatrix(coverLocalMatrix)
            , fCoverRect(path.isInverseFillType() ? devBounds : SkRect::MakeEmpty())
            , fColor(color)
            , fCoverage(coverage)
            , fIsHairline(isHairline) {
        SkASSERT(!stencilPassSettings ||
                 (!isHairline && coverage == 0xff && !stencilPassSettings->isUnused() &&
                  stencilSettings && !stencilSettings->isUnused()));
        fPaths.emplace_back(PathData{path, tolerance});

        HasAABloat aaBloat = (aaType == GrAAType::kNone) ? HasAABloat ::kNo : HasAABloat::kYes;
        this->setBounds(devBounds, aaBloat,
                        isHairline ? IsHairline::kYes : IsHairline::kNo);
    }

    FixedFunctionFlags fixedFunctionFlags() const override { return fHelper.fixedFunctionFlags(); }

    GrProcessorSet::Analysis finalize(const GrCaps& caps, const GrAppliedClip* clip,
                                      GrClampType clampType) override {
        GrProcessorAnalysisCoverage gpCoverage =
                this->coverage() == 0xFF ? GrProcessorAnalysisCoverage::kNone
                                         : GrProcessorAnalysisCoverage::kSingleChannel;
        // This Op uses uniform (not vertex) color, so doesn't need to track wide color.
        return fHelper.finalizeProcessors(caps, clip, clampType, gpCoverage, &fColor, nullptr);
    }

private:
    bool isTwoPass() const { return fStencilPassSettings != nullptr; }
    bool isInverseFill() const { return fPaths[0].fPath.isInverseFillType(); }

    GrPrimitiveType primType() const {
        if (this->isHairline()) {
            int instanceCount = fPaths.size();

            // We avoid indices when we have a single hairline contour.
            bool isIndexed = instanceCount > 1 ||
                                PathGeoBuilder::PathHasMultipleSubpaths(fPaths[0].fPath);

            return isIndexed ? GrPrimitiveType::kLines : GrPrimitiveType::kLineStrip;
        }

        return GrPrimitiveType::kTriangles;
    }

    GrProgramInfo* programInfo() override { return fProgramInfo; }

    void onPrePrepareDraws(GrRecordingContext* context,
                           const GrSurfaceProxyView& writeView,
                           GrAppliedClip* clip,
                           const GrDstProxyView& dstProxyView,
                           GrXferBarrierFlags renderPassXferBarriers,
                           GrLoadOp colorLoadOp) override {
        GrMeshDrawOp::onPrePrepareDraws(context, writeView, clip, dstProxyView,
                                        renderPassXferBarriers, colorLoadOp);
        if (fStencilProgramInfo) {
            context->priv().recordProgramInfo(fStencilProgramInfo);
        }
    }

    void onCreateProgramInfo(const GrCaps* caps,
                             SkArenaAlloc* arena,
                             const GrSurfaceProxyView& writeView,
                             bool usesMSAASurface,
                             GrAppliedClip&& appliedClip,
                             const GrDstProxyView& dstProxyView,
                             GrXferBarrierFlags renderPassXferBarriers,
                             GrLoadOp colorLoadOp) override {
        using namespace GrDefaultGeoProcFactory;
        if (this->isTwoPass()) {
            GrGeometryProcessor* stencilGP = GrDefaultGeoProcFactory::Make(
                    arena, Color(SK_PMColor4fTRANSPARENT), Coverage(Coverage::kSolid_Type),
                    LocalCoords(LocalCoords::kUnused_Type), this->viewMatrix());
            SkASSERT(stencilGP->vertexStride() == sizeof(SkPoint));

            GrPipeline::InitArgs stencilPipelineArgs;
            stencilPipelineArgs.fInputFlags = fHelper.pipelineFlags();
            stencilPipelineArgs.fCaps = caps;
            const GrPipeline* stencilPipeline = arena->make<GrPipeline>(
                    stencilPipelineArgs, GrDisableColorXPFactory::MakeXferProcessor(),
                    appliedClip.hardClip());
            fStencilProgramInfo = GrSimpleMeshDrawOpHelper::CreateProgramInfo(
                    caps, arena, stencilPipeline, writeView, usesMSAASurface, stencilGP,
                    GrPrimitiveType::kTriangles, renderPassXferBarriers, colorLoadOp,
                    fStencilPassSettings);
        }

        const bool coverInDevSpace = this->isTwoPass() && this->isInverseFill();
        LocalCoords localCoords = LocalCoords::kUnused_Type;
        if (fHelper.usesLocalCoords()) {
            localCoords = coverInDevSpace
                                  ? LocalCoords(LocalCoords::kUsePosition_Type, &fCoverLocalMatrix)
                                  : LocalCoords(LocalCoords::kUsePosition_Type);
        }
        const SkMatrix& gpViewMatrix = coverInDevSpace ? SkMatrix::I() : this->viewMatrix();
        GrGeometryProcessor* gp = GrDefaultGeoProcFactory::Make(
                arena, Color(this->color()), Coverage(this->coverage()), localCoords, gpViewMatrix);
        SkASSERT(gp->vertexStride() == sizeof(SkPoint));

        const GrPrimitiveType primType =
                this->isTwoPass() ? GrPrimitiveType::kTriangles : this->primType();
        fProgramInfo = fHelper.createProgramInfoWithStencil(
                caps, arena, writeView, usesMSAASurface, std::move(appliedClip), dstProxyView,
                gp, primType, renderPassXferBarriers, colorLoadOp);
    }

    bool onPrepareDraws(GrMeshDrawTarget* target) override {
        // Scope PathGeoBuilder so its destructor emits the final mesh and puts back unused buffer
        // space before we inspect fMeshes or allocate the cover quad vertices.
        {
            PathGeoBuilder pathGeoBuilder(this->primType(), target, &fMeshes);
            for (int i = 0; i < fPaths.size(); i++) {
                const PathData& args = fPaths[i];
                pathGeoBuilder.addPath(args.fPath, args.fTolerance);
            }
            if (!pathGeoBuilder.isValid()) {
                return false;
            }
        }

        if (this->isTwoPass() && (this->isInverseFill() || !fMeshes.empty())) {
            SkASSERT(!this->isInverseFill() || fPaths.size() == 1);
            QuadHelper helper(target, sizeof(SkPoint), fPaths.size());
            SkPoint* verts = static_cast<SkPoint*>(helper.vertices());
            if (!verts) {
                SKIA_LOG_E("Failed to allocate cover vertex buffer for DefaultPathRenderer");
                return false;
            }
            for (int i = 0; i < fPaths.size(); ++i) {
                const SkRect& rect =
                        this->isInverseFill() ? fCoverRect : fPaths[i].fPath.getBounds();
                verts[0] = {rect.fLeft, rect.fTop};
                verts[1] = {rect.fLeft, rect.fBottom};
                verts[2] = {rect.fRight, rect.fTop};
                verts[3] = {rect.fRight, rect.fBottom};
                verts += 4;
            }
            fCoverMesh = helper.mesh();
        }
        return true;
    }

    bool onExecute(GrOpFlushState* flushState, const SkRect& chainBounds) override {
        if (this->isTwoPass() ? !fCoverMesh : fMeshes.empty()) {
            return true;
        }
        if (!fProgramInfo) {
            this->createProgramInfo(flushState);
            if (!fProgramInfo) {
                return false;
            }
        }

        if (this->isTwoPass()) {
            if (!fMeshes.empty()) {
                SkASSERT(fStencilProgramInfo);
                flushState->bindPipelineAndScissorClip(*fStencilProgramInfo, chainBounds);
                for (int i = 0; i < fMeshes.size(); ++i) {
                    if (!flushState->drawMesh(*fMeshes[i])) {
                        return false;
                    }
                }
            }
            flushState->bindPipelineAndScissorClip(*fProgramInfo, chainBounds);
            flushState->bindTextures(fProgramInfo->geomProc(), nullptr, fProgramInfo->pipeline());
            return flushState->drawMesh(*fCoverMesh);
        }

        flushState->bindPipelineAndScissorClip(*fProgramInfo, chainBounds);
        flushState->bindTextures(fProgramInfo->geomProc(), nullptr, fProgramInfo->pipeline());
        for (int i = 0; i < fMeshes.size(); ++i) {
            if (!flushState->drawMesh(*fMeshes[i])) {
                return false;
            }
        }
        return true;
    }

    CombineResult onCombineIfPossible(GrOp* t, SkArenaAlloc*, const GrCaps& caps) override {
        DefaultPathOp* that = t->cast<DefaultPathOp>();
        if (this->isTwoPass() != that->isTwoPass()) {
            return CombineResult::kCannotCombine;
        }
        if (this->isTwoPass()) {
            if (this->isInverseFill() || that->isInverseFill()) {
                return CombineResult::kCannotCombine;
            }
            if (fStencilPassSettings != that->fStencilPassSettings) {
                return CombineResult::kCannotCombine;
            }
            // Round out to pixel boundaries so paths separated by a subpixel gap cannot
            // conflate stencil bits within a shared pixel.
            if (!this->bounds().isFinite() || !that->bounds().isFinite()) {
                return CombineResult::kCannotCombine;
            }
            SkRect thisBounds, thatBounds;
            this->bounds().roundOut(&thisBounds);
            that->bounds().roundOut(&thatBounds);
            if (GrRectsTouchOrOverlap(thisBounds, thatBounds)) {
                return CombineResult::kCannotCombine;
            }
            if (CombinedQuadCountWillOverflow(fHelper.aaType(),
                                              /*willBeUpgradedToAA=*/false,
                                              fPaths.size() + that->fPaths.size())) {
                return CombineResult::kCannotCombine;
            }
        }
        if (!fHelper.isCompatible(that->fHelper, caps, this->bounds(), that->bounds())) {
            return CombineResult::kCannotCombine;
        }

        if (this->color() != that->color()) {
            return CombineResult::kCannotCombine;
        }

        if (this->coverage() != that->coverage()) {
            return CombineResult::kCannotCombine;
        }

        if (!SkMatrixPriv::CheapEqual(this->viewMatrix(), that->viewMatrix())) {
            return CombineResult::kCannotCombine;
        }

        if (this->isHairline() != that->isHairline()) {
            return CombineResult::kCannotCombine;
        }

        fPaths.push_back_n(that->fPaths.size(), that->fPaths.begin());
        return CombineResult::kMerged;
    }

#if defined(GPU_TEST_UTILS)
    SkString onDumpInfo() const override {
        SkString string = SkStringPrintf("Color: 0x%08x Count: %d\n",
                                         fColor.toBytes_RGBA(), fPaths.size());
        for (const auto& path : fPaths) {
            string.appendf("Tolerance: %.2f\n", path.fTolerance);
        }
        string += fHelper.dumpInfo();
        return string;
    }
#endif

    const SkPMColor4f& color() const { return fColor; }
    uint8_t coverage() const { return fCoverage; }
    const SkMatrix& viewMatrix() const { return fViewMatrix; }
    bool isHairline() const { return fIsHairline; }

    struct PathData {
        SkPath fPath;
        SkScalar fTolerance;
    };

    STArray<1, PathData, true> fPaths;
    SkTDArray<GrSimpleMesh*> fMeshes;
    Helper fHelper;
    // RAW_PTR_EXCLUSION: Points to static stencil settings; read on hot paths.
    RAW_PTR_EXCLUSION const GrUserStencilSettings* const fStencilPassSettings;
    raw_ptr<GrSimpleMesh, DanglingUntriaged> fCoverMesh;
    raw_ptr<GrProgramInfo, DanglingUntriaged> fProgramInfo;
    raw_ptr<const GrProgramInfo, DanglingUntriaged> fStencilProgramInfo;

    SkMatrix fViewMatrix;
    // Used only for inverse fills: fCoverRect holds device-space bounds (devBounds) and
    // fCoverLocalMatrix maps those device-space cover vertices back to local coordinates.
    // Non-inverse two-pass fills use each path's own local bounds from fPaths instead.
    const SkMatrix fCoverLocalMatrix;
    const SkRect fCoverRect;
    SkPMColor4f fColor;

    uint8_t fCoverage;
    bool fIsHairline;

    using INHERITED = GrMeshDrawOp;
};

struct StencilCoverPasses {
    const GrUserStencilSettings* fStencil;
    const GrUserStencilSettings* fCover;
};

StencilCoverPasses get_stencil_cover_passes(SkPathFillType fillType) {
    switch (fillType) {
        case SkPathFillType::kInverseEvenOdd:
            return {.fStencil = &gEOStencilPass, .fCover = &gInvEOColorPass};
        case SkPathFillType::kEvenOdd:
            return {.fStencil = &gEOStencilPass, .fCover = &gEOColorPass};
        case SkPathFillType::kInverseWinding:
            return {.fStencil = &gWindStencilPass, .fCover = &gInvWindColorPass};
        case SkPathFillType::kWinding:
            return {.fStencil = &gWindStencilPass, .fCover = &gWindColorPass};
    }
    SkUNREACHABLE;
}

}  // anonymous namespace

///////////////////////////////////////////////////////////////////////////////////////////////////

#if defined(GPU_TEST_UTILS)

GR_DRAW_OP_TEST_DEFINE(DefaultPathOp) {
    SkMatrix viewMatrix = GrTest::TestMatrix(random);

    const SkPath& path = GrTest::TestPath(random);

    // Compute srcSpaceTol
    SkRect bounds = path.getBounds();
    SkScalar tol = GrPathUtils::kDefaultTolerance;
    SkScalar srcSpaceTol = GrPathUtils::scaleToleranceToSrc(tol, viewMatrix, bounds);

    GrAAType aaType = GrAAType::kNone;
    if (numSamples > 1 && random->nextBool()) {
        aaType = GrAAType::kMSAA;
    }

    if (sdc->asRenderTargetProxy()->canUseStencil(*context->priv().caps()) && random->nextBool()) {
        static constexpr std::array<SkPathFillType, 4> kFillTypes = {
                SkPathFillType::kWinding,
                SkPathFillType::kEvenOdd,
                SkPathFillType::kInverseWinding,
                SkPathFillType::kInverseEvenOdd,
        };
        const SkPath fillPath =
                path.makeFillType(kFillTypes[random->nextULessThan(SkToU32(kFillTypes.size()))]);
        SkMatrix coverLocalMatrix = SkMatrix::I();
        bool validMatrix = true;
        if (fillPath.isInverseFillType()) {
            if (const std::optional<SkMatrix> inv = viewMatrix.invert()) {
                coverLocalMatrix = *inv;
            } else {
                validMatrix = false;
            }
        }
        if (validMatrix) {
            const StencilCoverPasses passes = get_stencil_cover_passes(fillPath.getFillType());
            const SkRect devBounds =
                    fillPath.isInverseFillType()
                            ? SkRect::Make(sdc->asRenderTargetProxy()->backingStoreDimensions())
                            : viewMatrix.mapRect(bounds);
            return DefaultPathOp::Make(context, std::move(paint), fillPath, srcSpaceTol, 0xff,
                                       viewMatrix, /*isHairline=*/false, aaType, devBounds,
                                       passes.fCover, passes.fStencil, coverLocalMatrix);
        }
    }

    viewMatrix.mapRect(&bounds);
    uint8_t coverage = GrTest::RandomCoverage(random);
    return DefaultPathOp::Make(context, std::move(paint), path, srcSpaceTol, coverage, viewMatrix,
                               /*isHairline=*/true, aaType, bounds,
                               GrGetRandomStencil(random, context));
}

#endif

///////////////////////////////////////////////////////////////////////////////////////////////////

namespace skgpu::ganesh {

bool DefaultPathRenderer::internalDrawPath(skgpu::ganesh::SurfaceDrawContext* sdc,
                                           GrPaint&& paint,
                                           GrAAType aaType,
                                           const GrUserStencilSettings& userStencilSettings,
                                           const GrClip* clip,
                                           const SkMatrix& viewMatrix,
                                           const GrStyledShape& shape,
                                           bool stencilOnly) {
    auto context = sdc->recordingContext();

    SkASSERT(GrAAType::kCoverage != aaType);
    SkPath path = shape.asPath();

    SkScalar hairlineCoverage;
    uint8_t newCoverage = 0xff;
    bool isHairline = false;
    if (GrIsStrokeHairlineOrEquivalent(shape.style(), viewMatrix, &hairlineCoverage)) {
        newCoverage = SkScalarRoundToInt(hairlineCoverage * 0xff);
        isHairline = true;
    } else {
        SkASSERT(shape.style().isSimpleFill());
    }

    SkScalar tol = GrPathUtils::kDefaultTolerance;
    SkScalar srcSpaceTol = GrPathUtils::scaleToleranceToSrc(tol, viewMatrix, path.getBounds());

    SkRect devBounds;
    GetPathDevBounds(path, sdc->asRenderTargetProxy()->backingStoreDimensions(),
                     viewMatrix, &devBounds);

    if (isHairline || single_pass_shape(shape)) {
        const GrUserStencilSettings* pass = stencilOnly ? &gDirectToStencil : &userStencilSettings;
        GrOp::Owner op;
        if (stencilOnly) {
            GrPaint stencilPaint;
            stencilPaint.setXPFactory(GrDisableColorXPFactory::Get());
            op = DefaultPathOp::Make(context, std::move(stencilPaint), path, srcSpaceTol,
                                     newCoverage, viewMatrix, isHairline, aaType, devBounds, pass);
        } else {
            assert_alive(paint);
            op = DefaultPathOp::Make(context, std::move(paint), path, srcSpaceTol, newCoverage,
                                     viewMatrix, isHairline, aaType, devBounds, pass);
        }
        sdc->addDrawOp(clip, std::move(op));
        return true;
    }

    const StencilCoverPasses passes = get_stencil_cover_passes(path.getFillType());

    if (stencilOnly) {
        GrPaint stencilPaint;
        stencilPaint.setXPFactory(GrDisableColorXPFactory::Get());
        auto op = DefaultPathOp::Make(context, std::move(stencilPaint), path, srcSpaceTol,
                                      newCoverage, viewMatrix, /*isHairline=*/false, aaType,
                                      devBounds, passes.fStencil);
        sdc->addDrawOp(clip, std::move(op));
        return true;
    }

    SkASSERT(userStencilSettings.isUnused());
    SkMatrix coverLocalMatrix = SkMatrix::I();
    if (path.isInverseFillType()) {
        const std::optional<SkMatrix> inv = viewMatrix.invert();
        if (!inv) {
            return false;
        }
        coverLocalMatrix = *inv;
    }
    assert_alive(paint);
    auto op = DefaultPathOp::Make(context, std::move(paint), path, srcSpaceTol, newCoverage,
                                  viewMatrix, /*isHairline=*/false, aaType, devBounds,
                                  passes.fCover, passes.fStencil, coverLocalMatrix);
    sdc->addDrawOp(clip, std::move(op));
    return true;
}

PathRenderer::StencilSupport
DefaultPathRenderer::onGetStencilSupport(const GrStyledShape& shape) const {
    if (single_pass_shape(shape)) {
        return kNoRestriction_StencilSupport;
    } else {
        return kStencilOnly_StencilSupport;
    }
}

PathRenderer::CanDrawPath DefaultPathRenderer::onCanDrawPath(const CanDrawPathArgs& args) const {
    bool isHairline = GrIsStrokeHairlineOrEquivalent(
            args.fShape->style(), *args.fViewMatrix, nullptr);
    // If we aren't a single_pass_shape or hairline, we require stencil buffers.
    if (!(single_pass_shape(*args.fShape) || isHairline) &&
        !args.fProxy->canUseStencil(*args.fCaps)) {
        return CanDrawPath::kNo;
    }
    // If antialiasing is required, we only support MSAA.
    if (GrAAType::kNone != args.fAAType && GrAAType::kMSAA != args.fAAType) {
        return CanDrawPath::kNo;
    }
    // This can draw any path with any simple fill style.
    if (!args.fShape->style().isSimpleFill() && !isHairline) {
        return CanDrawPath::kNo;
    }
    // Don't try to draw hairlines with DefaultPathRenderer if avoidLineDraws is true.
    // Alternatively, we could try to implement hairline draws without line primitives in
    // DefaultPathRenderer, but this is simpler.
    if (args.fCaps->avoidLineDraws() && isHairline) {
        return CanDrawPath::kNo;
    }

    SkPath path = args.fShape->asPath();
    int verbCount = path.countVerbs();
    // Don't use this path renderer if we exceed the max verb count.
    if (verbCount > kMaxGPUPathRendererVerbs) {
        return CanDrawPath::kNo;
    }

    // This is the fallback renderer for when a path is too complicated for the others to draw.
    return CanDrawPath::kAsBackup;
}

bool DefaultPathRenderer::onDrawPath(const DrawPathArgs& args) {
    GR_AUDIT_TRAIL_AUTO_FRAME(args.fContext->priv().auditTrail(),
                              "DefaultPathRenderer::onDrawPath");
    GrAAType aaType = (GrAAType::kNone != args.fAAType) ? GrAAType::kMSAA : GrAAType::kNone;

    return this->internalDrawPath(
            args.fSurfaceDrawContext, std::move(args.fPaint), aaType, *args.fUserStencilSettings,
            args.fClip, *args.fViewMatrix, *args.fShape, false);
}

void DefaultPathRenderer::onStencilPath(const StencilPathArgs& args) {
    GR_AUDIT_TRAIL_AUTO_FRAME(args.fContext->priv().auditTrail(),
                              "DefaultPathRenderer::onStencilPath");
    SkASSERT(!args.fShape->inverseFilled());

    GrPaint paint;
    paint.setXPFactory(GrDisableColorXPFactory::Get());

    auto aaType = (GrAA::kYes == args.fDoStencilMSAA) ? GrAAType::kMSAA : GrAAType::kNone;

    this->internalDrawPath(
            args.fSurfaceDrawContext, std::move(paint), aaType, GrUserStencilSettings::kUnused,
            args.fClip, *args.fViewMatrix, *args.fShape, true);
}

}  // namespace skgpu::ganesh
