/*
 * Copyright 2026 Google LLC.
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */
#ifndef SkJpegRustCodec_DEFINED
#define SkJpegRustCodec_DEFINED

#include <memory>
#include <optional>
#include <vector>

#include "experimental/rust_jpeg/ffi/FFI.rs.h"
#include "include/codec/SkCodec.h"
#include "include/codec/SkEncodedImageFormat.h"
#include "include/codec/SkEncodedOrigin.h"
#include "include/core/SkSpan.h"
#include "third_party/rust/cxx/v1/cxx.h"

class SkJpegRustCodecTestPriv;
class SkStream;
class SkSwizzler;
struct SkEncodedInfo;

namespace SkJpegRustDecoder {
struct Metadata;
}

// This class provides the Skia image decoding API (`SkCodec`) on top of:
// * The third-party `zune-jpeg` crate (containing JPEG decompression and
//   decoding implemented in Rust)
// * Skia's `SkSwizzler` and `skcms_Transform` (pixel format and color space
//   transformations implemented in C++).
class SkJpegRustCodec final : public SkCodec {
public:
    // Set inputComplete only when no more encoded bytes can arrive.
    static std::unique_ptr<SkJpegRustCodec> MakeFromStream(std::unique_ptr<SkStream>,
                                                           Result*,
                                                           bool inputComplete = false,
                                                           SkJpegRustDecoder::Metadata* = nullptr);

    ~SkJpegRustCodec() override;

    bool getGainmapImage(SkGainmapInfo* info, std::unique_ptr<SkStream>* stream) {
        return this->onGetGainmapInfo(info, stream);
    }

protected:
    SkJpegRustCodec(SkEncodedInfo&&,
                    std::unique_ptr<SkStream>,
                    rust::Box<rust_jpeg::Reader>,
                    SkEncodedOrigin origin = kDefault_SkEncodedOrigin);

    SkEncodedImageFormat onGetEncodedFormat() const override { return SkEncodedImageFormat::kJPEG; }

    bool onRewind() override;

    bool onSupportsIncrementalDecode(const SkImageInfo&) override { return true; }

    bool onGetFrameInfo(int, FrameInfo*) const override;

    bool onGetGainmapInfo(SkGainmapInfo* info,
                          std::unique_ptr<SkStream>* gainmapImageStream) override;

    bool onGetGainmapCodec(SkGainmapInfo* info, std::unique_ptr<SkCodec>* gainmapCodec) override;

    bool onQueryYUVAInfo(const SkYUVAPixmapInfo::SupportedDataTypes&,
                         SkYUVAPixmapInfo*) const override;

    Result onGetYUVAPlanes(const SkYUVAPixmaps&) override;

private:
    friend class SkJpegRustCodecTestPriv;

    bool supportsStreamingFullDecodeForTesting() const {
        return fReader->supports_streaming_full_decode();
    }
    uint64_t estimatedWorkingMemoryBytesForTesting() const {
        return fReader->estimated_working_memory_bytes();
    }
    uint64_t fullImageBufferCapacityForTesting() const {
        return fReader->full_image_buffer_capacity_for_testing();
    }
    size_t scanlineBufferSizeForTesting() const { return fScanlineBuffer.size(); }
    int lastFullDecodeRowsForTesting() const { return fLastFullDecodeRows; }
    bool directPackedOutputForTesting() const { return fDirectPackedOutput; }
    int swizzleRowCountForTesting() const { return fSwizzleRowCount; }
    void disableDirectPackedOutputForTesting() { fDisableDirectPackedOutputForTesting = true; }

    sk_sp<const SkData> getEncodedData() const override;

    SkISize onGetScaledDimensions(float desiredScale) const override;
    bool onDimensionsSupported(const SkISize&) override;

    Result onGetPixels(const SkImageInfo& info,
                       void* dst,
                       size_t dstRowStride,
                       const Options& options,
                       int* rowsDecoded) override;

    Result onStartIncrementalDecode(const SkImageInfo& dstInfo,
                                    void* dst,
                                    size_t dstRowBytes,
                                    const Options&) override;

    Result onIncrementalDecode(int* rowsDecoded) override;

    Result onStartScanlineDecode(const SkImageInfo& dstInfo, const Options& options) override;
    int onGetScanlines(void* dst, int countLines, size_t rowBytes) override;
    bool onSkipScanlines(int countLines) override;

    // Helper methods
    bool allocateDecodeBudget(const SkImageInfo& dstInfo,
                              bool bufferedFrame,
                              bool usesScanlineBuffer);
    Result performFullDecode(const SkImageInfo& dstInfo,
                             void* dst,
                             size_t dstRowStride,
                             int* rowsDecoded = nullptr);
    Result initializeSwizzler(const SkImageInfo& dstInfo, const Options& opts);
    int scaleNumerator(const SkISize&) const;
    Result setOutputDimensions(const SkISize&);
    bool shouldUseDirectPackedOutput(const SkImageInfo&, const Options&) const;
    void swizzleRow(const uint8_t* srcRow, void* dstRow);

    struct ScanlineDecodeResult {
        Result fResult;
        int fRowsDecoded;
    };

    Result startScanlineSession();
    ScanlineDecodeResult decodeScanlines(void* dst, int countLines, size_t dstRowBytes);
    ScanlineDecodeResult decodeDirectScanlines(void* dst, int countLines, size_t dstRowBytes);

    struct DecodingState {
        SkSpan<uint8_t> fDst;
        size_t fDstRowStride;
        int fTotalRowsInitialized = 0;
        bool fUseScanlines = false;
    };

    Result incrementalDecode(DecodingState& state, int* rowsDecoded);

    std::optional<DecodingState> fIncrementalDecodingState;
    std::vector<uint8_t> fScanlineBuffer;
    int fLastFullDecodeRows = -1;
    int fSwizzleRowCount = 0;
    bool fDirectPackedOutput = false;
    bool fDisableDirectPackedOutputForTesting = false;
    // Stored separately; SkCodec base gets nullptr. Keep this before fReader so
    // the stream outlives the Rust reader's stream adapter.
    std::unique_ptr<SkStream> fPrivStream;
    rust::Box<rust_jpeg::Reader> fReader;
    std::unique_ptr<SkSwizzler> fSwizzler;

    // Using 4-bytes-wide `uint32_t` for each pixel, because
    // `kXformSrcColorType = kRGBA_8888_SkColorType`.
    std::unique_ptr<uint32_t[]> fXformBuffer;

    // NOTE: Progressive scan limit (100) is enforced by zune-jpeg's default
    //   DecoderOptions, matching Blink's ProgressMonitor.
    // NOTE: APP11 (C2PA/JUMBF) segments are captured by the Rust segment
    //   scanner and forwarded to SkJpegMetadataDecoder automatically.
};

#endif  // SkJpegRustCodec_DEFINED
