/*
 * Copyright 2018 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "src/core/SkColorSpaceXformSteps.h"

#include "include/core/SkAlphaType.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkTypes.h"
#include "include/private/SkFloatingPoint.h"
#include "modules/skcms/skcms.h"
#include "src/core/SkColorSpacePriv.h"
#include "src/core/SkRasterPipeline.h"
#include "src/core/SkRasterPipelineOpList.h"

#include <array>
#include <cmath>
#include <cstring>

// See skia.org/docs/user/color  (== site/docs/user/color.md).

// Compute the Y vector for the HLG OOTF in the primaries of a specified color space. The value
// is specified in Rec2020 primaries in ITU-R BT.2100.
static void set_ootf_Y(const SkColorSpace* cs, float* Y) {
    // Equivalent to [0.2627, 0.6780, 0.0593] in Rec2020 primaries, matching skcms's
    // compute_Y_in_xyzd50().
    constexpr std::array<float, 3> kY_xyzd50 = {-0.02831655f, 1.00995452f, 0.02102382f};
    skcms_Matrix3x3 m;
    cs->toXYZD50(&m);
    for (int i = 0; i < 3; ++i) {
        Y[i] = kY_xyzd50[0] * m.vals[0][i] + kY_xyzd50[1] * m.vals[1][i] +
               kY_xyzd50[2] * m.vals[2][i];
    }
}

SkColorSpaceXformSteps::SkColorSpaceXformSteps(const SkColorSpace* src, SkAlphaType srcAT,
                                               const SkColorSpace* dst, SkAlphaType dstAT) {
    // Opaque outputs are treated as the same alpha type as the source input.
    // TODO: we'd really like to have a good way of explaining why we think this is useful.
    if (dstAT == kOpaque_SkAlphaType) {
        dstAT = srcAT;
    }

    // We have some options about what to do with null src or dst here.
    // This pair seems to be the most consistent with legacy expectations.
    if (!src) { src = sk_srgb_singleton(); }
    if (!dst) { dst = src; }

    // Build steps from the inside out:
    //   1. Gamut transform + HDR luminance scale
    //   2. HLG OOTFs (src_ootf, dst_ootf)
    //   3. Transfer functions (linearize, encode)
    //   4. Alpha (unpremul, premul)
    // Each outer layer only does work if an inner layer requires it or its own inputs differ.
    if (src != dst && src->hash() != dst->hash()) {
        const bool sameGamut = src->toXYZD50Hash() == dst->toXYZD50Hash();
        const bool sameTF = src->transferFnHash() == dst->transferFnHash();

        skcms_TransferFunction srcTrfn;
        src->transferFn(&srcTrfn);
        const skcms_TFType srcTfType = skcms_TransferFunction_getType(&srcTrfn);

        skcms_TransferFunction dstTrfnStorage;
        if (!sameTF) {
            dst->transferFn(&dstTrfnStorage);
        }
        const skcms_TransferFunction& dstTrfn = sameTF ? srcTrfn : dstTrfnStorage;
        const skcms_TFType dstTfType =
                sameTF ? srcTfType : skcms_TransferFunction_getType(&dstTrfn);

#ifdef SK_DEBUG
        if (sameGamut) {
            skcms_Matrix3x3 srcM, dstM;
            src->toXYZD50(&srcM);
            dst->toXYZD50(&dstM);
            SkASSERT(0 == memcmp(&srcM, &dstM, 9 * sizeof(float)) && "Hash collision");
        }
        if (sameTF) {
            skcms_TransferFunction checkDstTF;
            dst->transferFn(&checkDstTF);
            SkASSERT(0 == memcmp(&srcTrfn, &checkDstTF, sizeof(srcTrfn)) && "Hash collision");
        }
#endif

        // 1. Gamut transform + HDR luminance scale factor.
        float scaleFactor = 1.f;
        if (!sameTF) {
            if (srcTfType == skcms_TFType_PQ) {
                scaleFactor *= 10000.f / srcTrfn.a;
            } else if (srcTfType == skcms_TFType_HLG) {
                scaleFactor *= srcTrfn.b / srcTrfn.a;
            }
            if (dstTfType == skcms_TFType_PQ) {
                scaleFactor /= 10000.f / dstTrfn.a;
            } else if (dstTfType == skcms_TFType_HLG) {
                scaleFactor /= dstTrfn.b / dstTrfn.a;
            }
        }

        this->fFlags.gamut_transform = !sameGamut || scaleFactor != 1.f;
        if (this->fFlags.gamut_transform) {
            if (sameGamut) {
                memset(this->fSrcToDstMatrix, 0, sizeof(this->fSrcToDstMatrix));
                this->fSrcToDstMatrix[0] = scaleFactor;
                this->fSrcToDstMatrix[4] = scaleFactor;
                this->fSrcToDstMatrix[8] = scaleFactor;
            } else {
                skcms_Matrix3x3 src_to_dst;  // TODO: switch fSrcToDstMatrix to row-major
                src->gamutTransformTo(dst, &src_to_dst);
                for (int c = 0; c < 3; ++c) {
                    for (int r = 0; r < 3; ++r) {
                        this->fSrcToDstMatrix[3 * c + r] = src_to_dst.vals[r][c] * scaleFactor;
                    }
                }
            }
        }

        // 2. HLG OOTFs: only emit when non-trivial and not cancelled across an identity core.
        if (srcTfType == skcms_TFType_HLG || dstTfType == skcms_TFType_HLG) {
            const float srcOotfGamma = (srcTfType == skcms_TFType_HLG) ? srcTrfn.c : 1.f;
            const float dstOotfGamma = (dstTfType == skcms_TFType_HLG) ? dstTrfn.c : 1.f;
            if (this->fFlags.gamut_transform || srcOotfGamma != dstOotfGamma) {
                if (srcOotfGamma != 1.f) {
                    this->fFlags.src_ootf = true;
                    this->fSrcOotf[3] = srcOotfGamma - 1.f;
                    set_ootf_Y(src, this->fSrcOotf);
                }
                if (dstOotfGamma != 1.f) {
                    this->fFlags.dst_ootf = true;
                    this->fDstOotf[3] = 1.f / dstOotfGamma - 1.f;
                    set_ootf_Y(dst, this->fDstOotf);
                }
            }
        }

        // 3. Transfer functions (linearize / encode).
        //    Because `src->hash() != dst->hash()`, either `!sameTF` or `gamut_transform` is true,
        //    so matching transfer functions cannot cancel here.
        // TODO(https://issues.skia.org/issues/420956739): Inline the constants for PQ and HLG
        // transfer functions when the PQish and HLGish transfer functions are no longer in use.
        static constexpr skcms_TransferFunction kPQish = {-2.0f,
                                                          -107 / 128.0f,
                                                          1.0f,
                                                          32 / 2523.0f,
                                                          2413 / 128.0f,
                                                          -2392 / 128.0f,
                                                          8192 / 1305.0f};
        static constexpr skcms_TransferFunction kPQishInv = {-2.0f,
                                                             107 / 128.0f,
                                                             2413 / 128.0f,
                                                             1305 / 8192.0f,
                                                             1.0f,
                                                             2392 / 128.0f,
                                                             2523 / 32.0f};
        static constexpr skcms_TransferFunction kHLGish = {
                -3.0f, 2.0f, 2.0f, 1 / 0.17883277f, 0.28466892f, 0.55991073f, 1 / 12.f - 1.f};
        static constexpr skcms_TransferFunction kHLGishInv = {
                -4.0f, 0.5f, 0.5f, 0.17883277f, 0.28466892f, 0.55991073f, 1 / 12.f - 1.f};

        switch (srcTfType) {
            case skcms_TFType_PQ:
                this->fFlags.linearize = true;
                this->fSrcTF = kPQish;
                break;
            case skcms_TFType_HLG:
                this->fFlags.linearize = true;
                this->fSrcTF = kHLGish;
                break;
            default:
                this->fFlags.linearize =
                        memcmp(&srcTrfn, &SkNamedTransferFn::kLinear, sizeof(srcTrfn)) != 0;
                if (this->fFlags.linearize) {
                    this->fSrcTF = srcTrfn;
                }
                break;
        }

        switch (dstTfType) {
            case skcms_TFType_PQ:
                this->fFlags.encode = true;
                this->fDstTFInv = kPQishInv;
                break;
            case skcms_TFType_HLG:
                this->fFlags.encode = true;
                this->fDstTFInv = kHLGishInv;
                break;
            default:
                this->fFlags.encode =
                        sameTF ? this->fFlags.linearize
                               : memcmp(&dstTrfn, &SkNamedTransferFn::kLinear, sizeof(dstTrfn)) !=
                                         0;
                if (this->fFlags.encode) {
                    dst->invTransferFn(&this->fDstTFInv);
                }
                break;
        }
    } else {
        SkASSERT(SkColorSpace::Equals(src, dst));
    }

    // 4. Alpha (unpremul / premul): only needed if non-linear steps intervene or alpha types differ.
    if (this->fFlags.linearize || this->fFlags.encode || srcAT != dstAT) {
        this->fFlags.unpremul = srcAT == kPremul_SkAlphaType;
        this->fFlags.premul = srcAT != kOpaque_SkAlphaType && dstAT == kPremul_SkAlphaType;
    }
}

void SkColorSpaceXformSteps::apply(float* rgba) const {
    if (this->fFlags.unpremul) {
        // I don't know why isfinite(x) stopped working on the Chromecast bots...
        auto is_finite = [](float x) { return x*0 == 0; };

        float invA = sk_ieee_float_divide(1.0f, rgba[3]);
        invA = is_finite(invA) ? invA : 0;
        rgba[0] *= invA;
        rgba[1] *= invA;
        rgba[2] *= invA;
    }
    if (this->fFlags.linearize) {
        rgba[0] = skcms_TransferFunction_eval(&fSrcTF, rgba[0]);
        rgba[1] = skcms_TransferFunction_eval(&fSrcTF, rgba[1]);
        rgba[2] = skcms_TransferFunction_eval(&fSrcTF, rgba[2]);
    }
    if (this->fFlags.src_ootf) {
        const float Y = fSrcOotf[0] * rgba[0] +
                        fSrcOotf[1] * rgba[1] +
                        fSrcOotf[2] * rgba[2];
        const float Y_to_gamma_minus_1 = std::pow(Y, fSrcOotf[3]);
        rgba[0] *= Y_to_gamma_minus_1;
        rgba[1] *= Y_to_gamma_minus_1;
        rgba[2] *= Y_to_gamma_minus_1;
    }
    if (this->fFlags.gamut_transform) {
        float temp[3] = { rgba[0], rgba[1], rgba[2] };
        for (int i = 0; i < 3; ++i) {
            rgba[i] = fSrcToDstMatrix[    i] * temp[0] +
                      fSrcToDstMatrix[3 + i] * temp[1] +
                      fSrcToDstMatrix[6 + i] * temp[2];
        }
    }
    if (this->fFlags.dst_ootf) {
        const float Y = fDstOotf[0] * rgba[0] +
                        fDstOotf[1] * rgba[1] +
                        fDstOotf[2] * rgba[2];
        const float Y_to_gamma_minus_1 = std::pow(Y, fDstOotf[3]);
        rgba[0] *= Y_to_gamma_minus_1;
        rgba[1] *= Y_to_gamma_minus_1;
        rgba[2] *= Y_to_gamma_minus_1;
    }
    if (this->fFlags.encode) {
        rgba[0] = skcms_TransferFunction_eval(&fDstTFInv, rgba[0]);
        rgba[1] = skcms_TransferFunction_eval(&fDstTFInv, rgba[1]);
        rgba[2] = skcms_TransferFunction_eval(&fDstTFInv, rgba[2]);
    }
    if (this->fFlags.premul) {
        rgba[0] *= rgba[3];
        rgba[1] *= rgba[3];
        rgba[2] *= rgba[3];
    }
}

void SkColorSpaceXformSteps::apply(SkRasterPipeline* p) const {
    if (this->fFlags.unpremul)        { p->append(SkRasterPipelineOp::unpremul); }
    if (this->fFlags.linearize)       { p->appendTransferFunction(fSrcTF); }
    if (this->fFlags.src_ootf)        { p->append(SkRasterPipelineOp::ootf, fSrcOotf); }
    if (this->fFlags.gamut_transform) { p->append(SkRasterPipelineOp::matrix_3x3, &fSrcToDstMatrix); }
    if (this->fFlags.dst_ootf)        { p->append(SkRasterPipelineOp::ootf, fDstOotf); }
    if (this->fFlags.encode)          { p->appendTransferFunction(fDstTFInv); }
    if (this->fFlags.premul)          { p->append(SkRasterPipelineOp::premul); }
}
