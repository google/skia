/*
 * Copyright 2015 Google Inc.
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */
#include "src/gpu/ganesh/ops/TriangulatingPathRenderer.h"

#include "include/core/SkData.h"
#include "include/core/SkMatrix.h"
#include "include/core/SkPath.h"
#include "include/core/SkPoint.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkScalar.h"
#include "include/core/SkString.h"
#include "include/core/SkSurfaceProps.h"
#include "include/core/SkTypes.h"
#include "include/gpu/ganesh/GrRecordingContext.h"
#include "include/private/SkIDChangeListener.h"
#include "include/private/SkOnlyStackAllocatable.h"
#include "include/private/SkTo.h"
#include "include/private/gpu/ganesh/GrTypesPriv.h"
#include "src/core/SkArenaAlloc.h"
#include "src/core/SkColorData.h"
#include "src/core/SkMessageBus.h"
#include "src/core/SkSafeMath.h"
#include "src/core/SkTraceEvent.h"
#include "src/gpu/ResourceKey.h"
#include "src/gpu/ganesh/GrAppliedClip.h"
#include "src/gpu/ganesh/GrAuditTrail.h"
#include "src/gpu/ganesh/GrBuffer.h"
#include "src/gpu/ganesh/GrClip.h"
#include "src/gpu/ganesh/GrDefaultGeoProcFactory.h"
#include "src/gpu/ganesh/GrDrawOpTest.h"
#include "src/gpu/ganesh/GrEagerVertexAllocator.h"
#include "src/gpu/ganesh/GrGeometryProcessor.h"
#include "src/gpu/ganesh/GrGpuBuffer.h"
#include "src/gpu/ganesh/GrMeshDrawTarget.h"
#include "src/gpu/ganesh/GrOpFlushState.h"
#include "src/gpu/ganesh/GrPaint.h"
#include "src/gpu/ganesh/GrProcessorAnalysis.h"
#include "src/gpu/ganesh/GrProcessorSet.h"
#include "src/gpu/ganesh/GrProgramInfo.h"
#include "src/gpu/ganesh/GrRecordingContextPriv.h"
#include "src/gpu/ganesh/GrResourceProvider.h"
#include "src/gpu/ganesh/GrSimpleMesh.h"
#include "src/gpu/ganesh/GrStyle.h"
#include "src/gpu/ganesh/GrSurfaceProxy.h"
#include "src/gpu/ganesh/GrThreadSafeCache.h"
#include "src/gpu/ganesh/SurfaceDrawContext.h"
#include "src/gpu/ganesh/geometry/GrAATriangulator.h"
#include "src/gpu/ganesh/geometry/GrPathUtils.h"
#include "src/gpu/ganesh/geometry/GrStyledShape.h"
#include "src/gpu/ganesh/geometry/GrTriangulator.h"
#include "src/gpu/ganesh/ops/GrMeshDrawOp.h"
#include "src/gpu/ganesh/ops/GrOp.h"
#include "src/gpu/ganesh/ops/GrSimpleMeshDrawOpHelperWithStencil.h"
#include "src/partition_alloc/raw_ptr.h"

#if defined(GPU_TEST_UTILS)
#include "src/core/SkRandom.h"
#include "src/gpu/ganesh/GrTestUtils.h"
#endif

#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <utility>

class GrCaps;
class GrDstProxyView;
class GrSurfaceProxyView;
enum class GrXferBarrierFlags;
struct GrUserStencilSettings;

#if !defined(SK_ENABLE_OPTIMIZE_SIZE)

#ifndef GR_AA_TESSELLATOR_MAX_VERB_COUNT
#define GR_AA_TESSELLATOR_MAX_VERB_COUNT 10
#endif

/*
 * This path renderer linearizes and decomposes the path into triangles using GrTriangulator,
 * uploads the triangles to a vertex buffer, and renders them with a single draw call. It can do
 * screenspace antialiasing with a one-pixel coverage ramp.
 */
namespace {

// The TessInfo struct contains ancillary data not specifically required for the triangle
// data (which is stored in a GrThreadSafeCache::VertexData object).
// When there is an associated VertexData, its numVertices should always match the TessInfo's
// value.
struct TessInfo {
    int       fNumVertices;
    bool      fIsLinear;
    SkScalar  fTolerance;
};

sk_sp<SkData> create_data(int numVertices, bool isLinear, SkScalar tol) {
    TessInfo info { numVertices, isLinear, tol };
    return SkData::MakeWithCopy(&info, sizeof(info));
}

bool cache_match(const SkData* data, SkScalar tol) {
    SkASSERT(data);

    const TessInfo* info = static_cast<const TessInfo*>(data->data());

    return info->fIsLinear || info->fTolerance < 3.0f * tol;
}

// Should 'challenger' replace 'incumbent' in the cache if there is a collision?
bool is_newer_better(SkData* incumbent, SkData* challenger) {
    const TessInfo* i = static_cast<const TessInfo*>(incumbent->data());
    const TessInfo* c = static_cast<const TessInfo*>(challenger->data());

    if (i->fIsLinear || i->fTolerance <= c->fTolerance) {
        return false;  // prefer the incumbent
    }

    return true;
}

// When the SkPathRef genID changes, invalidate a corresponding GrResource described by key.
class UniqueKeyInvalidator : public SkIDChangeListener {
public:
    UniqueKeyInvalidator(const skgpu::UniqueKey& key, uint32_t contextUniqueID)
            : fMsg(key, contextUniqueID, /* inThreadSafeCache */ true) {}

private:
    skgpu::UniqueKeyInvalidatedMessage fMsg;

    void changed() override {
        SkMessageBus<skgpu::UniqueKeyInvalidatedMessage, uint32_t>::Post(fMsg);
    }
};

void create_key(skgpu::UniqueKey* key,
                const GrStyledShape& shape,
                const SkIRect& devClipBounds) {
    static const skgpu::UniqueKey::Domain kDomain = skgpu::UniqueKey::GenerateDomain();

    bool inverseFill = shape.inverseFilled();

    static constexpr int kClipBoundsCnt = sizeof(devClipBounds) / sizeof(uint32_t);
    uint16_t shapeKeyDataCnt = shape.unstyledKeySize();
    skgpu::UniqueKey::Builder builder(key, kDomain, shapeKeyDataCnt + kClipBoundsCnt, "Path");
    shape.writeUnstyledKey(&builder[0]);
    // For inverse fills, the tessellation is dependent on clip bounds.
    if (inverseFill) {
        memcpy(&builder[shapeKeyDataCnt], &devClipBounds, sizeof(devClipBounds));
    } else {
        memset(&builder[shapeKeyDataCnt], 0, sizeof(devClipBounds));
    }

    builder.finish();
}

// Triangulate the provided 'shape' in the shape's coordinate space. 'tol' should already
// have been mapped back from device space.
[[nodiscard]] bool triangulate(GrEagerVertexAllocator* allocator,
                               const SkMatrix& viewMatrix,
                               const GrStyledShape& shape,
                               const SkIRect& devClipBounds,
                               SkScalar tol,
                               bool* isLinear,
                               int* vertexCount) {
    SkRect clipBounds = SkRect::Make(devClipBounds);

    SkMatrix vmi;
    if (!viewMatrix.invert(&vmi)) {
        *isLinear = true;
        *vertexCount = 0;
        return true;
    }
    vmi.mapRect(&clipBounds);

    SkASSERT(!shape.style().applies());
    SkPath path = shape.asPath();

    return GrTriangulator::PathToTriangles(path, tol, clipBounds, allocator, isLinear, vertexCount);
}

struct TriangulatedVertices {
    // Cached in GrThreadSafeCache for non-AA and MSAA paths.
    sk_sp<GrThreadSafeCache::VertexData> fCachedVertexData;
    // Allocated in the frame/DDL-scoped SkArenaAlloc for coverage-AA paths (never cached).
    const void* fArenaVertices = nullptr;
    int fArenaVertexCount = 0;
    uint32_t fArenaVertexStride = 0;

    bool isEmpty() const {
        return !fCachedVertexData && (!fArenaVertices || fArenaVertexCount == 0);
    }
};

// Returns std::nullopt on triangulation failure, or an empty TriangulatedVertices if the path
// produced no triangles.
[[nodiscard]] std::optional<TriangulatedVertices> find_or_create_non_aa_vertex_data(
        GrThreadSafeCache* threadSafeCache,
        uint32_t contextUniqueID,
        const GrStyledShape& shape,
        const SkMatrix& viewMatrix,
        const SkIRect& devClipBounds) {
    skgpu::UniqueKey key;
    create_key(&key, shape, devClipBounds);

    SkScalar tol = GrPathUtils::scaleToleranceToSrc(GrPathUtils::kDefaultTolerance,
                                                    viewMatrix, shape.bounds());

    auto [cachedVerts, data] = threadSafeCache->findVertsWithData(key);
    if (cachedVerts && cache_match(data.get(), tol)) {
        TriangulatedVertices out;
        out.fCachedVertexData = std::move(cachedVerts);
        return out;
    }

    GrCpuVertexAllocator allocator;

    bool isLinear;
    int vertexCount;
    if (!triangulate(&allocator, viewMatrix, shape, devClipBounds, tol, &isLinear, &vertexCount)) {
        return std::nullopt;
    }
    if (vertexCount == 0) {
        return TriangulatedVertices{};
    }

    sk_sp<GrThreadSafeCache::VertexData> verts = allocator.detachVertexData();
    SkASSERT(verts && verts->numVertices() == vertexCount);

    key.setCustomData(create_data(vertexCount, isLinear, tol));

    // If some other thread created and cached its own triangulation, the 'is_newer_better'
    // predicate will replace the version in the cache if 'verts' is a more accurate
    // triangulation. This will leave some other recording threads using a poorer triangulation
    // but will result in a version with greater applicability being in the cache.
    auto [tmpV, tmpD] = threadSafeCache->addVertsWithData(key, verts, is_newer_better);
    if (tmpV != verts) {
        // Someone beat us to creating the triangulation (and it is better than ours) so
        // just go ahead and use it.
        SkASSERT(cache_match(tmpD.get(), tol));
        verts = std::move(tmpV);
    } else {
        // This isn't perfect. The current triangulation is in the cache but it may have
        // replaced a pre-existing one. A duplicated listener is unlikely and not that
        // expensive so we just roll with it.
        shape.addGenIDChangeListener(
                sk_make_sp<UniqueKeyInvalidator>(key, contextUniqueID));
    }

    TriangulatedVertices out;
    out.fCachedVertexData = std::move(verts);
    return out;
}

class ArenaVertexAllocator final : public GrEagerVertexAllocator {
public:
    SK_ONLY_STACK_ALLOCATABLE;

    explicit ArenaVertexAllocator(SkArenaAlloc* arena) : fArena(arena) {}

#if defined(SK_DEBUG)
    ~ArenaVertexAllocator() override { SkASSERT(!fLockStride); }
#endif

    void* lock(size_t stride, int eagerCount) override {
        SkASSERT(!fLockStride && !fVertices);
        SkASSERT(stride && eagerCount > 0);

        // Leave headroom below UINT32_MAX for SkArenaAlloc's block header, footer, alignment, and
        // 4K rounding in ensureSpace().
        static constexpr size_t kMaxArenaAllocation =
                std::numeric_limits<uint32_t>::max() - (1 << 16);
        SkSafeMath safe;
        const size_t size = safe.mul(stride, SkToSizeT(eagerCount));
        if (!safe.ok() || size > kMaxArenaAllocation) {
            return nullptr;
        }
        fVertices = fArena->makeBytesAlignedTo(size, alignof(float));
        fLockStride = stride;
        fLockCount = eagerCount;
        return fVertices;
    }

    void unlock(int actualCount) override {
        SkASSERT(fLockStride && fVertices);
        SkASSERT(actualCount >= 0 && actualCount <= fLockCount);
        if (actualCount > 0) {
            fVertexStride = SkToU32(fLockStride);
            fActualCount = actualCount;
        } else {
            fVertices = nullptr;
            fVertexStride = 0;
            fActualCount = 0;
        }
        fLockStride = 0;
        fLockCount = 0;
    }

    const void* vertices() const { return fVertices; }
    int vertexCount() const { return fActualCount; }
    uint32_t vertexStride() const { return fVertexStride; }

private:
    SkArenaAlloc* fArena;
    void* fVertices = nullptr;
    size_t fLockStride = 0;
    int fLockCount = 0;
    int fActualCount = 0;
    uint32_t fVertexStride = 0;
};

[[nodiscard]] std::optional<TriangulatedVertices> triangulate_aa(
        SkArenaAlloc* arena,
        const GrStyledShape& shape,
        const SkMatrix& viewMatrix,
        const SkIRect& devClipBounds) {
    SkASSERT(!shape.style().applies());
    SkPath path = shape.asPath().makeTransform(viewMatrix);
    if (path.isEmpty()) {
        return TriangulatedVertices{};
    }
    SkRect clipBounds = SkRect::Make(devClipBounds);
    SkScalar tol = GrPathUtils::kDefaultTolerance;
    ArenaVertexAllocator allocator(arena);
    int vertexCount;
    if (!GrAATriangulator::PathToAATriangles(path, tol, clipBounds, &allocator, &vertexCount)) {
        return std::nullopt;
    }
    if (vertexCount == 0) {
        return TriangulatedVertices{};
    }
    TriangulatedVertices out;
    out.fArenaVertices = allocator.vertices();
    out.fArenaVertexCount = allocator.vertexCount();
    out.fArenaVertexStride = allocator.vertexStride();
    SkASSERT(out.fArenaVertices && out.fArenaVertexCount == vertexCount &&
             out.fArenaVertexStride > 0);
    return out;
}

[[nodiscard]] std::optional<TriangulatedVertices> triangulate_shape(
        GrRecordingContext* context,
        skgpu::ganesh::SurfaceDrawContext* sdc,
        const GrStyledShape& shape,
        const SkMatrix& viewMatrix,
        const SkIRect& devClipBounds,
        GrAAType aaType) {
    if (GrAAType::kCoverage == aaType) {
        return triangulate_aa(sdc->arenaAlloc(), shape, viewMatrix, devClipBounds);
    }
    return find_or_create_non_aa_vertex_data(context->priv().threadSafeCache(),
                                             context->priv().contextID(),
                                             shape,
                                             viewMatrix,
                                             devClipBounds);
}

SkRect compute_dev_bounds(const GrStyledShape& shape,
                          const SkMatrix& viewMatrix,
                          const SkIRect& devClipBounds) {
    SkRect devBounds;
    viewMatrix.mapRect(&devBounds, shape.bounds());
    if (shape.inverseFilled()) {
        // Because the clip bounds are used to add a contour for inverse fills, they must also
        // include the path bounds.
        devBounds.join(SkRect::Make(devClipBounds));
    }
    return devBounds;
}

class TriangulatingPathOp final : public GrMeshDrawOp {
private:
    using Helper = GrSimpleMeshDrawOpHelperWithStencil;

public:
    DEFINE_OP_CLASS_ID

    static GrOp::Owner Make(GrRecordingContext* context,
                            GrPaint&& paint,
                            const SkRect& devBounds,
                            const SkMatrix& viewMatrix,
                            GrAAType aaType,
                            const GrUserStencilSettings* stencilSettings,
                            TriangulatedVertices vertices) {
        SkASSERT(!vertices.isEmpty());
        return Helper::FactoryHelper<TriangulatingPathOp>(context, std::move(paint), devBounds,
                                                          viewMatrix, aaType, stencilSettings,
                                                          std::move(vertices));
    }

    const char* name() const override { return "TriangulatingPathOp"; }

    void visitProxies(const GrVisitProxyFunc& func) const override {
        if (fProgramInfo) {
            fProgramInfo->visitFPProxies(func);
        } else {
            fHelper.visitProxies(func);
        }
    }

    TriangulatingPathOp(GrProcessorSet* processorSet,
                        const SkPMColor4f& color,
                        const SkRect& devBounds,
                        const SkMatrix& viewMatrix,
                        GrAAType aaType,
                        const GrUserStencilSettings* stencilSettings,
                        TriangulatedVertices vertices)
            : INHERITED(ClassID())
            , fHelper(processorSet, aaType, stencilSettings)
            , fColor(color)
            , fViewMatrix(viewMatrix)
            , fAntiAlias(GrAAType::kCoverage == aaType)
            , fVertices(std::move(vertices)) {
        SkASSERT(!fVertices.isEmpty());
        this->setBounds(devBounds, HasAABloat(fAntiAlias), IsHairline::kNo);
    }

    FixedFunctionFlags fixedFunctionFlags() const override { return fHelper.fixedFunctionFlags(); }

    GrProcessorSet::Analysis finalize(const GrCaps& caps, const GrAppliedClip* clip,
                                      GrClampType clampType) override {
        GrProcessorAnalysisCoverage coverage = fAntiAlias
                                                       ? GrProcessorAnalysisCoverage::kSingleChannel
                                                       : GrProcessorAnalysisCoverage::kNone;
        // This Op uses uniform (not vertex) color, so doesn't need to track wide color.
        return fHelper.finalizeProcessors(caps, clip, clampType, coverage, &fColor, nullptr);
    }

private:
    [[nodiscard]] bool createNonAAMesh(GrMeshDrawTarget* target) {
        SkASSERT(!fAntiAlias);
        const sk_sp<GrThreadSafeCache::VertexData>& vertexData = fVertices.fCachedVertexData;
        SkASSERT(vertexData && vertexData->numVertices() > 0);
        SkASSERT(vertexData->vertexSize() == sizeof(SkPoint));

        if (!vertexData->gpuBuffer()) {
            GrResourceProvider* rp = target->resourceProvider();
            sk_sp<GrGpuBuffer> buffer = rp->createBuffer(vertexData->vertices(),
                                                         vertexData->size(),
                                                         GrGpuBufferType::kVertex,
                                                         kStatic_GrAccessPattern);
            if (!buffer) {
                return false;
            }

            // Since we have a direct context and a ref on 'vertexData' we need not worry
            // about any threading issues in this call.
            vertexData->setGpuBuffer(std::move(buffer));
        }

        fMesh = CreateMesh(target, vertexData->refGpuBuffer(), 0, vertexData->numVertices());
        return true;
    }

    [[nodiscard]] bool createAAMesh(GrMeshDrawTarget* target) {
        SkASSERT(fAntiAlias);
        SkASSERT(!fVertices.fCachedVertexData);
        SkASSERT(fVertices.fArenaVertices && fVertices.fArenaVertexCount > 0);
        SkASSERT(fVertices.fArenaVertexStride == sizeof(SkPoint) + sizeof(float));

        sk_sp<const GrBuffer> vertexBuffer;
        int firstVertex;
        void* verts = target->makeVertexSpace(fVertices.fArenaVertexStride,
                                              fVertices.fArenaVertexCount,
                                              &vertexBuffer,
                                              &firstVertex);
        if (!verts) {
            return false;
        }
        memcpy(verts,
               fVertices.fArenaVertices,
               SkToSizeT(fVertices.fArenaVertexCount) * fVertices.fArenaVertexStride);
        fMesh = CreateMesh(target,
                           std::move(vertexBuffer),
                           firstVertex,
                           fVertices.fArenaVertexCount);
        return true;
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
        GrGeometryProcessor* gp;
        {
            using namespace GrDefaultGeoProcFactory;

            Color color(fColor);
            LocalCoords::Type localCoordsType = fHelper.usesLocalCoords()
                                                        ? LocalCoords::kUsePosition_Type
                                                        : LocalCoords::kUnused_Type;
            Coverage::Type coverageType;
            if (fAntiAlias) {
                if (fHelper.compatibleWithCoverageAsAlpha()) {
                    coverageType = Coverage::kAttributeTweakAlpha_Type;
                } else {
                    coverageType = Coverage::kAttribute_Type;
                }
            } else {
                coverageType = Coverage::kSolid_Type;
            }
            if (fAntiAlias) {
                gp = GrDefaultGeoProcFactory::MakeForDeviceSpace(arena, color, coverageType,
                                                                 localCoordsType, fViewMatrix);
            } else {
                gp = GrDefaultGeoProcFactory::Make(arena, color, coverageType, localCoordsType,
                                                   fViewMatrix);
            }
        }
        if (!gp) {
            return;
        }

#ifdef SK_DEBUG
        size_t vertexStride = fAntiAlias ? fVertices.fArenaVertexStride
                                         : fVertices.fCachedVertexData->vertexSize();
        SkASSERT(vertexStride == gp->vertexStride());
#endif

        GrPrimitiveType primitiveType = TRIANGULATOR_WIREFRAME ? GrPrimitiveType::kLines
                                                               : GrPrimitiveType::kTriangles;

        fProgramInfo =  fHelper.createProgramInfoWithStencil(caps, arena, writeView,
                                                             usesMSAASurface,
                                                             std::move(appliedClip), dstProxyView,
                                                             gp, primitiveType,
                                                             renderPassXferBarriers, colorLoadOp);
    }

    bool onPrepareDraws(GrMeshDrawTarget* target) override {
        if (fAntiAlias) {
            return this->createAAMesh(target);
        } else {
            return this->createNonAAMesh(target);
        }
    }

    static GrSimpleMesh* CreateMesh(GrMeshDrawTarget* target,
                                    sk_sp<const GrBuffer> vb,
                                    int firstVertex,
                                    int count) {
        auto mesh = target->allocMesh();
        mesh->set(std::move(vb), count, firstVertex);
        return mesh;
    }

    bool onExecute(GrOpFlushState* flushState, const SkRect& chainBounds) override {
        if (!fMesh) {
            return true;
        }
        if (!fProgramInfo) {
            this->createProgramInfo(flushState);
            if (!fProgramInfo) {
                return false;
            }
        }

        flushState->bindPipelineAndScissorClip(*fProgramInfo, chainBounds);
        flushState->bindTextures(fProgramInfo->geomProc(), nullptr, fProgramInfo->pipeline());
        return flushState->drawMesh(*fMesh);
    }

#if defined(GPU_TEST_UTILS)
    SkString onDumpInfo() const override {
        return SkStringPrintf("Color 0x%08x, aa: %d\n%s",
                              fColor.toBytes_RGBA(), fAntiAlias, fHelper.dumpInfo().c_str());
    }
#endif

    Helper         fHelper;
    SkPMColor4f    fColor;
    SkMatrix       fViewMatrix;
    bool           fAntiAlias;

    raw_ptr<GrSimpleMesh, DanglingUntriaged>  fMesh;
    raw_ptr<GrProgramInfo, DanglingUntriaged> fProgramInfo;

    TriangulatedVertices fVertices;

    using INHERITED = GrMeshDrawOp;
};

}  // anonymous namespace

///////////////////////////////////////////////////////////////////////////////////////////////////

#if defined(GPU_TEST_UTILS)

GR_DRAW_OP_TEST_DEFINE(TriangulatingPathOp) {
    SkMatrix viewMatrix = GrTest::TestMatrixInvertible(random);
    const SkPath& path = GrTest::TestPath(random);
    SkIRect devClipBounds = SkIRect::MakeLTRB(
        random->nextU(), random->nextU(), random->nextU(), random->nextU());
    devClipBounds.sort();
    static constexpr auto kAATypes = std::to_array<GrAAType>({
            GrAAType::kNone,
            GrAAType::kMSAA,
            GrAAType::kCoverage,
    });
    GrAAType aaType;
    do {
        aaType = kAATypes[random->nextULessThan(std::size(kAATypes))];
    } while(GrAAType::kMSAA == aaType && numSamples <= 1);
    GrStyle style;
    do {
        GrTest::TestStyle(random, &style);
    } while (!style.isSimpleFill());
    GrStyledShape shape(path, style);
    std::optional<TriangulatedVertices> vertices =
            triangulate_shape(context, sdc, shape, viewMatrix, devClipBounds, aaType);
    if (!vertices || vertices->isEmpty()) {
        return nullptr;
    }
    SkRect devBounds = compute_dev_bounds(shape, viewMatrix, devClipBounds);
    return TriangulatingPathOp::Make(context, std::move(paint), devBounds, viewMatrix,
                                     aaType, GrGetRandomStencil(random, context),
                                     std::move(*vertices));
}

#endif

///////////////////////////////////////////////////////////////////////////////////////////////////

namespace skgpu::ganesh {

TriangulatingPathRenderer::TriangulatingPathRenderer()
    : fMaxVerbCount(GR_AA_TESSELLATOR_MAX_VERB_COUNT) {
}

PathRenderer::CanDrawPath TriangulatingPathRenderer::onCanDrawPath(
            const CanDrawPathArgs& args) const {
    // Don't use this path renderer with dynamic MSAA. DMSAA tries to not rely on caching.
    if (args.fSurfaceProps->flags() & SkSurfaceProps::kDynamicMSAA_Flag) {
        return CanDrawPath::kNo;
    }
    // This path renderer can draw fill styles, and can do screenspace antialiasing via a
    // one-pixel coverage ramp. It can do convex and concave paths, but we'll leave the convex
    // ones to simpler algorithms. We pass on paths that have styles, though they may come back
    // around after applying the styling information to the geometry to create a filled path.
    if (!args.fShape->style().isSimpleFill() || args.fShape->knownToBeConvex()) {
        return CanDrawPath::kNo;
    }

    SkPath path = args.fShape->asPath();
    int verbCount = path.countVerbs();
    // Don't use this path renderer if we exceed the max verb count.
    if (verbCount > kMaxGPUPathRendererVerbs) {
        return CanDrawPath::kNo;
    }

    switch (args.fAAType) {
        case GrAAType::kNone:
        case GrAAType::kMSAA:
            // Prefer MSAA, if any antialiasing. In the non-analytic-AA case, We skip paths that
            // don't have a key since the real advantage of this path renderer comes from caching
            // the tessellated geometry.
            if (!args.fShape->hasUnstyledKey()) {
                return CanDrawPath::kNo;
            }
            break;
        case GrAAType::kCoverage:
            // Use analytic AA if we don't have MSAA. In this case, we do not cache, so we accept
            // paths without keys.
            if (verbCount > fMaxVerbCount) {
                return CanDrawPath::kNo;
            }
            break;
    }
    return CanDrawPath::kYes;
}

bool TriangulatingPathRenderer::onDrawPath(const DrawPathArgs& args) {
    TRACE_EVENT0("skia.gpu", TRACE_FUNC);
    GR_AUDIT_TRAIL_AUTO_FRAME(args.fContext->priv().auditTrail(),
                              "GrTriangulatingPathRenderer::onDrawPath");

    SkRect devBounds = compute_dev_bounds(*args.fShape,
                                          *args.fViewMatrix,
                                          *args.fClipConservativeBounds);

    // Avoid triangulating paths that SurfaceDrawContext::addDrawOp() would immediately clip out.
    if (args.fClip) {
        if (args.fClip->preApply(devBounds, GrAA(args.fAAType != GrAAType::kNone)).fEffect ==
            GrClip::Effect::kClippedOut) {
            return true;
        }
    } else if (!devBounds.intersects(args.fSurfaceDrawContext->asSurfaceProxy()->getBoundsRect())) {
        return true;
    }

    // Triangulate at record time so that triangulation failures can cleanly fall back to another
    // path renderer rather than failing during flush and abandoning the context.
    std::optional<TriangulatedVertices> vertices = triangulate_shape(args.fContext,
                                                                     args.fSurfaceDrawContext,
                                                                     *args.fShape,
                                                                     *args.fViewMatrix,
                                                                     *args.fClipConservativeBounds,
                                                                     args.fAAType);
    if (!vertices) {
        return false;
    }

    if (vertices->isEmpty()) {
        return true;
    }

    GrOp::Owner op = TriangulatingPathOp::Make(
            args.fContext, std::move(args.fPaint), devBounds, *args.fViewMatrix,
            args.fAAType, args.fUserStencilSettings, std::move(*vertices));
    args.fSurfaceDrawContext->addDrawOp(args.fClip, std::move(op));
    return true;
}

}  // namespace skgpu::ganesh

#endif // SK_ENABLE_OPTIMIZE_SIZE
